/**
 * @file
 * @brief L'heure donnée par le routeur aux nœuds du réseau BLLL
 * (TimeSynchronization, 16.7) et les propriétés de temps de son Device
 * (12.11).
 *
 * Choix validés le 2026-12-22 :
 * - TimeSynchronization en heure locale (16.7, p. 769) : celle du routeur,
 *   dont le fuseau vient de TZ (compose.yaml). L'UTC viendra avec la voie
 *   LoRaWAN (DeviceTimeReq).
 * - Seulement vers les nœuds du réseau BLLL, jamais côté BACnet/IP : la
 *   requête part par la fonction de hub, sans DNET ni SNET (2 octets de
 *   NPDU, 12 d'APDU, 4 d'en-tête BLLL : un downlink de 18 octets).
 * - À l'arrivée d'un nœud (le hub l'apprend), pour ce seul nœud ; puis
 *   périodiquement, d'après les propriétés standard du Device :
 *   Time_Synchronization_Recipients (12.11, p. 226) ;
 *   Time_Synchronization_Interval, Align_Intervals et Interval_Offset
 *   (p. 228), par défaut 1440, vrai et 210 : chaque jour à 03:30, après le
 *   changement d'heure de Paris (de 02:00 à 03:00, ou de 03:00 à 02:00 :
 *   zdump, tzdata de l'image). Les deux envois sont automatiques : ils ne
 *   vont qu'aux destinataires de la liste, et une liste vide les interdit
 *   (16.7.2 ; 12.11, p. 226).
 *
 * Décidé le 2026-12-25 : donner l'heure aux nœuds n'est pas le travail du
 * routeur, mais celui d'un client ou d'un hyperviseur ; les nœuds la
 * demandent aussi au réseau LoRaWAN. Par défaut, la liste est donc vide :
 * le routeur n'envoie rien. Construit avec ROUTEUR_HEURE (option CMake),
 * il part d'une diffusion sur le réseau BLLL, et envoie de lui-même. Dans
 * les deux cas la liste reste modifiable (12.11) : un client peut la
 * remplir sans recompiler.
 *
 * UTC_Time_Synchronization_Recipients (p. 227) est présente parce que les
 * cinq propriétés de la synchronisation vont ensemble (tableau 12-13,
 * note 5, p. 222), et toujours vide : le routeur n'envoie pas
 * UTCTimeSynchronization, les nœuds reçoivent l'heure locale. La liste
 * vide s'y écrit ; un destinataire rend VALUE_OUT_OF_RANGE.
 *
 * La liste n'accepte que des Device (la VMAC d'un nœud est son instance)
 * et des adresses du réseau BLLL : diffusion (adresse MAC vide, 21,
 * BACnetAddress, p. 885) ou VMAC de 3 octets ; le reste rend
 * VALUE_OUT_OF_RANGE. Le routeur ne revendique donc pas DM-ATS-A, qui
 * exige toutes les formes de BACnetRecipient (K.5.29, p. 1110). Les
 * propriétés reviennent aux valeurs par défaut à chaque démarrage.
 *
 * Le h_ts.c de bacnet-stack (BACNET_TIME_MASTER) n'est pas repris : il
 * refuse l'écriture de la liste (« fixme », h_ts.c:132), alors que 12.11
 * l'exige modifiable (p. 226), et son envoi passe par datalink_send_pdu,
 * qui diffuse sur les deux ports du routeur.
 *
 * L'heure n'est pas corrigée du retard du downlink. Mesuré sur TTN
 * (essai H du 2026-12-22) : -6,45 s à l'arrivée d'un nœud, quand l'heure
 * manque la RX1 de l'I-Am et part en classe C après la RX2 ; -1,1 s en
 * diffusion.
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "bacnet/bacaddr.h"
#include "bacnet/bacdcode.h"
#include "bacnet/bacdef.h"
#include "bacnet/bacdest.h"
#include "bacnet/datetime.h"
#include "bacnet/npdu.h"
#include "bacnet/timesync.h"
#include "bacnet/basic/sys/debug.h"
#include "blll.h"
#include "hub.h"
#include "temps.h"

/* Places dans la liste ; au-delà, l'écriture rend
   NO_SPACE_TO_WRITE_PROPERTY */
#define TEMPS_DESTINATAIRES 8U
#define MINUTES_PAR_JOUR 1440U

/* 1 : la liste part d'une diffusion sur le réseau BLLL ; 0 (par défaut) :
   vide, le routeur ne donne pas l'heure de lui-même */
#ifndef ROUTEUR_HEURE
#define ROUTEUR_HEURE 0
#endif

const int32_t Temps_Proprietes[] = { PROP_LOCAL_TIME, PROP_LOCAL_DATE,
    PROP_TIME_SYNCHRONIZATION_RECIPIENTS, PROP_TIME_SYNCHRONIZATION_INTERVAL,
    PROP_ALIGN_INTERVALS, PROP_INTERVAL_OFFSET,
    PROP_UTC_TIME_SYNCHRONIZATION_RECIPIENTS, -1 };

/* Time_Synchronization_Recipients : les Destinataires_Nombre premières
   entrées */
static BACNET_RECIPIENT_LIST Destinataires[TEMPS_DESTINATAIRES];
static unsigned Destinataires_Nombre;
/* Les trois autres propriétés, en minutes */
static uint32_t Intervalle;
static bool Aligne;
static uint32_t Decalage;
/* Prochain envoi périodique ; 0 : aucun (intervalle nul) */
static time_t Prochaine;
static uint16_t Reseau_Blll;
/* Les nœuds appris pendant la réception, servis par temps_tache */
static uint32_t Appris[BLLL_HUB_NOEUDS];
static unsigned Appris_Nombre;

/* Chaîne les seules entrées valides : bacnet_recipient_list_encode encode
   tout ce qui est chaîné (bacdest.c:571) */
static BACNET_RECIPIENT_LIST *tete(void)
{
    unsigned i;

    if (Destinataires_Nombre == 0) {
        return NULL;
    }
    for (i = 0; i < Destinataires_Nombre; i++) {
        Destinataires[i].next =
            (i + 1U < Destinataires_Nombre) ? &Destinataires[i + 1U] : NULL;
    }
    return &Destinataires[0];
}

static uint32_t vmac_depuis(const uint8_t *octets)
{
    return ((uint32_t)octets[0] << 16) | ((uint32_t)octets[1] << 8) |
        (uint32_t)octets[2];
}

static bool est_diffusion(const BACNET_RECIPIENT *r)
{
    return r->tag == BACNET_RECIPIENT_TAG_ADDRESS && r->type.address.len == 0;
}

/* La VMAC visée par un destinataire qui n'est pas une diffusion */
static uint32_t vmac_visee(const BACNET_RECIPIENT *r)
{
    if (r->tag == BACNET_RECIPIENT_TAG_DEVICE) {
        return r->type.device.instance;
    }
    return vmac_depuis(r->type.address.adr);
}

/* Les destinataires acceptés (voir l'en-tête). Une adresse sur un réseau
   autre que 0 a sa MAC dans adr et len (bacaddr.c:452) */
static bool destinataire_valide(const BACNET_RECIPIENT *r)
{
    if (r->tag == BACNET_RECIPIENT_TAG_DEVICE) {
        return true;
    }
    return r->tag == BACNET_RECIPIENT_TAG_ADDRESS &&
        r->type.address.net == Reseau_Blll &&
        (r->type.address.len == 0 ||
            r->type.address.len == BLLL_VMAC_TAILLE);
}

/* Le nœud est-il dans la liste : par la diffusion, son adresse ou son
   Device */
static bool couvert(uint32_t vmac)
{
    unsigned i;

    for (i = 0; i < Destinataires_Nombre; i++) {
        if (est_diffusion(&Destinataires[i].recipient) ||
            vmac_visee(&Destinataires[i].recipient) == vmac) {
            return true;
        }
    }
    return false;
}

static bool vmac_connue(uint32_t vmac)
{
    BACNET_VMAC_ENTRY entree;
    unsigned i;

    for (i = 0; blll_hub_vmac_entry_by_index(i, &entree); i++) {
        if (vmac_depuis(entree.virtual_mac_address.adr) == vmac) {
            return true;
        }
    }
    return false;
}

/**
 * TimeSynchronization (16.7) vers un nœud, ou en diffusion locale sur le
 * port BLLL : NPDU sans DNET ni SNET, remis à la fonction de hub.
 */
static void envoyer(bool diffusion, uint32_t vmac)
{
    uint8_t pdu[32];
    BACNET_ADDRESS dest;
    BACNET_NPDU_DATA npdu_data;
    BACNET_DATE date;
    BACNET_TIME heure;
    int len;

    if (!datetime_local(&date, &heure, NULL, NULL)) {
        debug_printf("temps: heure du routeur illisible, rien envoyé\n");
        return;
    }
    memset(&dest, 0, sizeof(dest));
    if (!diffusion) {
        dest.mac_len = BLLL_VMAC_TAILLE;
        dest.mac[0] = (uint8_t)(vmac >> 16);
        dest.mac[1] = (uint8_t)(vmac >> 8);
        dest.mac[2] = (uint8_t)vmac;
    }
    npdu_encode_npdu_data(&npdu_data, false, MESSAGE_PRIORITY_NORMAL);
    len = npdu_encode_pdu(pdu, &dest, NULL, &npdu_data);
    len += timesync_encode_apdu(&pdu[len], &date, &heure);
    /* le hub consigne lui-même un refus */
    if (blll_hub_send_pdu(&dest, &npdu_data, pdu, (unsigned)len) < 0) {
        return;
    }
    if (diffusion) {
        debug_printf("temps: heure diffusée sur le réseau %u : "
                     "%04u-%02u-%02u %02u:%02u:%02u.%02u (%d octets)\n",
            (unsigned)Reseau_Blll, (unsigned)date.year, (unsigned)date.month,
            (unsigned)date.day, (unsigned)heure.hour, (unsigned)heure.min,
            (unsigned)heure.sec, (unsigned)heure.hundredths, len);
    } else {
        debug_printf("temps: heure envoyée à %06lX : "
                     "%04u-%02u-%02u %02u:%02u:%02u.%02u (%d octets)\n",
            (unsigned long)vmac, (unsigned)date.year, (unsigned)date.month,
            (unsigned)date.day, (unsigned)heure.hour, (unsigned)heure.min,
            (unsigned)heure.sec, (unsigned)heure.hundredths, len);
    }
}

/* L'envoi périodique : une seule diffusion si la liste en contient une,
   sinon une requête par nœud connu du hub, sans doublon */
static void envoi_periodique(void)
{
    const BACNET_RECIPIENT *r;
    uint32_t vmac;
    unsigned i;
    unsigned j;

    for (i = 0; i < Destinataires_Nombre; i++) {
        if (est_diffusion(&Destinataires[i].recipient)) {
            envoyer(true, 0);
            return;
        }
    }
    for (i = 0; i < Destinataires_Nombre; i++) {
        r = &Destinataires[i].recipient;
        vmac = vmac_visee(r);
        for (j = 0; j < i; j++) {
            if (vmac_visee(&Destinataires[j].recipient) == vmac) {
                break;
            }
        }
        if (j < i) {
            continue;
        }
        if (vmac_connue(vmac)) {
            envoyer(false, vmac);
        } else {
            debug_printf("temps: %06lX inconnu du hub, rien envoyé\n",
                (unsigned long)vmac);
        }
    }
}

/**
 * Prochain envoi périodique (12.11, p. 228). Aligné si Align_Intervals est
 * vrai et que l'intervalle divise un jour (s'il divise une heure, il divise
 * aussi le jour et les créneaux sont les mêmes) : créneaux à
 * Interval_Offset modulo l'intervalle, puis de l'intervalle en
 * intervalle, en heure locale ; le premier strictement après maintenant.
 * Sinon : maintenant plus l'intervalle. Les jours de changement d'heure,
 * mktime décale d'une heure un créneau absent et ne sert qu'une fois un
 * créneau doublé : un envoi peut alors partir en retard, d'au plus une
 * heure ou un intervalle ; jamais avec le défaut, 03:30 (t-planif,
 * relecture du 2026-12-24).
 */
static void planifier(time_t maintenant)
{
    struct tm t;
    char texte[48];
    time_t candidat;
    uint32_t premiere;
    uint32_t courante;
    uint32_t minute;
    int jour;

    Prochaine = 0;
    if (Intervalle == 0U) {
        debug_printf("temps: synchronisation périodique arrêtée "
                     "(intervalle 0)\n");
        return;
    }
    if (Aligne && (MINUTES_PAR_JOUR % Intervalle) == 0U) {
        premiere = Decalage % Intervalle;
        localtime_r(&maintenant, &t);
        courante = (uint32_t)(t.tm_hour * 60 + t.tm_min);
        /* le dernier créneau passé du jour, pour ne pas tout parcourir */
        minute = premiere;
        if (courante > premiere) {
            minute += ((courante - premiere) / Intervalle) * Intervalle;
        }
        for (jour = 0; jour < 3 && Prochaine == 0; jour++) {
            for (; minute < MINUTES_PAR_JOUR; minute += Intervalle) {
                localtime_r(&maintenant, &t);
                t.tm_mday += jour;
                t.tm_hour = (int)(minute / 60U);
                t.tm_min = (int)(minute % 60U);
                t.tm_sec = 0;
                t.tm_isdst = -1;
                candidat = mktime(&t);
                if (candidat != (time_t)-1 && candidat > maintenant) {
                    Prochaine = candidat;
                    break;
                }
            }
            minute = premiere;
        }
    }
    if (Prochaine == 0) {
        Prochaine = maintenant + (time_t)Intervalle * 60;
    }
    localtime_r(&Prochaine, &t);
    strftime(texte, sizeof(texte), "%Y-%m-%d %H:%M:%S %Z", &t);
    debug_printf("temps: prochaine synchronisation %s\n", texte);
}

/* La configuration, après le démarrage et chaque écriture */
static void journaliser(void)
{
    const BACNET_RECIPIENT *r;
    unsigned i;

    debug_printf("temps: intervalle %lu min, %s, décalage %lu min, "
                 "%u destinataire(s)\n",
        (unsigned long)Intervalle, Aligne ? "aligné" : "non aligné",
        (unsigned long)Decalage, Destinataires_Nombre);
    for (i = 0; i < Destinataires_Nombre; i++) {
        r = &Destinataires[i].recipient;
        if (est_diffusion(r)) {
            debug_printf("temps:   diffusion sur le réseau %u\n",
                (unsigned)r->type.address.net);
        } else if (r->tag == BACNET_RECIPIENT_TAG_DEVICE) {
            debug_printf("temps:   Device %lu\n",
                (unsigned long)r->type.device.instance);
        } else {
            debug_printf("temps:   VMAC %06lX sur le réseau %u\n",
                (unsigned long)vmac_visee(r), (unsigned)r->type.address.net);
        }
    }
}

void temps_init(uint16_t reseau_blll)
{
    BACNET_ADDRESS diffusion;

    Reseau_Blll = reseau_blll;
    memset(Destinataires, 0, sizeof(Destinataires));
    Destinataires_Nombre = 0;
    if (ROUTEUR_HEURE) {
        memset(&diffusion, 0, sizeof(diffusion));
        /* adresse MAC vide : diffusion sur ce réseau (21, BACnetAddress) */
        diffusion.net = reseau_blll;
        bacnet_recipient_address_set(&Destinataires[0].recipient, &diffusion);
        Destinataires_Nombre = 1;
    }
    Intervalle = MINUTES_PAR_JOUR;
    Aligne = true;
    Decalage = 210U;
    Appris_Nombre = 0;
    journaliser();
    planifier(time(NULL));
}

void temps_reseau_blll_set(uint16_t reseau_blll)
{
    BACNET_RECIPIENT *r;
    unsigned i;

    if (reseau_blll == Reseau_Blll) {
        return;
    }
    for (i = 0; i < Destinataires_Nombre; i++) {
        r = &Destinataires[i].recipient;
        if (r->tag == BACNET_RECIPIENT_TAG_ADDRESS &&
            r->type.address.net == Reseau_Blll) {
            r->type.address.net = reseau_blll;
        }
    }
    debug_printf("temps: destinataires du réseau %u passés au réseau %u\n",
        (unsigned)Reseau_Blll, (unsigned)reseau_blll);
    Reseau_Blll = reseau_blll;
}

void temps_noeud_appris(uint32_t vmac)
{
    unsigned i;

    for (i = 0; i < Appris_Nombre; i++) {
        if (Appris[i] == vmac) {
            return;
        }
    }
    /* au plus BLLL_HUB_NOEUDS VMAC différentes : la table du hub */
    if (Appris_Nombre < BLLL_HUB_NOEUDS) {
        Appris[Appris_Nombre++] = vmac;
    }
}

void temps_tache(void)
{
    time_t maintenant;
    unsigned i;

    for (i = 0; i < Appris_Nombre; i++) {
        if (couvert(Appris[i])) {
            envoyer(false, Appris[i]);
        } else {
            debug_printf("temps: %06lX hors de la liste des destinataires, "
                         "rien envoyé\n",
                (unsigned long)Appris[i]);
        }
    }
    Appris_Nombre = 0;
    if (Prochaine != 0) {
        maintenant = time(NULL);
        if (maintenant >= Prochaine) {
            envoi_periodique();
            planifier(maintenant);
        }
    }
}

int temps_read_property(BACNET_READ_PROPERTY_DATA *rpdata)
{
    BACNET_DATE date;
    BACNET_TIME heure;
    uint8_t *apdu = rpdata->application_data;
    int len;

    switch (rpdata->object_property) {
        case PROP_LOCAL_DATE:
        case PROP_LOCAL_TIME:
            if (!datetime_local(&date, &heure, NULL, NULL)) {
                rpdata->error_class = ERROR_CLASS_DEVICE;
                rpdata->error_code = ERROR_CODE_OPERATIONAL_PROBLEM;
                return BACNET_STATUS_ERROR;
            }
            if (rpdata->object_property == PROP_LOCAL_DATE) {
                return encode_application_date(apdu, &date);
            }
            return encode_application_time(apdu, &heure);
        case PROP_TIME_SYNCHRONIZATION_RECIPIENTS:
            /* une liste vide s'encode en 0 octet */
            len = bacnet_recipient_list_encode(NULL, tete());
            if (len > rpdata->application_data_len) {
                rpdata->error_code =
                    ERROR_CODE_ABORT_SEGMENTATION_NOT_SUPPORTED;
                return BACNET_STATUS_ABORT;
            }
            return bacnet_recipient_list_encode(apdu, tete());
        case PROP_TIME_SYNCHRONIZATION_INTERVAL:
            return encode_application_unsigned(apdu, Intervalle);
        case PROP_ALIGN_INTERVALS:
            return encode_application_boolean(apdu, Aligne);
        case PROP_INTERVAL_OFFSET:
            return encode_application_unsigned(apdu, Decalage);
        case PROP_UTC_TIME_SYNCHRONIZATION_RECIPIENTS:
            /* toujours vide : 0 octet */
            return 0;
        default:
            rpdata->error_class = ERROR_CLASS_PROPERTY;
            rpdata->error_code = ERROR_CODE_UNKNOWN_PROPERTY;
            return BACNET_STATUS_ERROR;
    }
}

/* Pour bacnet_list_write (bacdcode.c:6348) : longueur d'un élément ; 0 si
   ce n'est pas un BACnetRecipient (INVALID_DATA_TYPE), BACNET_STATUS_ERANGE
   s'il n'est pas accepté (VALUE_OUT_OF_RANGE), négatif s'il est mal encodé
   (INVALID_DATA_ENCODING) */
static int destinataire_decode(uint32_t instance, uint8_t *apdu, size_t taille)
{
    BACNET_RECIPIENT r;
    uint32_t valeur;
    int tag_len;
    int len;

    (void)instance;
    if (!bacnet_is_context_tag_number(apdu, (uint32_t)taille,
            BACNET_RECIPIENT_TAG_DEVICE, &tag_len, &valeur) &&
        !bacnet_is_opening_tag_number(apdu, (uint32_t)taille,
            BACNET_RECIPIENT_TAG_ADDRESS, &tag_len)) {
        return 0;
    }
    len = bacnet_recipient_decode(apdu, (int)taille, &r);
    if (len <= 0) {
        return BACNET_STATUS_ERROR;
    }
    if (!destinataire_valide(&r)) {
        return BACNET_STATUS_ERANGE;
    }
    return len;
}

/* Même destinataire : même Device, ou même adresse (réseau et MAC). Pas
   bacnet_recipient_same, qui rend vrai pour deux Device d'instances
   différentes (bacdest.c:77-85) */
static bool destinataire_meme(
    const BACNET_RECIPIENT *a, const BACNET_RECIPIENT *b)
{
    if (a->tag != b->tag) {
        return false;
    }
    if (a->tag == BACNET_RECIPIENT_TAG_DEVICE) {
        return a->type.device.instance == b->type.device.instance;
    }
    return bacnet_address_net_same(&a->type.address, &b->type.address);
}

/* Pour bacnet_list_write : vide la liste (apdu NULL) ou ajoute un élément
   déjà vérifié par destinataire_decode ; un doublon n'est pas ajouté,
   comme dans bacnet_list_write (« add each unique element ») */
static BACNET_ERROR_CODE destinataire_ajoute(
    uint32_t instance, uint8_t *apdu, size_t taille)
{
    BACNET_RECIPIENT r;
    unsigned i;

    (void)instance;
    if (apdu == NULL) {
        Destinataires_Nombre = 0;
        return ERROR_CODE_SUCCESS;
    }
    if (bacnet_recipient_decode(apdu, (int)taille, &r) <= 0) {
        return ERROR_CODE_INVALID_DATA_ENCODING;
    }
    for (i = 0; i < Destinataires_Nombre; i++) {
        if (destinataire_meme(&Destinataires[i].recipient, &r)) {
            return ERROR_CODE_SUCCESS;
        }
    }
    if (Destinataires_Nombre >= TEMPS_DESTINATAIRES) {
        return ERROR_CODE_NO_SPACE_TO_WRITE_PROPERTY;
    }
    bacnet_recipient_copy(&Destinataires[Destinataires_Nombre].recipient, &r);
    Destinataires_Nombre++;
    return ERROR_CODE_SUCCESS;
}

/* UTC_Time_Synchronization_Recipients, toujours vide : un destinataire
   bien formé ou non accepté rend VALUE_OUT_OF_RANGE, le reste comme
   destinataire_decode */
static int destinataire_utc_decode(
    uint32_t instance, uint8_t *apdu, size_t taille)
{
    int len = destinataire_decode(instance, apdu, taille);

    return (len > 0) ? BACNET_STATUS_ERANGE : len;
}

/* Rien à vider ni à ajouter : la liste reste vide */
static BACNET_ERROR_CODE destinataire_utc_ajoute(
    uint32_t instance, uint8_t *apdu, size_t taille)
{
    (void)instance;
    (void)apdu;
    (void)taille;
    return ERROR_CODE_SUCCESS;
}

bool temps_write_property(BACNET_WRITE_PROPERTY_DATA *wp_data)
{
    BACNET_RECIPIENT_LIST copie[TEMPS_DESTINATAIRES];
    BACNET_UNSIGNED_INTEGER valeur = 0;
    unsigned copie_nombre;
    bool booleen = false;
    int len;

    if (wp_data->object_property == PROP_LOCAL_TIME ||
        wp_data->object_property == PROP_LOCAL_DATE) {
        /* l'heure se règle par TimeSynchronization (16.7), pas par
           WriteProperty */
        wp_data->error_class = ERROR_CLASS_PROPERTY;
        wp_data->error_code = ERROR_CODE_WRITE_ACCESS_DENIED;
        return false;
    }
    /* NULL dans une propriété non commandable : l'écriture réussit sans
       rien changer (15.9.2, p. 753 ; 19.2, p. 807), comme netport.c */
    len = bacnet_null_application_decode(
        wp_data->application_data, wp_data->application_data_len);
    if (len > 0 && len == wp_data->application_data_len) {
        return true;
    }
    switch (wp_data->object_property) {
        case PROP_TIME_SYNCHRONIZATION_RECIPIENTS:
            /* une liste refusée reste telle quelle, comme dans nc.c */
            memcpy(copie, Destinataires, sizeof(copie));
            copie_nombre = Destinataires_Nombre;
            wp_data->error_code = bacnet_list_write(wp_data->object_instance,
                wp_data->array_index, destinataire_decode,
                destinataire_ajoute, TEMPS_DESTINATAIRES,
                wp_data->application_data,
                (size_t)wp_data->application_data_len);
            if (wp_data->error_code != ERROR_CODE_SUCCESS) {
                memcpy(Destinataires, copie, sizeof(copie));
                Destinataires_Nombre = copie_nombre;
                wp_data->error_class = (wp_data->error_code ==
                                           ERROR_CODE_NO_SPACE_TO_WRITE_PROPERTY)
                    ? ERROR_CLASS_RESOURCES
                    : ERROR_CLASS_PROPERTY;
                return false;
            }
            break;
        case PROP_TIME_SYNCHRONIZATION_INTERVAL:
            if (!write_property_unsigned_decode(wp_data, &valeur, UINT32_MAX)) {
                return false;
            }
            Intervalle = (uint32_t)valeur;
            break;
        case PROP_ALIGN_INTERVALS:
            if (!write_property_boolean_decode(wp_data, &booleen)) {
                return false;
            }
            Aligne = booleen;
            break;
        case PROP_INTERVAL_OFFSET:
            if (!write_property_unsigned_decode(wp_data, &valeur, UINT32_MAX)) {
                return false;
            }
            Decalage = (uint32_t)valeur;
            break;
        case PROP_UTC_TIME_SYNCHRONIZATION_RECIPIENTS:
            /* rien ne change : ni journal ni planification */
            wp_data->error_code = bacnet_list_write(wp_data->object_instance,
                wp_data->array_index, destinataire_utc_decode,
                destinataire_utc_ajoute, 0, wp_data->application_data,
                (size_t)wp_data->application_data_len);
            if (wp_data->error_code != ERROR_CODE_SUCCESS) {
                wp_data->error_class = ERROR_CLASS_PROPERTY;
                return false;
            }
            return true;
        default:
            wp_data->error_class = ERROR_CLASS_PROPERTY;
            wp_data->error_code = ERROR_CODE_UNKNOWN_PROPERTY;
            return false;
    }
    journaliser();
    planifier(time(NULL));
    return true;
}
