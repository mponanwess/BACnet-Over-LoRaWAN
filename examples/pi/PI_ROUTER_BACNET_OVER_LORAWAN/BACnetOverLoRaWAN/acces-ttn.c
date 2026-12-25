/**
 * @file
 * @brief Accès TTN côté serveur (étape 3) : le hub parle à l'application
 * TTN par MQTT, comme mesuré à la branche 10, point 2 (TLS, MQTT 3.1.1,
 * QoS 0, champs vides omis par TTN) :
 *
 *   reçu    v3/<utilisateur>/devices/+/up               uplink, remis au hub
 *   reçu    v3/<utilisateur>/devices/+/down/sent        downlink émis
 *   reçu    v3/<utilisateur>/devices/+/down/failed      downlink en échec
 *   envoyé  v3/<utilisateur>/devices/<ID>/down/push     premier envoi
 *   envoyé  v3/<utilisateur>/devices/<ID>/down/replace  renvoi
 *           {"downlinks":[{"f_port":22,"frm_payload":"<base64>",
 *                          "priority":"NORMAL"}]}
 *   envoyé  v3/<utilisateur>/devices/<groupe>/down/push  diffusion
 *           la même chose, plus "class_b_c":{"gateways":[{"gateway_ids":
 *           {"gateway_id":"<passerelle>"}}]}
 *
 * Il fournit l'interface B du hub. Les sujets portent l'ID TTN de
 * l'appareil, les uplinks portent aussi son DevEUI : l'accès apprend
 * DevEUI -> ID sur chaque uplink, la plus récente gagne, comme le hub.
 * Table pleine : l'appareil entendu il y a le plus longtemps, parmi ceux
 * qui n'ont aucun downlink en attente, laisse sa place au nouveau ; il ne
 * reçoit plus de downlink avant son prochain uplink, qui le rapprend.
 * Sans cela, une place ne serait jamais rendue : la table apprend aussi
 * les appareils de l'application qui ne sont pas des nœuds BLLL.
 * Une diffusion part en un seul downlink multicast (TS001-1.0.4 §15.1,
 * p. 77) vers l'appareil multicast de l'application, TTN_GROUPE, par la
 * passerelle TTN_PASSERELLE : TTN ne sait pas quelle passerelle atteint
 * les membres d'un groupe, il faut la nommer à chaque envoi. Elle atteint
 * ainsi aussi les nœuds que le hub n'a pas encore entendus, par exemple
 * après son redémarrage. Seule exception, un fragment de diffusion part en
 * copies, par la file de chaque nœud connu : en groupe, il pourrait
 * s'intercaler entre les fragments d'un downlink adressé à un nœud, qui
 * jetterait alors les deux paquets ou l'un d'eux (RFC 9011 §5.6, p. 11 ;
 * schc.h). Mesuré le 2026-12-22
 * (logs/2026-12-22-multicast-mesure.txt) : le groupe, ABP et classe C, doit
 * avoir la RX2 des nœuds (TS001-1.0.4 §15, p. 76-77), soit DR3 chez TTN,
 * réglée avant son premier downlink ou suivie d'un reset de son état MAC ;
 * chaque module garde le groupe (AT+LW=MC du LoRa-E5). Pas de renvoi : un
 * downlink multicast n'est jamais confirmé. Sans TTN_GROUPE, une diffusion
 * devient une copie par nœud de la table des VMAC du hub, pas par appareil
 * connu de TTN : l'application peut contenir d'autres appareils, qui ne
 * sont pas membres de la BLLL. Le FPort n'est pas filtré ici : c'est le
 * rôle du hub.
 *
 * Renvoi, mesuré sur TTN le 2026-12-22 : TTN publie down/sent seulement
 * quand la passerelle a accusé l'émission (gs:tx_ack), et rien pour un
 * downlink de classe C qu'elle n'émet pas, pas même down/failed. L'accès
 * garde donc les downlinks de chaque nœud dans une file et n'en publie
 * qu'un à la fois : le suivant part au down/sent du précédent, ce qui
 * garde aussi les fragments SCHC dans l'ordre que le nœud exige (schc.h).
 * Sans down/sent à l'échéance (RENVOI_DELAI_MS après l'envoi, ou
 * RENVOI_APRES_UP_MS après le dernier uplink du nœud), il renvoie le
 * downlink par down/replace, qui le retire de la file de TTN s'il y attend
 * encore, au lieu de le laisser partir en double ; après RENVOIS_MAX
 * renvois, il l'abandonne et la reprise de BACnet prend le relais
 * (135-2020, 5.4.4). Chaque renvoi est une nouvelle trame, avec un nouveau
 * FCnt (TS001-1.0.4, 4.3.1.3, p. 21). Un down/sent en retard ou perdu
 * (QoS 0) fait un doublon, accepté pour l'instant.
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
 *   TTN_GROUPE      l'ID de l'appareil multicast ; vide : une copie par nœud
 *   TTN_PASSERELLE  l'ID de la passerelle des diffusions, avec TTN_GROUPE
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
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
#include "schc.h"

#define QOS 0
#define KEEPALIVE_S 30
#define PORT_DEFAUT 8883UL
/* Les certificats du système, comme mosquitto_sub --capath au point 2 */
#define CERTIFICATS "/etc/ssl/certs"
/* Nouvel essai de connexion toutes les 5 s */
#define CONNEXION_INTERVALLE_S 5
/* Un downlink de classe C part en RX2 ; TTN ne dit pas d'avance à quel
   débit : 51 octets passent à tous les débits de l'EU868 (RP002,
   tableau 12, DR0 à DR2 ; point 3b), donc aussi au groupe, en DR3 */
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
/* Renvoi d'un downlink sans down/sent, mesuré le 2026-12-22 : en classe
   C, down/sent arrive 0,67 à 1,01 s après la mise en file ; juste après un
   uplink, TTN garde le downlink pour RX1 (5 s) ou RX2 (6 s), et down/sent
   arrive jusqu'à 6,6 s après l'uplink. Ces délais supposent la classe C :
   en classe A, un downlink attendrait l'uplink suivant dans la file de TTN,
   et down/replace retirerait sans rien dire ceux qui y attendent encore
   (essai R du 2026-12-22) */
#define RENVOI_DELAI_MS 3000U
#define RENVOI_APRES_UP_MS 7500U
#define RENVOIS_MAX 2U
/* Fragments d'une trame de BLLL_TRAME_MAX octets : paquet SCHC d'un octet
   de plus, tuiles de MAX_DOWNLINK - 1 octets, et le RCS de 4 octets dans
   le dernier (schc.h) */
#define FRAGMENTS_MAX                                                     \
    ((SCHC_PAQUET_MAX + SCHC_RCS + (MAX_DOWNLINK - SCHC_ENTETE) - 1U) /   \
        (MAX_DOWNLINK - SCHC_ENTETE))
/* Downlinks en attente par nœud : deux trames de la plus grande taille */
#define DESCENTE_FILE (2U * FRAGMENTS_MAX)

struct descente {
    uint8_t fport;
    uint8_t longueur;
    uint8_t octets[MAX_DOWNLINK];
};

struct appareil {
    bool utilise;
    uint8_t deveui[BLLL_DEVEUI_TAILLE];
    char id[ID_MAX];
    /* Réception de son dernier uplink, en ms ; 0 avant le premier */
    uint64_t dernier_up;
    /* Ses downlinks en attente ; le premier est en cours dès qu'il est
       publié */
    struct descente file[DESCENTE_FILE];
    unsigned debut;
    unsigned nombre;
    /* Publications du premier, 0 avant son premier envoi */
    unsigned essais;
    /* Sa dernière publication et l'échéance de son down/sent, en ms */
    uint64_t publie;
    uint64_t echeance;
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
/* L'appareil multicast et la passerelle des diffusions ; vides : copies */
static char Groupe[ID_MAX];
static char Passerelle[ID_MAX];
static bool Connecte;
static bool Injoignable_Logge;
static time_t Dernier_Essai;
static char Sujet_Up[SUJET_MAX];
static char Sujet_Emis[SUJET_MAX];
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

/* Horloge monotone, en millisecondes */
static uint64_t maintenant_ms(void)
{
    struct timespec instant;

    clock_gettime(CLOCK_MONOTONIC, &instant);
    return ((uint64_t)instant.tv_sec * 1000U) +
        ((uint64_t)instant.tv_nsec / 1000000U);
}

/**
 * @brief Échéance du down/sent d'un downlink publié à l'instant envoi :
 * RENVOI_DELAI_MS plus tard, ou RENVOI_APRES_UP_MS après le dernier uplink
 * du nœud si c'est plus tard.
 */
static uint64_t calculer_echeance(
    const struct appareil *appareil, uint64_t envoi)
{
    uint64_t fin = envoi + RENVOI_DELAI_MS;

    if (appareil->dernier_up != 0 &&
        appareil->dernier_up + RENVOI_APRES_UP_MS > fin) {
        fin = appareil->dernier_up + RENVOI_APRES_UP_MS;
    }
    return fin;
}

/* Oublie les downlinks en attente et le dernier uplink d'un appareil */
static void vider(struct appareil *appareil)
{
    if (appareil->nombre > 0) {
        debug_printf("acces-ttn: %u downlink(s) vers %s jeté(s)\n",
            appareil->nombre, appareil->id);
    }
    appareil->debut = 0;
    appareil->nombre = 0;
    appareil->essais = 0;
    appareil->dernier_up = 0;
}

/* Le premier downlink de la file en sort, émis ou abandonné */
static void retirer_premier(struct appareil *appareil)
{
    appareil->debut = (appareil->debut + 1U) % DESCENTE_FILE;
    appareil->nombre--;
    appareil->essais = 0;
}

/**
 * @brief Publie un downlink vers l'appareil id, par down/<operation>.
 * @param passerelle la passerelle qui l'émet, pour un groupe ; NULL : TTN
 * la choisit d'après les uplinks de l'appareil
 * @return false si la publication est impossible
 */
static bool publier_downlink(const char *id, const char *operation,
    uint8_t fport, const uint8_t *octets, uint16_t longueur,
    const char *passerelle)
{
    char charge[(4U * ((MAX_DOWNLINK + 2U) / 3U)) + 1U];
    char sujet[SUJET_MAX];
    cJSON *racine;
    cJSON *liste;
    cJSON *downlink;
    cJSON *classe_b_c;
    cJSON *passerelles;
    cJSON *chemin;
    cJSON *ids;
    char *json;
    int code;

    if (longueur > MAX_DOWNLINK) {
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
    if (passerelle != NULL) {
        classe_b_c = cJSON_AddObjectToObject(downlink, "class_b_c");
        passerelles = cJSON_AddArrayToObject(classe_b_c, "gateways");
        chemin = cJSON_CreateObject();
        cJSON_AddItemToArray(passerelles, chemin);
        ids = cJSON_AddObjectToObject(chemin, "gateway_ids");
        if (cJSON_AddStringToObject(ids, "gateway_id", passerelle) == NULL) {
            cJSON_Delete(racine);
            return false;
        }
    }
    json = cJSON_PrintUnformatted(racine);
    cJSON_Delete(racine);
    if (json == NULL) {
        return false;
    }
    snprintf(sujet, sizeof(sujet), "v3/%s/devices/%s/down/%s", Utilisateur,
        id, operation);
    code = mosquitto_publish(
        Client, NULL, sujet, (int)strlen(json), json, QOS, false);
    cJSON_free(json);
    if (code != MOSQ_ERR_SUCCESS) {
        debug_printf("acces-ttn: down/%s vers %s impossible (%s)\n",
            operation, id, mosquitto_strerror(code));
        return false;
    }
    return true;
}

/**
 * @brief Publie le premier downlink de la file : par down/push au premier
 * envoi, par down/replace pour un renvoi.
 * @return false si la publication est impossible
 */
static bool publier(const struct appareil *appareil, bool renvoi)
{
    const struct descente *premier = &appareil->file[appareil->debut];

    return publier_downlink(appareil->id, renvoi ? "replace" : "push",
        premier->fport, premier->octets, premier->longueur, NULL);
}

/**
 * @brief Fait avancer la file d'un nœud : publie son premier downlink s'il
 * n'est pas encore parti, le renvoie s'il n'a pas eu de down/sent à
 * l'échéance, ou l'abandonne après RENVOIS_MAX renvois et passe au
 * suivant. Une publication impossible compte comme un envoi : sans
 * serveur, la file se vide d'elle-même.
 */
static void avancer(struct appareil *appareil, uint64_t maintenant)
{
    const struct descente *premier;

    while (appareil->nombre > 0) {
        premier = &appareil->file[appareil->debut];
        if (appareil->essais > 0 && maintenant < appareil->echeance) {
            return;
        }
        if (appareil->essais > RENVOIS_MAX) {
            debug_printf("acces-ttn: downlink vers %s abandonné, FPort %u, "
                         "%u octets : pas de down/sent après %u renvois\n",
                appareil->id, (unsigned)premier->fport,
                (unsigned)premier->longueur, RENVOIS_MAX);
            retirer_premier(appareil);
            continue;
        }
        if (appareil->essais == 0) {
            debug_printf("acces-ttn: down/push vers %s, FPort %u, %u octets "
                         "(%u en file)\n",
                appareil->id, (unsigned)premier->fport,
                (unsigned)premier->longueur, appareil->nombre);
        } else {
            debug_printf("acces-ttn: pas de down/sent de %s en %lu ms, "
                         "down/replace, renvoi %u sur %u\n",
                appareil->id, (unsigned long)(maintenant - appareil->publie),
                appareil->essais, RENVOIS_MAX);
        }
        publier(appareil, appareil->essais > 0);
        appareil->essais++;
        appareil->publie = maintenant;
        appareil->echeance = calculer_echeance(appareil, maintenant);
        return;
    }
}

/**
 * @brief Table pleine : l'appareil entendu il y a le plus longtemps, parmi
 * ceux qui n'ont aucun downlink en attente, laisse sa place au nouveau.
 * @param texte le DevEUI du nouveau, en texte, pour le log
 * @return false si tous les appareils ont un downlink en attente
 */
static bool remplacer_ancien(const uint8_t deveui[BLLL_DEVEUI_TAILLE],
    const char *texte, const char *id)
{
    char ancien[DEVEUI_CHIFFRES + 1];
    struct appareil *place = NULL;
    unsigned i;

    for (i = 0; i < BLLL_HUB_NOEUDS; i++) {
        if (Appareils[i].nombre == 0 &&
            (place == NULL || Appareils[i].dernier_up < place->dernier_up)) {
            place = &Appareils[i];
        }
    }
    if (place == NULL) {
        return false;
    }
    ecrire_deveui(place->deveui, ancien);
    debug_printf("acces-ttn: table pleine (%u), appareil %s (DevEUI %s, "
                 "sans uplink depuis %lu s) remplacé par %s (DevEUI %s)\n",
        (unsigned)BLLL_HUB_NOEUDS, place->id, ancien,
        (unsigned long)((maintenant_ms() - place->dernier_up) / 1000U), id,
        texte);
    vider(place);
    memcpy(place->deveui, deveui, BLLL_DEVEUI_TAILLE);
    snprintf(place->id, sizeof(place->id), "%s", id);
    return true;
}

/**
 * @brief Apprend DevEUI -> ID ; la plus récente gagne dans les deux sens,
 * comme le hub (hub.c, apprendre). Table pleine : remplacer_ancien.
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
            /* Ses downlinks en attente étaient pour l'ancien nœud */
            vider(&Appareils[i]);
            memcpy(Appareils[i].deveui, deveui, BLLL_DEVEUI_TAILLE);
            return;
        }
    }
    for (i = 0; i < BLLL_HUB_NOEUDS; i++) {
        if (!Appareils[i].utilise) {
            Appareils[i].utilise = true;
            vider(&Appareils[i]);
            memcpy(Appareils[i].deveui, deveui, BLLL_DEVEUI_TAILLE);
            snprintf(Appareils[i].id, sizeof(Appareils[i].id), "%s", id);
            debug_printf("acces-ttn: appareil %s appris, DevEUI %s\n", id,
                texte);
            return;
        }
    }
    if (!remplacer_ancien(deveui, texte, id)) {
        debug_printf("acces-ttn: table pleine (%u), tous avec un downlink en "
                     "attente, appareil %s non appris\n",
            (unsigned)BLLL_HUB_NOEUDS, id);
    }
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
    struct appareil *appareil;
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
    appareil = chercher_deveui(deveui);
    if (appareil != NULL) {
        /* TTN garde un downlink pas encore planifié pour RX1 ou RX2 de cet
           uplink : l'échéance du downlink en cours recule */
        appareil->dernier_up = maintenant_ms();
        if (appareil->essais > 0) {
            appareil->echeance =
                calculer_echeance(appareil, appareil->publie);
        }
    }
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
 * @brief Un downlink émis, accusé par la passerelle : s'il s'agit du
 * downlink en cours de ce nœud, quel que soit l'envoi qui est parti, il
 * sort de la file, et le suivant part au prochain tour de l'accès.
 * Rapprochement par le DevEUI, le FPort et la charge, en clair dans
 * down/sent (mesuré le 2026-12-22).
 */
static void traiter_emis(const cJSON *racine)
{
    const cJSON *ids =
        cJSON_GetObjectItemCaseSensitive(racine, "end_device_ids");
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(ids, "device_id");
    const cJSON *texte_deveui =
        cJSON_GetObjectItemCaseSensitive(ids, "dev_eui");
    const cJSON *emis =
        cJSON_GetObjectItemCaseSensitive(racine, "downlink_sent");
    const cJSON *compteur = cJSON_GetObjectItemCaseSensitive(emis, "f_cnt");
    const cJSON *fport = cJSON_GetObjectItemCaseSensitive(emis, "f_port");
    const cJSON *charge =
        cJSON_GetObjectItemCaseSensitive(emis, "frm_payload");
    uint8_t deveui[BLLL_DEVEUI_TAILLE];
    uint8_t octets[MAX_DOWNLINK];
    struct appareil *appareil;
    const struct descente *premier;
    int longueur = -1;

    if (Groupe[0] != '\0' && cJSON_IsString(id) &&
        strcmp(id->valuestring, Groupe) == 0) {
        /* Une diffusion, que rien n'attend : consignée seulement */
        debug_printf("acces-ttn: down/sent du groupe %s, FPort %d, FCnt "
                     "%d\n",
            Groupe, cJSON_IsNumber(fport) ? fport->valueint : -1,
            cJSON_IsNumber(compteur) ? compteur->valueint : 0);
        return;
    }
    if (!cJSON_IsString(texte_deveui) ||
        !lire_deveui(texte_deveui->valuestring, deveui)) {
        return;
    }
    appareil = chercher_deveui(deveui);
    if (appareil == NULL) {
        return;
    }
    if (cJSON_IsString(charge)) {
        longueur =
            decoder_base64(charge->valuestring, octets, sizeof(octets));
    }
    premier = &appareil->file[appareil->debut];
    if (appareil->nombre == 0 || appareil->essais == 0 ||
        !cJSON_IsNumber(fport) || fport->valueint != (int)premier->fport ||
        longueur != (int)premier->longueur ||
        memcmp(octets, premier->octets, premier->longueur) != 0) {
        debug_printf("acces-ttn: down/sent de %s, pas le downlink en cours, "
                     "ignoré\n",
            appareil->id);
        return;
    }
    debug_printf("acces-ttn: down/sent de %s, FPort %u, %u octets, %lu ms "
                 "après l'envoi %u\n",
        appareil->id, (unsigned)premier->fport, (unsigned)premier->longueur,
        (unsigned long)(maintenant_ms() - appareil->publie),
        appareil->essais);
    retirer_premier(appareil);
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
    bool emis = false;
    bool echec = false;
    cJSON *racine;

    (void)client;
    (void)donnees;
    mosquitto_topic_matches_sub(Sujet_Up, message->topic, &up);
    mosquitto_topic_matches_sub(Sujet_Emis, message->topic, &emis);
    mosquitto_topic_matches_sub(Sujet_Echec, message->topic, &echec);
    if (!up && !emis && !echec) {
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
    } else if (emis) {
        traiter_emis(racine);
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
    mosquitto_subscribe(client, NULL, Sujet_Emis, QOS);
    mosquitto_subscribe(client, NULL, Sujet_Echec, QOS);
    debug_printf("acces-ttn: abonné à %s, %s et %s\n", Sujet_Up, Sujet_Emis,
        Sujet_Echec);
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
    const char *groupe = getenv("TTN_GROUPE");
    const char *passerelle = getenv("TTN_PASSERELLE");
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
    if (groupe != NULL && groupe[0] != '\0') {
        if (!id_valide(groupe) || passerelle == NULL ||
            !id_valide(passerelle)) {
            debug_printf("acces-ttn: TTN_GROUPE et TTN_PASSERELLE, deux "
                         "ID TTN, attendus ensemble\n");
            return false;
        }
        snprintf(Groupe, sizeof(Groupe), "%s", groupe);
        snprintf(Passerelle, sizeof(Passerelle), "%s", passerelle);
    }
    snprintf(Hote, sizeof(Hote), "%s", hote);
    Port = (int)numero;
    snprintf(Utilisateur, sizeof(Utilisateur), "%s", utilisateur);
    snprintf(Sujet_Up, sizeof(Sujet_Up), "v3/%s/devices/+/up", Utilisateur);
    snprintf(Sujet_Emis, sizeof(Sujet_Emis), "v3/%s/devices/+/down/sent",
        Utilisateur);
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
    if (Groupe[0] != '\0') {
        debug_printf("acces-ttn: diffusion en multicast vers %s, par la "
                     "passerelle %s\n",
            Groupe, Passerelle);
    } else {
        debug_printf("acces-ttn: diffusion en une copie par nœud connu "
                     "(TTN_GROUPE vide)\n");
    }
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
    uint64_t maintenant;
    unsigned i;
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
    /* Les files de downlinks : premier envoi, renvoi ou abandon */
    maintenant = maintenant_ms();
    for (i = 0; i < BLLL_HUB_NOEUDS; i++) {
        if (Appareils[i].utilise && Appareils[i].nombre > 0) {
            avancer(&Appareils[i], maintenant);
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
    struct appareil *appareil = chercher_deveui(deveui);
    struct descente *place;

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
    if (appareil->nombre == DESCENTE_FILE) {
        debug_printf("acces-ttn: file de %s pleine (%u), downlink refusé\n",
            appareil->id, (unsigned)DESCENTE_FILE);
        return false;
    }
    place =
        &appareil->file[(appareil->debut + appareil->nombre) % DESCENTE_FILE];
    place->fport = fport;
    place->longueur = (uint8_t)longueur;
    memcpy(place->octets, octets, longueur);
    appareil->nombre++;
    /* Le premier part tout de suite ; les suivants attendent son down/sent */
    avancer(appareil, maintenant_ms());
    return true;
}

bool blll_hub_acces_send_groupe(
    uint8_t fport, const uint8_t *octets, uint16_t longueur)
{
    BACNET_VMAC_ENTRY entree;
    unsigned nombre = blll_hub_vmac_count();
    unsigned parties = 0;
    unsigned i;

    if (Groupe[0] != '\0' && fport != BLLL_FPORT_FRAGMENT_DESCENTE) {
        /* Un seul downlink pour tous les nœuds, même ceux que le hub n'a
           pas encore entendus ; un fragment, lui, part en copies (en-tête
           du fichier) */
        if (!Connecte || !publier_downlink(Groupe, "push", fport, octets,
                             longueur, Passerelle)) {
            debug_printf("acces-ttn: diffusion vers %s impossible\n",
                Groupe);
            return false;
        }
        debug_printf("acces-ttn: diffusion, down/push vers %s, FPort %u, "
                     "%u octets\n",
            Groupe, (unsigned)fport, (unsigned)longueur);
        return true;
    }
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
