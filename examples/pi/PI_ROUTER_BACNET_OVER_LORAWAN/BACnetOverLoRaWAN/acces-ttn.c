/**
 * @file
 * @brief Accès TTN côté serveur (étape 3) : le hub parle à l'application
 * TTN par MQTT, comme mesuré à la branche 10, point 2 (TLS, MQTT 3.1.1,
 * QoS 0, champs vides omis par TTN) :
 *
 *   reçu    v3/<utilisateur>/devices/+/up           uplink, remis au hub
 *   reçu    v3/<utilisateur>/devices/+/down/failed  downlink en échec
 *   envoyé  v3/<utilisateur>/devices/<ID>/down/push
 *           {"downlinks":[{"f_port":22,"frm_payload":"<base64>",
 *                          "priority":"NORMAL"}]}
 *
 * Il fournit l'interface B du hub. Les sujets portent l'ID TTN de
 * l'appareil, les uplinks portent aussi son DevEUI : l'accès apprend
 * DevEUI -> ID sur chaque uplink, la plus récente gagne, comme le hub.
 * Une diffusion devient une copie par nœud de la table des VMAC du hub,
 * pas par appareil connu de TTN : l'application peut contenir d'autres
 * appareils, qui ne sont pas membres de la BLLL. Le FPort n'est pas filtré
 * ici : c'est le rôle du hub.
 *
 * libmosquitto tourne dans le fil du routeur, pendant blll_hub_acces_task.
 * Avec TLS, un seul appel peut remettre plusieurs messages ; le hub n'a
 * qu'une place de réception : les uplinks attendent dans une petite file
 * et l'accès en remet un par appel.
 *
 * Réglages par variables d'environnement :
 *   TTN_MQTT_HOST   le serveur MQTT de TTN
 *   TTN_MQTT_PORT   son port (8883)
 *   TTN_MQTT_USER   l'utilisateur, <application>@<tenant>
 *   TTN_API_KEY     la clé d'API de l'application
 *   TTN_MQTT_TLS    0 : sans TLS, seulement contre un broker local d'essai
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <cjson/cJSON.h>
#include <mosquitto.h>

#include "bacnet/basic/sys/debug.h"

#include "hub.h"

#define QOS 0
#define KEEPALIVE_S 30
#define PORT_DEFAUT 8883UL
/* Les certificats du système, comme mosquitto_sub --capath au point 2 */
#define CERTIFICATS "/etc/ssl/certs"
/* Nouvel essai de connexion toutes les 5 s */
#define CONNEXION_INTERVALLE_S 5
/* Un downlink de classe C part en RX2 ; TTN ne dit pas d'avance à quel
   débit : 51 octets passent à tous les débits de l'EU868 (RP002,
   tableau 12, DR0 à DR2 ; point 3b) */
#define MAX_DOWNLINK 51U
/* La plus grande charge utile LoRaWAN tient sur un octet de longueur ; le
   hub refuse lui-même ce qui dépasse BLLL_TRAME_MAX */
#define UPLINK_MAX 255U
/* Uplinks reçus en attente du hub */
#define FILE_MAX 8U
#define DEVEUI_CHIFFRES 16U
/* Un ID d'appareil, et un sujet complet */
#define ID_MAX 64U
#define SUJET_MAX 256U

struct appareil {
    bool utilise;
    uint8_t deveui[BLLL_DEVEUI_TAILLE];
    char id[ID_MAX];
};

struct uplink {
    uint8_t deveui[BLLL_DEVEUI_TAILLE];
    uint8_t fport;
    uint16_t longueur;
    uint8_t octets[UPLINK_MAX];
};

static const char Base64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static struct mosquitto *Client;
static char Hote[128];
static int Port;
static char Utilisateur[128];
static bool Connecte;
static bool Injoignable_Logge;
static time_t Dernier_Essai;
static char Sujet_Up[SUJET_MAX];
static char Sujet_Echec[SUJET_MAX];

static struct appareil Appareils[BLLL_HUB_NOEUDS];

static struct uplink File[FILE_MAX];
static unsigned File_Debut;
static unsigned File_Nombre;

static int valeur_hexa(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

/* Lit un DevEUI de 16 chiffres hexadécimaux, poids fort en premier */
static bool lire_deveui(const char *texte, uint8_t deveui[BLLL_DEVEUI_TAILLE])
{
    unsigned i;

    if (strlen(texte) != DEVEUI_CHIFFRES) {
        return false;
    }
    for (i = 0; i < BLLL_DEVEUI_TAILLE; i++) {
        int fort = valeur_hexa(texte[2U * i]);
        int faible = valeur_hexa(texte[(2U * i) + 1U]);

        if (fort < 0 || faible < 0) {
            return false;
        }
        deveui[i] = (uint8_t)((fort << 4) | faible);
    }
    return true;
}

static void ecrire_deveui(
    const uint8_t deveui[BLLL_DEVEUI_TAILLE], char texte[DEVEUI_CHIFFRES + 1])
{
    static const char Hexa[] = "0123456789ABCDEF";
    unsigned i;

    for (i = 0; i < BLLL_DEVEUI_TAILLE; i++) {
        texte[2U * i] = Hexa[deveui[i] >> 4];
        texte[(2U * i) + 1U] = Hexa[deveui[i] & 0x0FU];
    }
    texte[DEVEUI_CHIFFRES] = '\0';
}

/* Un ID utilisable comme niveau de sujet MQTT : ni vide, ni trop long, sans
   séparateur ni joker */
static bool id_valide(const char *id)
{
    size_t longueur = strlen(id);
    size_t i;

    if (longueur == 0 || longueur >= ID_MAX) {
        return false;
    }
    for (i = 0; i < longueur; i++) {
        unsigned char c = (unsigned char)id[i];

        if (c <= ' ' || c == '/' || c == '+' || c == '#' || c == 0x7F) {
            return false;
        }
    }
    return true;
}

/**
 * @brief Encode en base64, alphabet standard avec remplissage, comme
 * frm_payload (mesuré au point 2).
 * @param texte [out] au moins 4 * ((longueur + 2) / 3) + 1 caractères
 */
static void encoder_base64(
    const uint8_t *octets, uint16_t longueur, char *texte)
{
    uint16_t i;
    size_t n = 0;

    for (i = 0; i + 2U < longueur; i += 3U) {
        uint32_t bloc = ((uint32_t)octets[i] << 16) |
            ((uint32_t)octets[i + 1U] << 8) | (uint32_t)octets[i + 2U];

        texte[n++] = Base64[(bloc >> 18) & 0x3FU];
        texte[n++] = Base64[(bloc >> 12) & 0x3FU];
        texte[n++] = Base64[(bloc >> 6) & 0x3FU];
        texte[n++] = Base64[bloc & 0x3FU];
    }
    if (longueur - i == 1U) {
        uint32_t bloc = (uint32_t)octets[i] << 16;

        texte[n++] = Base64[(bloc >> 18) & 0x3FU];
        texte[n++] = Base64[(bloc >> 12) & 0x3FU];
        texte[n++] = '=';
        texte[n++] = '=';
    } else if (longueur - i == 2U) {
        uint32_t bloc =
            ((uint32_t)octets[i] << 16) | ((uint32_t)octets[i + 1U] << 8);

        texte[n++] = Base64[(bloc >> 18) & 0x3FU];
        texte[n++] = Base64[(bloc >> 12) & 0x3FU];
        texte[n++] = Base64[(bloc >> 6) & 0x3FU];
        texte[n++] = '=';
    }
    texte[n] = '\0';
}

static int valeur_base64(char c)
{
    const char *trouve;

    if (c == '\0') {
        return -1;
    }
    trouve = strchr(Base64, c);
    return trouve ? (int)(trouve - Base64) : -1;
}

/**
 * @brief Décode du base64 strict : groupes de 4 caractères, au plus deux
 * '=' à la fin.
 * @return le nombre d'octets, ou -1 si le texte est invalide ou trop long
 */
static int decoder_base64(const char *texte, uint8_t *octets, size_t taille)
{
    size_t longueur = strlen(texte);
    size_t n = 0;
    size_t i;

    if (longueur % 4U != 0) {
        return -1;
    }
    for (i = 0; i < longueur; i += 4U) {
        bool dernier = (i + 4U == longueur);
        int a = valeur_base64(texte[i]);
        int b = valeur_base64(texte[i + 1U]);
        int c = valeur_base64(texte[i + 2U]);
        int d = valeur_base64(texte[i + 3U]);
        uint32_t bloc;
        size_t utiles = 3;

        if (a < 0 || b < 0) {
            return -1;
        }
        if (dernier && texte[i + 2U] == '=' && texte[i + 3U] == '=') {
            utiles = 1;
            c = 0;
            d = 0;
        } else if (dernier && texte[i + 3U] == '=') {
            utiles = 2;
            d = 0;
        }
        if (c < 0 || d < 0) {
            return -1;
        }
        if (n + utiles > taille) {
            return -1;
        }
        bloc = ((uint32_t)a << 18) | ((uint32_t)b << 12) |
            ((uint32_t)c << 6) | (uint32_t)d;
        octets[n++] = (uint8_t)(bloc >> 16);
        if (utiles > 1U) {
            octets[n++] = (uint8_t)(bloc >> 8);
        }
        if (utiles > 2U) {
            octets[n++] = (uint8_t)bloc;
        }
    }
    return (int)n;
}

static struct appareil *chercher_deveui(const uint8_t deveui[BLLL_DEVEUI_TAILLE])
{
    unsigned i;

    for (i = 0; i < BLLL_HUB_NOEUDS; i++) {
        if (Appareils[i].utilise &&
            memcmp(Appareils[i].deveui, deveui, BLLL_DEVEUI_TAILLE) == 0) {
            return &Appareils[i];
        }
    }
    return NULL;
}

/**
 * @brief Apprend DevEUI -> ID ; la plus récente gagne dans les deux sens,
 * comme le hub (hub.c, apprendre).
 */
static void apprendre(const uint8_t deveui[BLLL_DEVEUI_TAILLE], const char *id)
{
    char texte[DEVEUI_CHIFFRES + 1];
    struct appareil *appareil = chercher_deveui(deveui);
    unsigned i;

    ecrire_deveui(deveui, texte);
    if (appareil != NULL) {
        if (strcmp(appareil->id, id) != 0) {
            debug_printf("acces-ttn: DevEUI %s : appareil %s, au lieu de %s\n",
                texte, id, appareil->id);
            snprintf(appareil->id, sizeof(appareil->id), "%s", id);
        }
        return;
    }
    for (i = 0; i < BLLL_HUB_NOEUDS; i++) {
        if (Appareils[i].utilise && strcmp(Appareils[i].id, id) == 0) {
            debug_printf("acces-ttn: appareil %s : DevEUI %s, au lieu de "
                         "l'ancien\n",
                id, texte);
            memcpy(Appareils[i].deveui, deveui, BLLL_DEVEUI_TAILLE);
            return;
        }
    }
    for (i = 0; i < BLLL_HUB_NOEUDS; i++) {
        if (!Appareils[i].utilise) {
            Appareils[i].utilise = true;
            memcpy(Appareils[i].deveui, deveui, BLLL_DEVEUI_TAILLE);
            snprintf(Appareils[i].id, sizeof(Appareils[i].id), "%s", id);
            debug_printf("acces-ttn: appareil %s appris, DevEUI %s\n", id,
                texte);
            return;
        }
    }
    debug_printf("acces-ttn: table pleine (%u), appareil %s non appris\n",
        (unsigned)BLLL_HUB_NOEUDS, id);
}

/**
 * @brief Un uplink : l'appareil est appris, la trame attend dans la file.
 */
static void traiter_up(const cJSON *racine)
{
    const cJSON *ids =
        cJSON_GetObjectItemCaseSensitive(racine, "end_device_ids");
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(ids, "device_id");
    const cJSON *texte_deveui = cJSON_GetObjectItemCaseSensitive(ids, "dev_eui");
    const cJSON *message =
        cJSON_GetObjectItemCaseSensitive(racine, "uplink_message");
    const cJSON *fport = cJSON_GetObjectItemCaseSensitive(message, "f_port");
    const cJSON *charge =
        cJSON_GetObjectItemCaseSensitive(message, "frm_payload");
    uint8_t deveui[BLLL_DEVEUI_TAILLE];
    struct uplink *place;
    int longueur = 0;
    unsigned port = 0;

    if (!cJSON_IsString(id) || !id_valide(id->valuestring) ||
        !cJSON_IsString(texte_deveui) ||
        !lire_deveui(texte_deveui->valuestring, deveui)) {
        debug_printf("acces-ttn: uplink sans ID ni DevEUI valides, ignoré\n");
        return;
    }
    if (!cJSON_IsObject(message)) {
        debug_printf("acces-ttn: uplink de %s sans uplink_message, ignoré\n",
            id->valuestring);
        return;
    }
    apprendre(deveui, id->valuestring);
    /* Champs vides omis par TTN (point 2) : FPort 0, charge vide */
    if (fport != NULL) {
        if (!cJSON_IsNumber(fport) || fport->valuedouble < 0 ||
            fport->valuedouble > 255) {
            debug_printf("acces-ttn: uplink de %s, FPort invalide, ignoré\n",
                id->valuestring);
            return;
        }
        port = (unsigned)fport->valuedouble;
    }
    if (File_Nombre == FILE_MAX) {
        debug_printf("acces-ttn: file pleine (%u), uplink de %s jeté\n",
            (unsigned)FILE_MAX, id->valuestring);
        return;
    }
    place = &File[(File_Debut + File_Nombre) % FILE_MAX];
    if (charge != NULL) {
        if (!cJSON_IsString(charge)) {
            longueur = -1;
        } else {
            longueur = decoder_base64(
                charge->valuestring, place->octets, sizeof(place->octets));
        }
        if (longueur < 0) {
            debug_printf("acces-ttn: uplink de %s, frm_payload invalide, "
                         "ignoré\n",
                id->valuestring);
            return;
        }
    }
    memcpy(place->deveui, deveui, sizeof(place->deveui));
    place->fport = (uint8_t)port;
    place->longueur = (uint16_t)longueur;
    File_Nombre++;
    debug_printf("acces-ttn: uplink de %s (%s), FPort %u, %d octets\n",
        id->valuestring, texte_deveui->valuestring, port, longueur);
}

/**
 * @brief Un downlink en échec : consigné seulement. La forme du message
 * n'a pas été mesurée ; le nom de l'erreur est cherché là où TTN le met
 * pour ses autres erreurs.
 */
static void traiter_echec(const cJSON *racine)
{
    const cJSON *ids =
        cJSON_GetObjectItemCaseSensitive(racine, "end_device_ids");
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(ids, "device_id");
    const cJSON *echec =
        cJSON_GetObjectItemCaseSensitive(racine, "downlink_failed");
    const cJSON *erreur = cJSON_GetObjectItemCaseSensitive(echec, "error");
    const cJSON *nom = cJSON_GetObjectItemCaseSensitive(erreur, "name");

    debug_printf("acces-ttn: downlink vers %s en échec : %s\n",
        cJSON_IsString(id) ? id->valuestring : "un appareil inconnu",
        cJSON_IsString(nom) ? nom->valuestring : "raison inconnue");
}

static void sur_message(struct mosquitto *client, void *donnees,
    const struct mosquitto_message *message)
{
    bool up = false;
    bool echec = false;
    cJSON *racine;

    (void)client;
    (void)donnees;
    mosquitto_topic_matches_sub(Sujet_Up, message->topic, &up);
    mosquitto_topic_matches_sub(Sujet_Echec, message->topic, &echec);
    if (!up && !echec) {
        return;
    }
    if (message->payloadlen <= 0) {
        debug_printf("acces-ttn: message vide sur %s, ignoré\n",
            message->topic);
        return;
    }
    racine = cJSON_ParseWithLength(
        (const char *)message->payload, (size_t)message->payloadlen);
    if (racine == NULL) {
        debug_printf("acces-ttn: JSON invalide sur %s\n", message->topic);
        return;
    }
    if (up) {
        traiter_up(racine);
    } else {
        traiter_echec(racine);
    }
    cJSON_Delete(racine);
}

static void sur_connexion(struct mosquitto *client, void *donnees, int code)
{
    (void)donnees;
    if (code != 0) {
        debug_printf("acces-ttn: connexion refusée : %s\n",
            mosquitto_connack_string(code));
        return;
    }
    Connecte = true;
    Injoignable_Logge = false;
    debug_printf("acces-ttn: connecté à %s:%d\n", Hote, Port);
    mosquitto_subscribe(client, NULL, Sujet_Up, QOS);
    mosquitto_subscribe(client, NULL, Sujet_Echec, QOS);
    debug_printf("acces-ttn: abonné à %s et %s\n", Sujet_Up, Sujet_Echec);
}

static void sur_deconnexion(struct mosquitto *client, void *donnees, int code)
{
    (void)client;
    (void)donnees;
    Connecte = false;
    debug_printf("acces-ttn: déconnecté%s\n",
        code ? " (connexion perdue)" : "");
}

static void dormir(unsigned millisecondes)
{
    struct timespec duree;

    duree.tv_sec = (time_t)(millisecondes / 1000U);
    duree.tv_nsec = (long)(millisecondes % 1000U) * 1000000L;
    nanosleep(&duree, NULL);
}

bool blll_hub_acces_init(void)
{
    const char *hote = getenv("TTN_MQTT_HOST");
    const char *port = getenv("TTN_MQTT_PORT");
    const char *utilisateur = getenv("TTN_MQTT_USER");
    const char *cle = getenv("TTN_API_KEY");
    const char *tls = getenv("TTN_MQTT_TLS");
    bool avec_tls = !(tls && strcmp(tls, "0") == 0);
    char *fin = NULL;
    unsigned long numero = PORT_DEFAUT;
    int code;

    if (hote == NULL || hote[0] == '\0' || strlen(hote) >= sizeof(Hote)) {
        debug_printf("acces-ttn: TTN_MQTT_HOST attendu\n");
        return false;
    }
    if (utilisateur == NULL || !id_valide(utilisateur) ||
        strlen(utilisateur) >= sizeof(Utilisateur)) {
        debug_printf("acces-ttn: TTN_MQTT_USER <application>@<tenant> "
                     "attendu\n");
        return false;
    }
    if (avec_tls && (cle == NULL || cle[0] == '\0')) {
        debug_printf("acces-ttn: TTN_API_KEY attendu\n");
        return false;
    }
    if (port && port[0]) {
        numero = strtoul(port, &fin, 10);
        if (*fin != '\0' || numero == 0 || numero > 65535UL) {
            debug_printf("acces-ttn: TTN_MQTT_PORT de 1 à 65535 attendu\n");
            return false;
        }
    }
    snprintf(Hote, sizeof(Hote), "%s", hote);
    Port = (int)numero;
    snprintf(Utilisateur, sizeof(Utilisateur), "%s", utilisateur);
    snprintf(Sujet_Up, sizeof(Sujet_Up), "v3/%s/devices/+/up", Utilisateur);
    snprintf(Sujet_Echec, sizeof(Sujet_Echec), "v3/%s/devices/+/down/failed",
        Utilisateur);
    mosquitto_lib_init();
    /* Identifiant tiré par la bibliothèque, session propre */
    Client = mosquitto_new(NULL, true, NULL);
    if (Client == NULL) {
        debug_printf("acces-ttn: client MQTT impossible\n");
        return false;
    }
    mosquitto_int_option(
        Client, MOSQ_OPT_PROTOCOL_VERSION, MQTT_PROTOCOL_V311);
    mosquitto_username_pw_set(
        Client, Utilisateur, (cle && cle[0]) ? cle : NULL);
    if (avec_tls) {
        code = mosquitto_tls_set(Client, NULL, CERTIFICATS, NULL, NULL, NULL);
        if (code != MOSQ_ERR_SUCCESS) {
            debug_printf("acces-ttn: TLS impossible (%s)\n",
                mosquitto_strerror(code));
            return false;
        }
    }
    mosquitto_connect_callback_set(Client, sur_connexion);
    mosquitto_disconnect_callback_set(Client, sur_deconnexion);
    mosquitto_message_callback_set(Client, sur_message);
    debug_printf("acces-ttn: serveur %s:%d, %s, utilisateur %s\n", Hote, Port,
        avec_tls ? "TLS" : "sans TLS", Utilisateur);
    Dernier_Essai = time(NULL);
    code = mosquitto_connect(Client, Hote, Port, KEEPALIVE_S);
    if (code != MOSQ_ERR_SUCCESS) {
        debug_printf("acces-ttn: serveur injoignable (%s), nouvel essai "
                     "toutes les %d s\n",
            mosquitto_strerror(code), CONNEXION_INTERVALLE_S);
        Injoignable_Logge = true;
    }
    return true;
}

void blll_hub_acces_task(unsigned timeout)
{
    struct uplink *uplink;
    int code;

    if (Client == NULL) {
        return;
    }
    code = mosquitto_loop(Client, (int)timeout, 1);
    if (code != MOSQ_ERR_SUCCESS) {
        Connecte = false;
        if (time(NULL) - Dernier_Essai >= CONNEXION_INTERVALLE_S) {
            Dernier_Essai = time(NULL);
            code = mosquitto_reconnect(Client);
            if (code != MOSQ_ERR_SUCCESS && !Injoignable_Logge) {
                debug_printf("acces-ttn: serveur injoignable (%s), nouvel "
                             "essai toutes les %d s\n",
                    mosquitto_strerror(code), CONNEXION_INTERVALLE_S);
                Injoignable_Logge = true;
            }
        }
        /* Sans serveur, mosquitto_loop rend la main aussitôt : on attend
           quand même, pour ne pas tourner à vide */
        if (code != MOSQ_ERR_SUCCESS) {
            dormir(timeout);
        }
    }
    /* Un uplink par appel : le hub n'a qu'une place de réception */
    if (File_Nombre > 0) {
        uplink = &File[File_Debut];
        File_Debut = (File_Debut + 1U) % FILE_MAX;
        File_Nombre--;
        blll_hub_receive_uplink(
            uplink->deveui, uplink->fport, uplink->octets, uplink->longueur);
    }
}

bool blll_hub_acces_send(const uint8_t deveui[BLLL_DEVEUI_TAILLE],
    uint8_t fport, const uint8_t *octets, uint16_t longueur)
{
    char texte_deveui[DEVEUI_CHIFFRES + 1];
    char charge[(4U * ((MAX_DOWNLINK + 2U) / 3U)) + 1U];
    char sujet[SUJET_MAX];
    const struct appareil *appareil = chercher_deveui(deveui);
    cJSON *racine;
    cJSON *liste;
    cJSON *downlink;
    char *json;
    int code;

    ecrire_deveui(deveui, texte_deveui);
    if (appareil == NULL) {
        debug_printf("acces-ttn: DevEUI %s sans appareil TTN connu, downlink "
                     "refusé\n",
            texte_deveui);
        return false;
    }
    if (longueur == 0 || longueur > MAX_DOWNLINK) {
        debug_printf("acces-ttn: downlink de %u octets refusé (max %u)\n",
            (unsigned)longueur, MAX_DOWNLINK);
        return false;
    }
    if (!Connecte) {
        debug_printf("acces-ttn: downlink vers %s refusé, serveur "
                     "injoignable\n",
            appareil->id);
        return false;
    }
    encoder_base64(octets, longueur, charge);
    racine = cJSON_CreateObject();
    liste = cJSON_AddArrayToObject(racine, "downlinks");
    downlink = cJSON_CreateObject();
    if (racine == NULL || liste == NULL || downlink == NULL) {
        cJSON_Delete(downlink);
        cJSON_Delete(racine);
        return false;
    }
    cJSON_AddItemToArray(liste, downlink);
    cJSON_AddNumberToObject(downlink, "f_port", (double)fport);
    cJSON_AddStringToObject(downlink, "frm_payload", charge);
    cJSON_AddStringToObject(downlink, "priority", "NORMAL");
    json = cJSON_PrintUnformatted(racine);
    cJSON_Delete(racine);
    if (json == NULL) {
        return false;
    }
    snprintf(sujet, sizeof(sujet), "v3/%s/devices/%s/down/push", Utilisateur,
        appareil->id);
    code = mosquitto_publish(
        Client, NULL, sujet, (int)strlen(json), json, QOS, false);
    cJSON_free(json);
    if (code != MOSQ_ERR_SUCCESS) {
        debug_printf("acces-ttn: downlink vers %s refusé, publication "
                     "impossible (%s)\n",
            appareil->id, mosquitto_strerror(code));
        return false;
    }
    debug_printf("acces-ttn: downlink vers %s, FPort %u, %u octets\n",
        appareil->id, (unsigned)fport, (unsigned)longueur);
    return true;
}

bool blll_hub_acces_send_groupe(
    uint8_t fport, const uint8_t *octets, uint16_t longueur)
{
    BACNET_VMAC_ENTRY entree;
    unsigned nombre = blll_hub_vmac_count();
    unsigned parties = 0;
    unsigned i;

    /* Une copie par membre de la BLLL connu du hub (point 5, E1) */
    if (nombre == 0) {
        debug_printf("acces-ttn: diffusion, aucun nœud connu, rien "
                     "envoyé\n");
        return true;
    }
    for (i = 0; i < nombre; i++) {
        if (blll_hub_vmac_entry_by_index(i, &entree) &&
            entree.native_mac_address_len == BLLL_DEVEUI_TAILLE &&
            blll_hub_acces_send(
                entree.native_mac_address, fport, octets, longueur)) {
            parties++;
        }
    }
    debug_printf("acces-ttn: diffusion, %u copie%s sur %u\n", parties,
        (parties > 1U) ? "s" : "", nombre);
    return parties == nombre;
}

uint16_t blll_hub_acces_max_downlink(void)
{
    return MAX_DOWNLINK;
}
