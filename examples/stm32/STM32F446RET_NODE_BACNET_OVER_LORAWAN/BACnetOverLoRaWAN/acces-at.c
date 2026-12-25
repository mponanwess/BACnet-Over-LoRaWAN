/**
 * @file
 * @brief Accès AT : l'interface B de la bibliothèque blll directement sur
 * le port série du LoRa-E5, sans bus MQTT, pour un nœud sur
 * microcontrôleur.
 *
 * La logique est celle de lora-modem (dev/lora-modem/src/main.c) : vérifier
 * puis régler le module, rejoindre le réseau en OTAA, relire le débit et la
 * taille maximale après chaque trame, et n'envoyer qu'une trame à la fois.
 * Son analyseur AT (at.c) et l'interface de son port série (serial.h) sont
 * repris tels quels ; la plate-forme fournit serial.h et acces_at_pause
 * (acces-at.h).
 *
 * blll_acces_pret dit si le module prend une trame tout de suite ; sinon la
 * bibliothèque la garde dans sa file d'envoi. Un downlink au plus est remis
 * par appel de blll_acces_task, comme la bibliothèque l'attend (blll.c).
 *
 * L'heure du réseau, comme lora-modem : tant que la bibliothèque la veut
 * (blll_heure_voulue), chaque trame plus courte que la taille maximale
 * emporte une DeviceTimeReq (TS001-1.0.4 §5.9, p. 41) : AT+LW=DTR avant elle
 * (4.28.14 de la spécification AT).
 * Après son « Done », l'horloge du module, réglée par la DeviceTimeAns, est
 * lue (AT+RTC=UTCMS, 4.33) et remise à la bibliothèque, en UTC, par
 * blll_receive_heure. Elle part du 2000-01-01 à la mise sous tension : avant
 * une première réponse, rien n'est remis.
 *
 * Réglages par variables d'environnement, absentes sur microcontrôleur :
 *   SERIAL_PORT     port du module (ACCES_AT_PORT, /dev/lora-e5 par défaut)
 *   APPEUI, APPKEY  clés LoRaWAN ; absentes : celles du module sont gardées
 *   LORAWAN_CLASS   A, ou C par défaut
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <ctype.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bacnet/datetime.h"
#include "bacnet/basic/sys/debug.h"
#include "bacnet/basic/sys/mstimer.h"

#include "acces-at.h"
#include "at.h"
#include "blll.h"
#include "serial.h"

/* Port par défaut ; sur microcontrôleur, le nom de l'USART, pour les logs */
#ifndef ACCES_AT_PORT
#define ACCES_AT_PORT "/dev/lora-e5"
#endif
/* Mêmes délais que lora-modem (main.c) */
#define OUVERTURE_MS 5000U
#define COURT_MS 3000U
#define JOIN_MS 30000U
#define ENVOI_MS 20000U
/* Chaque nouvel envoi d'une trame confirmée vient 3 à 10 s après le
   précédent (AT+RETRY, 4.17 de la spécification AT), plus son temps
   d'antenne et ses fenêtres de réception */
#define RENVOI_CONFIRME_MS 15000U
#define JOIN_DELAI_MIN_S 10U
#define JOIN_DELAI_MAX_S 600U
/* Quand le module refuse pour rapport cyclique sans donner de délai */
#define RAPPORT_CYCLIQUE_MS 10000U
/* Pause entre deux tours de blll_acces_task */
#define PAUSE_MS 10U
/* Tant que le module n'a pas donné sa taille : le plus petit de l'EU868
   (RP002-1.0.4, tableau 12, DR0 à DR2), comme acces-mqtt */
#define TAILLE_INCONNUE 51U
/* Ports applicatifs de LoRaWAN (TS001 4.3.2) */
#define FPORT_MIN 1U
#define FPORT_MAX 223U
/* Comme lora-modem (PAYLOAD_MAX) */
#define OCTETS_MAX 255U
#define COMMANDE_MAX ((2U * OCTETS_MAX) + 16U)
#define EUI_CHIFFRES 16U
#define CLE_CHIFFRES 32U
#define IDENTITE_NOMBRE 4U
#define REGLAGES_MAX 6U
#define ERREUR_MAX 96U
/* Avant, l'horloge du module est celle de sa mise sous tension, pas celle
   du réseau (lora-modem) */
#define HORLOGE_ANNEE_MIN 2020U

/* Étapes de l'envoi d'une trame */
#define ETAPE_PORT 0U
#define ETAPE_TRAME 1U
#define ETAPE_HEURE 2U
#define ETAPE_HORLOGE 3U

enum phase {
    FERME, /* port fermé, rouvert toutes les 5 s */
    REGLAGE, /* vérification et réglage du module */
    JOIN, /* join en cours, ou attente du prochain essai */
    DEBIT, /* lecture du débit et de la taille maximale */
    PRET, /* join fait, aucune trame en cours */
    ENVOI /* une trame en cours */
};

/* Un réglage du module : lu d'abord, écrit seulement s'il diffère, car une
   écriture peut mettre fin à la session LoRaWAN (lora-modem) */
struct reglage {
    const char *nom;
    char lecture[32]; /* vide : écrit sans lecture, comme l'AppKey */
    char attendu[48];
    char ecriture[64];
    bool secret;
};

/* Vérifier le module, lire ce que TTN doit connaître, puis le nombre
   d'envois d'une trame confirmée */
static const char *const Identite[IDENTITE_NOMBRE] = {
    "AT", "AT+VER", "AT+ID=DevEui", "AT+RETRY"
};

static char Port_Serie[128];
static char App_Eui[EUI_CHIFFRES + 1];
static char App_Key[CLE_CHIFFRES + 1];
static char Classe = 'C';
static struct reglage Reglages[REGLAGES_MAX];
static unsigned Reglages_Nombre;

static enum phase Phase = FERME;
static unsigned Etape; /* commande en cours dans la phase */
static bool Ecriture; /* le réglage en cours est écrit */
static uint64_t Prochaine_Ouverture_ms;
static uint64_t Prochain_Join_ms;
static uint64_t Prochain_Debit_ms;
static unsigned Join_Delai_s = JOIN_DELAI_MIN_S;
static int Fport_Module = -1; /* FPort réglé dans le module, -1 inconnu */
static unsigned Emissions = 1; /* d'une trame confirmée, d'après AT+RETRY */
static char Erreur[ERREUR_MAX];
static bool Joined;
static uint16_t Max_Payload = TAILLE_INCONNUE;
static unsigned Dr;
static unsigned Dr_Logge = UINT_MAX;
static uint16_t Taille_Loggee;
static bool Deveui_Connu;
static uint8_t Deveui[BLLL_DEVEUI_TAILLE];
/* Passé à vrai quand le module redevient prêt : blll_acces_task rend la
   main tout de suite, pour que la file d'envoi reparte */
static bool Devenu_Pret;

/* La trame en cours */
static unsigned long Trame_Numero;
static bool Trame_Confirmee;
static unsigned Trame_Fport;
static uint16_t Trame_Longueur;
static char Trame_Hexa[(2U * OCTETS_MAX) + 1U];
static bool Trame_Heure; /* une DeviceTimeReq part avec la trame */
static bool Heure_Demandee; /* AT+LW=DTR est fait pour cette trame */

/* Un downlink reçu, remis à la bibliothèque à la fin de blll_acces_task */
static bool Attente_Pleine;
static uint8_t Attente_Fport;
static uint16_t Attente_Longueur;
static uint8_t Attente_Octets[OCTETS_MAX];

static void fermer(uint64_t maintenant, const char *raison);
static void envoyer_reglage(uint64_t maintenant);
static void envoyer_trame(uint64_t maintenant);

/**
 * @brief L'horloge de bacnet-stack sur 64 bits : mstimer_now fait le tour
 * en 49 jours quand unsigned long a 32 bits. Appelée au moins une fois par
 * seconde par la boucle du nœud, elle ne manque aucun tour.
 */
static uint64_t maintenant_ms(void)
{
    static unsigned long precedent;
    static uint64_t tours;
    unsigned long t = mstimer_now();

    if (t < precedent) {
        tours += (uint64_t)ULONG_MAX + 1U;
    }
    precedent = t;
    return tours + t;
}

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

/* Une raison d'arrêt n'est écrite qu'à son premier passage */
static void noter_erreur(const char *texte)
{
    if (strcmp(Erreur, texte) != 0) {
        snprintf(Erreur, sizeof(Erreur), "%s", texte);
        debug_printf("acces-at: %s\n", texte);
    }
}

static void commande(const char *texte, enum at_kind kind, bool secret,
    uint32_t delai_ms, uint64_t maintenant)
{
    if (!at_send(texte, kind, secret, delai_ms, maintenant)) {
        fermer(maintenant, "écriture impossible sur le port série");
    }
}

/* --- Réglages ---------------------------------------------------------- */

/**
 * @brief Lit une clé de chiffres hexadécimaux, écrite comme la console TTN
 * l'affiche : « 3050… », « 30:50:… » ou « 30 50 … ». Absente ou invalide :
 * dst reste vide et la clé du module est gardée.
 */
static void lire_cle(const char *nom, size_t chiffres, char *dst)
{
    const char *valeur = getenv(nom);
    size_t n = 0;

    dst[0] = '\0';
    if (valeur == NULL) {
        return;
    }
    for (; *valeur != '\0'; valeur++) {
        if (*valeur == ':' || *valeur == ' ' || *valeur == '-') {
            continue;
        }
        if (!isxdigit((unsigned char)*valeur) || n == chiffres) {
            break;
        }
        dst[n++] = (char)toupper((unsigned char)*valeur);
    }
    dst[n] = '\0';
    if (*valeur != '\0' || (n != 0 && n != chiffres)) {
        debug_printf("acces-at: %s : %u chiffres hexadécimaux attendus, "
                     "clé du module gardée\n",
            nom, (unsigned)chiffres);
        dst[0] = '\0';
    }
}

static void ajouter_reglage(const char *nom, const char *lecture,
    const char *attendu, const char *ecriture, bool secret)
{
    struct reglage *reglage = &Reglages[Reglages_Nombre++];

    reglage->nom = nom;
    snprintf(reglage->lecture, sizeof(reglage->lecture), "%s", lecture);
    snprintf(reglage->attendu, sizeof(reglage->attendu), "%s", attendu);
    snprintf(reglage->ecriture, sizeof(reglage->ecriture), "%s", ecriture);
    reglage->secret = secret;
}

/* Les mêmes réglages que lora-modem (build_settings) */
static void construire_reglages(void)
{
    char attendu[48];
    char ecriture[64];
    unsigned i;

    Reglages_Nombre = 0;
    ajouter_reglage("mode OTAA", "AT+MODE", "LWOTAA", "AT+MODE=LWOTAA", false);
    ajouter_reglage("bande EU868", "AT+DR", "EU868", "AT+DR=EU868", false);
    if (App_Eui[0] != '\0') {
        /* Le module affiche l'AppEui comme 01:23:45:67:89:AB:CD:EF */
        for (i = 0; i < EUI_CHIFFRES / 2U; i++) {
            snprintf(&attendu[3U * i], sizeof(attendu) - (3U * i), "%c%c%s",
                App_Eui[2U * i], App_Eui[(2U * i) + 1U],
                (i + 1U < EUI_CHIFFRES / 2U) ? ":" : "");
        }
        snprintf(ecriture, sizeof(ecriture), "AT+ID=AppEui,\"%s\"", App_Eui);
        ajouter_reglage("AppEui", "AT+ID=AppEui", attendu, ecriture, false);
    }
    if (App_Key[0] != '\0') {
        /* Illisible, donc écrite à chaque démarrage ; le module perd alors
           sa session et refait un join */
        snprintf(ecriture, sizeof(ecriture), "AT+KEY=APPKEY,\"%s\"", App_Key);
        ajouter_reglage("AppKey", "", "APPKEY", ecriture, true);
    }
    ajouter_reglage("ADR", "AT+ADR", "ON", "AT+ADR=ON", false);
    /* Le module revient en classe A après chacun de ses redémarrages */
    if (Classe == 'C') {
        ajouter_reglage("classe C", "AT+CLASS", "C", "AT+CLASS=C", false);
    } else {
        ajouter_reglage("classe A", "AT+CLASS", "A", "AT+CLASS=A", false);
    }
}

/* --- Ouverture et fermeture du port ------------------------------------ */

static void demarrer_reglage(uint64_t maintenant)
{
    Phase = REGLAGE;
    Etape = 0;
    Ecriture = false;
    Joined = false;
    envoyer_reglage(maintenant);
}

static void ouvrir(uint64_t maintenant)
{
    char erreur[ERREUR_MAX];

    if (maintenant < Prochaine_Ouverture_ms) {
        return;
    }
    if (!serial_open(Port_Serie, erreur, sizeof(erreur))) {
        fermer(maintenant, erreur);
        return;
    }
    debug_printf("acces-at: %s ouvert, vérification du module\n", Port_Serie);
    demarrer_reglage(maintenant);
}

/* Le port ou le module a lâché : on repart de l'ouverture du port */
static void fermer(uint64_t maintenant, const char *raison)
{
    if (Phase == ENVOI) {
        debug_printf("acces-at: trame %lu perdue\n", Trame_Numero);
    }
    serial_close();
    Phase = FERME;
    Joined = false;
    Fport_Module = -1;
    Prochaine_Ouverture_ms = maintenant + OUVERTURE_MS;
    noter_erreur(raison);
}

/* --- Vérification et réglage du module --------------------------------- */

static void commencer_join(void)
{
    /* Prochain_Join_ms garde le délai fixé par les échecs précédents */
    Phase = JOIN;
}

static void envoyer_reglage(uint64_t maintenant)
{
    const struct reglage *reglage;

    if (Etape < IDENTITE_NOMBRE) {
        commande(Identite[Etape], AT_SHORT, false, COURT_MS, maintenant);
        return;
    }
    if (Etape - IDENTITE_NOMBRE == Reglages_Nombre) {
        commencer_join();
        return;
    }
    reglage = &Reglages[Etape - IDENTITE_NOMBRE];
    if (reglage->lecture[0] == '\0') {
        Ecriture = true;
    }
    commande(Ecriture ? reglage->ecriture : reglage->lecture, AT_SHORT,
        Ecriture && reglage->secret, COURT_MS, maintenant);
}

/* « DevEui, FE:DC:BA:98:76:54:32:10 » donne les 8 octets du DevEUI ; tout
   autre texte le laisse inconnu */
static void lire_deveui(const char *ligne)
{
    const char *texte = ligne ? strchr(ligne, ',') : NULL;
    uint8_t octets[BLLL_DEVEUI_TAILLE];
    unsigned chiffres = 0;
    int valeur;

    Deveui_Connu = false;
    if (texte == NULL) {
        return;
    }
    for (texte++; *texte != '\0'; texte++) {
        valeur = valeur_hexa(*texte);
        if (valeur < 0) {
            continue;
        }
        if (chiffres == 2U * BLLL_DEVEUI_TAILLE) {
            return;
        }
        if (chiffres % 2U == 0) {
            octets[chiffres / 2U] = (uint8_t)(valeur << 4);
        } else {
            octets[chiffres / 2U] |= (uint8_t)valeur;
        }
        chiffres++;
    }
    if (chiffres == 2U * BLLL_DEVEUI_TAILLE) {
        memcpy(Deveui, octets, sizeof(Deveui));
        Deveui_Connu = true;
    }
}

static void reponse_reglage(uint64_t maintenant)
{
    const struct reglage *reglage;
    const char *ligne;
    char raison[ERREUR_MAX];
    unsigned renvois;

    if (Etape == 0) {
        if (!at_find("OK")) {
            fermer(maintenant, "le module ne répond pas à AT");
            return;
        }
    } else if (Etape == 1) {
        ligne = at_line(0);
        debug_printf("acces-at: LoRa-E5, firmware %s\n",
            ligne ? ligne : "inconnu");
    } else if (Etape == 2) {
        ligne = at_find("DevEui");
        debug_printf("acces-at: %s\n", ligne ? ligne : "DevEui inconnu");
        lire_deveui(ligne);
    } else if (Etape == 3) {
        /* « +RETRY: 3 » ; en dessous de 2, la trame part une seule fois
           (4.17) */
        ligne = at_line(0);
        if (ligne == NULL || sscanf(ligne, "%u", &renvois) != 1) {
            fermer(maintenant, "nombre de renvois illisible");
            return;
        }
        Emissions = (renvois < 2U) ? 1U : renvois;
    } else {
        reglage = &Reglages[Etape - IDENTITE_NOMBRE];
        ligne = at_refusal();
        if (ligne || (Ecriture && !at_find(reglage->attendu))) {
            snprintf(raison, sizeof(raison), "%s refusé par le module : %s",
                reglage->nom, ligne ? ligne : "réponse inattendue");
            fermer(maintenant, raison);
            return;
        }
        if (!Ecriture && !at_find(reglage->attendu)) {
            Ecriture = true;
            envoyer_reglage(maintenant);
            return;
        }
        if (Ecriture) {
            debug_printf("acces-at: %s écrit dans le module\n", reglage->nom);
        }
        Ecriture = false;
    }
    Etape++;
    envoyer_reglage(maintenant);
}

/* --- Join -------------------------------------------------------------- */

static void commencer_debit(uint64_t maintenant)
{
    Phase = DEBIT;
    Etape = 0;
    Prochain_Debit_ms = maintenant;
}

static void reponse_join(uint64_t maintenant, bool sans_reponse)
{
    const char *ligne = sans_reponse ? NULL : at_find("NetID");
    const char *refus;

    if (!sans_reponse && at_find("Joined already")) {
        debug_printf("acces-at: join déjà fait\n");
    } else if (!sans_reponse && at_find("Network joined")) {
        debug_printf("acces-at: join obtenu, %s\n",
            ligne ? ligne : "NetID inconnu");
    } else {
        refus = sans_reponse ? "pas de réponse" : at_refusal();
        debug_printf("acces-at: join refusé (%s), nouvel essai dans %u s\n",
            refus ? refus : "réponse inattendue", Join_Delai_s);
        Prochain_Join_ms = maintenant + ((uint64_t)Join_Delai_s * 1000U);
        Join_Delai_s *= 2U;
        if (Join_Delai_s > JOIN_DELAI_MAX_S) {
            Join_Delai_s = JOIN_DELAI_MAX_S;
        }
        return;
    }
    Join_Delai_s = JOIN_DELAI_MIN_S;
    Joined = true;
    Erreur[0] = '\0';
    commencer_debit(maintenant);
}

/* --- Débit et taille maximale ------------------------------------------ */

static void pret(void)
{
    Phase = PRET;
    Devenu_Pret = true;
    if (Dr != Dr_Logge || Max_Payload != Taille_Loggee) {
        debug_printf("acces-at: DR%u, %u octets par trame\n", Dr,
            (unsigned)Max_Payload);
        Dr_Logge = Dr;
        Taille_Loggee = Max_Payload;
    }
}

/* Délai donné par « No band in 4562 ms », ou un délai par défaut */
static uint64_t attente_rapport_cyclique(const char *refus)
{
    const char *texte = refus ? strstr(refus, "No band in") : NULL;
    unsigned long ms;

    if (texte && sscanf(texte, "No band in %lu", &ms) == 1) {
        return (uint64_t)ms + 1000U;
    }
    return RAPPORT_CYCLIQUE_MS;
}

static void reponse_debit(uint64_t maintenant)
{
    const char *refus;
    unsigned dr = 0;
    unsigned sf = 0;
    unsigned bw = 0;
    size_t longueur = 0;

    if (Etape == 0) {
        if (!at_parse_rate(&dr, &sf, &bw)) {
            fermer(maintenant, "débit illisible");
            return;
        }
        Dr = dr;
        Etape = 1;
        commande("AT+LW=LEN", AT_SHORT, false, COURT_MS, maintenant);
        return;
    }
    if (Etape == 1) {
        if (!at_parse_length(&longueur)) {
            fermer(maintenant, "taille maximale illisible");
            return;
        }
        if (longueur > 0) {
            Max_Payload = (uint16_t)((longueur > OCTETS_MAX) ? OCTETS_MAX
                                                             : longueur);
            pret();
            return;
        }
        /* Des réponses MAC remplissent toute la trame : une trame vide les
           emporte (lora-modem) */
        debug_printf("acces-at: réponses MAC en attente, trame vide\n");
        Etape = 2;
        commande("AT+MSG", AT_LONG, false, ENVOI_MS, maintenant);
        return;
    }
    /* La trame vide est partie, ou refusée : on relit la taille */
    refus = at_refusal();
    if (refus && strstr(refus, "join network first")) {
        /* Le module a redémarré : ses réglages sont perdus aussi */
        demarrer_reglage(maintenant);
        return;
    }
    Etape = 0;
    Prochain_Debit_ms =
        maintenant + (refus ? attente_rapport_cyclique(refus) : 0U);
}

/* --- Envoi d'une trame ------------------------------------------------- */

static void envoyer_trame(uint64_t maintenant)
{
    char texte[COMMANDE_MAX];

    if ((int)Trame_Fport != Fport_Module) {
        Etape = ETAPE_PORT;
        snprintf(texte, sizeof(texte), "AT+PORT=%u", Trame_Fport);
        commande(texte, AT_SHORT, false, COURT_MS, maintenant);
        return;
    }
    if (Trame_Heure && !Heure_Demandee) {
        /* La DeviceTimeReq part avec la prochaine trame (4.28.14) */
        Etape = ETAPE_HEURE;
        Heure_Demandee = true;
        commande("AT+LW=DTR", AT_SHORT, false, COURT_MS, maintenant);
        return;
    }
    Etape = ETAPE_TRAME;
    if (Trame_Confirmee) {
        snprintf(texte, sizeof(texte), "AT+CMSGHEX=\"%s\"", Trame_Hexa);
        commande(texte, AT_LONG, false,
            ENVOI_MS + (RENVOI_CONFIRME_MS * (Emissions - 1U)), maintenant);
        return;
    }
    snprintf(texte, sizeof(texte), "AT+MSGHEX=\"%s\"", Trame_Hexa);
    commande(texte, AT_LONG, false, ENVOI_MS, maintenant);
}

/* Fin de la trame en cours ; le débit est relu avant la suivante */
static void finir_trame(uint64_t maintenant, const char *refus)
{
    if (refus) {
        debug_printf("acces-at: trame %lu refusée : %s\n", Trame_Numero,
            refus);
        if (strstr(refus, "join network first")) {
            /* Le module a redémarré : ses réglages sont perdus aussi */
            demarrer_reglage(maintenant);
            return;
        }
    }
    commencer_debit(maintenant);
}

/**
 * @brief « +RTC: 2026-12-22 11:23:00.793 » (AT+RTC=UTCMS, 4.33) : l'horloge
 * du module, que la DeviceTimeAns du réseau règle, en UTC. Remise à la
 * bibliothèque telle qu'elle est maintenant : une réponse courte n'est
 * rendue que QUIET_MS après sa ligne (at.c).
 */
static void lire_horloge(uint64_t maintenant)
{
    const char *ligne = at_line(0);
    unsigned annee = 0;
    unsigned mois = 0;
    unsigned jour = 0;
    unsigned heures = 0;
    unsigned minutes = 0;
    unsigned secondes = 0;
    char fraction[4] = "";
    unsigned long millisecondes;
    size_t chiffres;
    BACNET_DATE_TIME temps;

    if (ligne == NULL ||
        sscanf(ligne, "%u-%u-%u %u:%u:%u.%3[0-9]", &annee, &mois, &jour,
            &heures, &minutes, &secondes, fraction) < 6) {
        debug_printf("acces-at: horloge du module illisible\n");
        return;
    }
    if (annee < HORLOGE_ANNEE_MIN) {
        debug_printf("acces-at: pas encore d'heure du réseau, horloge du "
                     "module à %s\n",
            ligne);
        return;
    }
    millisecondes = strtoul(fraction, NULL, 10);
    for (chiffres = strlen(fraction); chiffres < 3U; chiffres++) {
        millisecondes *= 10U;
    }
    datetime_set_date(&temps.date, (uint16_t)annee, (uint8_t)mois,
        (uint8_t)jour);
    datetime_set_time(&temps.time, (uint8_t)heures, (uint8_t)minutes,
        (uint8_t)secondes, (uint8_t)(millisecondes / 10U));
    if (!datetime_is_valid(&temps.date, &temps.time)) {
        debug_printf("acces-at: horloge du module invalide : %s\n", ligne);
        return;
    }
    datetime_add_milliseconds(&temps,
        (int32_t)((millisecondes % 10U) + (maintenant - at_answer_ms())));
    debug_printf("acces-at: heure du réseau %04u-%02u-%02u "
                 "%02u:%02u:%02u.%02u UTC\n",
        (unsigned)temps.date.year, (unsigned)temps.date.month,
        (unsigned)temps.date.day, (unsigned)temps.time.hour,
        (unsigned)temps.time.min, (unsigned)temps.time.sec,
        (unsigned)temps.time.hundredths);
    blll_receive_heure(&temps.date, &temps.time);
}

static void reponse_envoi(uint64_t maintenant)
{
    const char *refus = at_refusal();
    const char *ligne;
    int rssi;
    double snr;

    if (Etape == ETAPE_PORT) {
        ligne = at_line(0);
        if (refus || ligne == NULL ||
            (unsigned)atoi(ligne) != Trame_Fport) {
            finir_trame(maintenant, refus ? refus : "FPort refusé");
            return;
        }
        Fport_Module = (int)Trame_Fport;
        envoyer_trame(maintenant);
        return;
    }
    if (Etape == ETAPE_HEURE) {
        /* « +LW: DTR » ; refusée, la trame part sans elle */
        if (refus || !at_find("DTR")) {
            debug_printf("acces-at: demande d'heure refusée : %s\n",
                refus ? refus : "réponse inattendue");
            Trame_Heure = false;
        }
        envoyer_trame(maintenant);
        return;
    }
    if (Etape == ETAPE_HORLOGE) {
        lire_horloge(maintenant);
        finir_trame(maintenant, NULL);
        return;
    }
    if (at_find("FPENDING")) {
        debug_printf("acces-at: le réseau a encore à envoyer, après la "
                     "prochaine trame\n");
    }
    if (refus || !at_find("Done")) {
        finir_trame(maintenant, refus ? refus : "pas de fin d'envoi");
        return;
    }
    if (at_parse_link(&rssi, &snr)) {
        debug_printf("acces-at: trame %lu envoyée en DR%u%s, downlink à "
                     "%d dBm\n",
            Trame_Numero, Dr,
            !Trame_Confirmee                ? ""
                : at_find("ACK Received") ? ", ACK reçu"
                                          : ", sans ACK",
            rssi);
    } else {
        debug_printf("acces-at: trame %lu envoyée en DR%u%s\n", Trame_Numero,
            Dr,
            !Trame_Confirmee                ? ""
                : at_find("ACK Received") ? ", ACK reçu"
                                          : ", sans ACK");
    }
    if (Trame_Heure) {
        /* La DeviceTimeAns est venue avec le downlink de la trame, s'il y
           en a eu un */
        Etape = ETAPE_HORLOGE;
        commande("AT+RTC=UTCMS", AT_SHORT, false, COURT_MS, maintenant);
        return;
    }
    finir_trame(maintenant, NULL);
}

/* --- Réception --------------------------------------------------------- */

/**
 * @brief Un downlink, après une trame ou à tout moment en classe C : gardé
 * pour la fin de blll_acces_task.
 */
static void sur_downlink(
    unsigned fport, const char *hexa, bool lien_connu, int rssi, double snr)
{
    size_t longueur = strlen(hexa) / 2U;
    size_t i;
    int fort;
    int faible;

    (void)lien_connu;
    (void)rssi;
    (void)snr;
    if (fport == 0) {
        /* Commandes MAC du réseau seulement : le module s'en charge */
        return;
    }
    if (fport > 255U || longueur == 0 || longueur > sizeof(Attente_Octets) ||
        strlen(hexa) % 2U != 0) {
        debug_printf("acces-at: downlink invalide, ignoré\n");
        return;
    }
    if (Attente_Pleine) {
        debug_printf("acces-at: downlink de %u octets jeté, le précédent "
                     "attend encore\n",
            (unsigned)longueur);
        return;
    }
    for (i = 0; i < longueur; i++) {
        fort = valeur_hexa(hexa[2U * i]);
        faible = valeur_hexa(hexa[(2U * i) + 1U]);
        if (fort < 0 || faible < 0) {
            debug_printf("acces-at: downlink invalide, ignoré\n");
            return;
        }
        Attente_Octets[i] = (uint8_t)((fort << 4) | faible);
    }
    Attente_Fport = (uint8_t)fport;
    Attente_Longueur = (uint16_t)longueur;
    Attente_Pleine = true;
    debug_printf("acces-at: downlink, FPort %u, %u octets\n", fport,
        (unsigned)longueur);
}

/* --- Boucle ------------------------------------------------------------ */

static void sur_reponse(uint64_t maintenant)
{
    switch (Phase) {
        case REGLAGE:
            reponse_reglage(maintenant);
            break;
        case JOIN:
            reponse_join(maintenant, false);
            break;
        case DEBIT:
            reponse_debit(maintenant);
            break;
        case ENVOI:
            reponse_envoi(maintenant);
            break;
        default:
            break;
    }
}

static void tache_modem(uint64_t maintenant)
{
    if (Phase == FERME) {
        ouvrir(maintenant);
        return;
    }
    switch (at_task(maintenant)) {
        case AT_ANSWERED:
            sur_reponse(maintenant);
            break;
        case AT_TIMEOUT:
            if (Phase == JOIN) {
                reponse_join(maintenant, true);
            } else {
                fermer(maintenant, "le module ne répond pas");
            }
            break;
        case AT_PORT_LOST:
            fermer(maintenant, "port série perdu");
            break;
        case AT_NONE:
        default:
            break;
    }
    if (Phase == FERME || at_waiting()) {
        return;
    }
    if (Phase == JOIN && maintenant >= Prochain_Join_ms) {
        debug_printf("acces-at: join\n");
        commande("AT+JOIN", AT_LONG, false, JOIN_MS, maintenant);
    } else if (Phase == DEBIT && maintenant >= Prochain_Debit_ms) {
        Etape = 0;
        commande("AT+DR", AT_SHORT, false, COURT_MS, maintenant);
    }
}

/* --- Interface B ------------------------------------------------------- */

bool blll_acces_init(void)
{
    const char *port = getenv("SERIAL_PORT");
    const char *classe = getenv("LORAWAN_CLASS");

    snprintf(Port_Serie, sizeof(Port_Serie), "%s",
        (port && port[0]) ? port : ACCES_AT_PORT);
    lire_cle("APPEUI", EUI_CHIFFRES, App_Eui);
    lire_cle("APPKEY", CLE_CHIFFRES, App_Key);
    Classe = 'C';
    if (classe && classe[0] == 'A' && classe[1] == '\0') {
        Classe = 'A';
    } else if (classe && classe[0] != '\0' &&
        !(classe[0] == 'C' && classe[1] == '\0')) {
        debug_printf("acces-at: LORAWAN_CLASS vaut A ou C, classe C "
                     "gardée\n");
    }
    construire_reglages();
    at_set_downlink_handler(sur_downlink);
    Phase = FERME;
    Joined = false;
    Max_Payload = TAILLE_INCONNUE;
    Prochaine_Ouverture_ms = 0;
    Prochain_Join_ms = 0;
    Join_Delai_s = JOIN_DELAI_MIN_S;
    Erreur[0] = '\0';
    Attente_Pleine = false;
    debug_printf("acces-at: port %s, classe %c, AppEui %s, AppKey %s\n",
        Port_Serie, Classe, App_Eui[0] ? App_Eui : "du module",
        App_Key[0] ? "d'APPKEY" : "du module");
    tache_modem(maintenant_ms());
    return true;
}

void blll_acces_task(unsigned timeout)
{
    uint64_t fin = maintenant_ms() + timeout;

    Devenu_Pret = false;
    for (;;) {
        tache_modem(maintenant_ms());
        if (Attente_Pleine || Devenu_Pret || maintenant_ms() >= fin) {
            break;
        }
        acces_at_pause(PAUSE_MS);
    }
    if (Attente_Pleine) {
        Attente_Pleine = false;
        blll_receive_frame(Attente_Fport, Attente_Octets, Attente_Longueur);
    }
}

bool blll_acces_send(uint8_t fport, const uint8_t *octets, uint16_t longueur,
    bool confirme)
{
    static const char Hexa[] = "0123456789ABCDEF";
    uint16_t i;

    if (Phase != PRET) {
        debug_printf("acces-at: trame refusée, module %s\n",
            Joined ? "occupé" : "sans join");
        return false;
    }
    if (longueur == 0 || longueur > Max_Payload || fport < FPORT_MIN ||
        fport > FPORT_MAX) {
        debug_printf("acces-at: trame refusée, FPort %u, %u octets (%u au "
                     "plus)\n",
            (unsigned)fport, (unsigned)longueur, (unsigned)Max_Payload);
        return false;
    }
    for (i = 0; i < longueur; i++) {
        Trame_Hexa[2U * i] = Hexa[octets[i] >> 4];
        Trame_Hexa[(2U * i) + 1U] = Hexa[octets[i] & 0x0FU];
    }
    Trame_Hexa[2U * longueur] = '\0';
    Trame_Numero++;
    Trame_Confirmee = confirme;
    Trame_Fport = fport;
    Trame_Longueur = longueur;
    /* La DeviceTimeReq prend un octet de FOpts (TS001-1.0.4 §5.9 et
       4.3.1.6) ; la taille maximale, lue avant elle, ne le compte pas
       (RP002-1.0.4 2.4.6) : une trame de cette taille laisse la demande à
       la suivante, au lieu d'être refusée par le module */
    Trame_Heure = blll_heure_voulue() && (longueur < Max_Payload);
    Heure_Demandee = false;
    Phase = ENVOI;
    debug_printf("acces-at: trame %lu, FPort %u, %u octets, %s%s\n",
        Trame_Numero, (unsigned)fport, (unsigned)Trame_Longueur,
        confirme ? "confirmée" : "non confirmée",
        Trame_Heure ? ", heure demandée" : "");
    envoyer_trame(maintenant_ms());
    return Phase == ENVOI;
}

bool blll_acces_joined(void)
{
    return Joined;
}

bool blll_acces_pret(void)
{
    return Phase == PRET;
}

uint16_t blll_acces_max_payload(void)
{
    return Max_Payload;
}

bool blll_acces_deveui(uint8_t deveui[BLLL_DEVEUI_TAILLE])
{
    if (!Deveui_Connu) {
        return false;
    }
    memcpy(deveui, Deveui, BLLL_DEVEUI_TAILLE);
    return true;
}
