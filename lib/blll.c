/**
 * @file
 * @brief BLLL : envoi et réception des trames, attente du join, annonce
 * régulière, et les datalink_* de bacnet-stack.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "bacnet/bacdef.h"
#include "bacnet/basic/object/device.h"
#include "bacnet/basic/sys/debug.h"
#include "bacnet/datalink/datalink.h"
#include "bacnet/npdu.h"

#include "blll.h"

/* File d'envoi : les trames que l'accès ne peut pas encore prendre, avant
   le join ou pendant qu'une trame attend son compte rendu (TS001 3.3.6,
   l. 425-427). Comme la file de la liaison point à point (135-2020,
   10.4.10.2 à 10.4.10.4) : la trame de tête part dès que l'accès est
   prêt. Sans limite d'âge : une réponse arrivée après l'APDU_Timeout du
   client est ignorée par lui, sans rien renvoyer (5.4.4.1,
   UnexpectedPDU_Received). */
#ifndef BLLL_ENVOI_PLACES
#define BLLL_ENVOI_PLACES 3U
#endif
#if (BLLL_ENVOI_PLACES < 1)
#error "BLLL_ENVOI_PLACES : au moins 1"
#endif

struct envoi {
    uint16_t longueur;
    uint8_t trame[BLLL_TRAME_MAX];
};

static struct envoi Envois[BLLL_ENVOI_PLACES];
/* Index de la plus ancienne, et nombre de places prises */
static unsigned Envois_Premiere;
static unsigned Envois_Nombre;
/* La première trame après le join part en confirmé (TS001 6.2.7) */
static bool Premiere_Envoyee;

/* Trames reçues en attente de datalink_receive, comme la file de ZigBee
   (BZLL_RECEIVE_PACKET_COUNT, h_bzll.c:42-44). Une place suffit : l'accès
   remet au plus une trame par appel de blll_acces_task, et blll_receive la
   vide dans le même appel. */
#ifndef BLLL_RECEPTION_PLACES
#define BLLL_RECEPTION_PLACES 1U
#endif

struct reception {
    uint32_t vmac;
    uint16_t longueur;
    uint8_t npdu[BLLL_TRAME_MAX - BLLL_ENTETE_DESCENTE];
};

static struct reception Recues[BLLL_RECEPTION_PLACES];
/* Index de la plus ancienne, et nombre de places prises */
static unsigned Recues_Premiere;
static unsigned Recues_Nombre;

/* Annonce (U.2.10) : la durée de vie T, qui n'est pas remise par blll_init,
   comme BBMD_TTL_Seconds (dlenv.c:44) ; et les secondes de silence avant la
   prochaine annonce, 0 tant qu'aucun uplink n'est parti */
static uint16_t Annonce_Ttl = BLLL_ANNONCE_TTL;
static uint16_t Annonce_Dans;

/* Ma VMAC : l'instance du Device, comme pour ZigBee (h_bzll.c:553) */
static uint32_t ma_vmac(void)
{
    return Device_Object_Instance_Number();
}

static void adresse_depuis_vmac(BACNET_ADDRESS *adresse, uint32_t vmac)
{
    memset(adresse, 0, sizeof(*adresse));
    adresse->mac_len = BLLL_VMAC_TAILLE;
    adresse->mac[0] = (uint8_t)(vmac >> 16);
    adresse->mac[1] = (uint8_t)(vmac >> 8);
    adresse->mac[2] = (uint8_t)vmac;
}

/**
 * @brief Un uplink est parti : le serveur réseau et le hub savent que le
 * nœud est là (TS001 l. 2275-2283) ; l'annonce attend T/2 de plus.
 */
static void uplink_parti(void)
{
    Annonce_Dans = (uint16_t)(Annonce_Ttl / 2U);
}

/**
 * @brief Remet une trame à l'accès ; la première après le join part en
 * confirmé (TS001 6.2.7), les suivantes en non confirmé (Q7).
 */
static bool emettre(const uint8_t *trame, uint16_t longueur)
{
    if (!blll_acces_send(
            BLLL_FPORT_NON_COMPRESSE, trame, longueur, !Premiere_Envoyee)) {
        return false;
    }
    Premiere_Envoyee = true;
    uplink_parti();
    return true;
}

/**
 * @brief Fait partir les trames de la file, la plus ancienne d'abord, tant
 * que l'accès est prêt.
 */
static void vider_file(void)
{
    const struct envoi *tete;

    while (Envois_Nombre != 0 && blll_acces_pret()) {
        tete = &Envois[Envois_Premiere];
        Envois_Premiere = (Envois_Premiere + 1U) % BLLL_ENVOI_PLACES;
        Envois_Nombre--;
        if (emettre(tete->trame, tete->longueur)) {
            debug_printf("blll: trame de %u octets sortie de la file "
                         "(%u encore)\n",
                (unsigned)tete->longueur, Envois_Nombre);
        } else {
            /* L'accès était prêt : le refus ne vient pas d'une attente,
               la trame ne passera pas mieux plus tard */
            debug_printf("blll: trame de %u octets refusée par l'accès "
                         "prêt, jetée\n",
                (unsigned)tete->longueur);
        }
    }
}

/**
 * @brief Envoie une trame, ou la met en file si l'accès n'est pas prêt.
 */
static bool envoyer(const uint8_t *trame, uint16_t longueur)
{
    struct envoi *place;

    /* Les trames en file partent les premières */
    vider_file();
    if (Envois_Nombre == 0 && blll_acces_pret()) {
        return emettre(trame, longueur);
    }
    if (Envois_Nombre == BLLL_ENVOI_PLACES) {
        debug_printf("blll: file d'envoi pleine, trame de %u octets jetée\n",
            (unsigned)longueur);
        return false;
    }
    place = &Envois[(Envois_Premiere + Envois_Nombre) % BLLL_ENVOI_PLACES];
    memcpy(place->trame, trame, longueur);
    place->longueur = longueur;
    Envois_Nombre++;
    debug_printf("blll: %s, trame de %u octets en file (%u sur %u)\n",
        blll_acces_joined() ? "accès occupé" : "pas encore de join",
        (unsigned)longueur, Envois_Nombre, (unsigned)BLLL_ENVOI_PLACES);
    return true;
}

bool blll_init(const char *ifname)
{
    uint32_t vmac = ma_vmac();

    (void)ifname;
    if (vmac > BLLL_VMAC_MAX) {
        debug_printf("blll: instance %lu invalide (12.1.1)\n",
            (unsigned long)vmac);
        return false;
    }
    Envois_Premiere = 0;
    Envois_Nombre = 0;
    Premiere_Envoyee = false;
    Recues_Premiere = 0;
    Recues_Nombre = 0;
    Annonce_Dans = 0;
    debug_printf("blll: VMAC %06lX, annonce après %u s de silence "
                 "(durée de vie %u s)\n",
        (unsigned long)vmac, (unsigned)(Annonce_Ttl / 2U),
        (unsigned)Annonce_Ttl);
    return blll_acces_init();
}

int blll_send_pdu(BACNET_ADDRESS *dest, BACNET_NPDU_DATA *npdu_data,
    uint8_t *pdu, unsigned pdu_len)
{
    uint8_t trame[BLLL_TRAME_MAX];
    uint16_t taille_max = blll_acces_max_payload();
    uint16_t longueur = 0;
    uint32_t vmac_destination;
    bool diffusion;

    /* Comme ZigBee, la liaison n'a pas besoin des données du NPDU */
    (void)npdu_data;
    /* Même ordre que ZigBee (h_bzll.c:364-391) et BACnet/IPv6
       (h_bbmd6.c:448-490) : diffusion, puis adresse de 3 octets. Derrière un
       routeur, mac porte la VMAC du routeur et le NPDU le reste. */
    if (dest->net == BACNET_BROADCAST_NETWORK || dest->mac_len == 0) {
        diffusion = true;
        vmac_destination = 0;
    } else if (dest->mac_len == BLLL_VMAC_TAILLE) {
        diffusion = false;
        vmac_destination = ((uint32_t)dest->mac[0] << 16) |
            ((uint32_t)dest->mac[1] << 8) | (uint32_t)dest->mac[2];
        if (vmac_destination > BLLL_VMAC_MAX) {
            debug_printf("blll: VMAC de destination %06lX invalide (12.1.1)\n",
                (unsigned long)vmac_destination);
            return -1;
        }
    } else {
        debug_printf("blll: adresse de %u octets, envoi impossible\n",
            (unsigned)dest->mac_len);
        return -1;
    }
    if (taille_max > sizeof(trame)) {
        taille_max = sizeof(trame);
    }
    if (pdu_len <= UINT16_MAX) {
        longueur = diffusion
            ? blll_trame_diffusion(
                  trame, taille_max, ma_vmac(), pdu, (uint16_t)pdu_len)
            : blll_trame_adressee(trame, taille_max, ma_vmac(),
                  vmac_destination, pdu, (uint16_t)pdu_len);
    }
    if (longueur == 0) {
        debug_printf(
            "blll: trame refusée, NPDU de %u octets, trame max %u octets\n",
            pdu_len, (unsigned)taille_max);
        return -1;
    }
    if (!envoyer(trame, longueur)) {
        return -1;
    }
    return (int)pdu_len;
}

void blll_receive_frame(uint8_t fport, const uint8_t *octets,
    uint16_t longueur)
{
    uint8_t fonction = 0;
    uint32_t vmac = 0;
    const uint8_t *npdu = NULL;
    uint16_t npdu_longueur = 0;
    struct reception *place;

    /* Seule la règle « non compressé » existe pour l'instant ; les règles
       20 et 21 viendront avec le découpage (Q5) */
    if (fport != BLLL_FPORT_NON_COMPRESSE) {
        debug_printf("blll: FPort %u, trame jetée\n", (unsigned)fport);
        return;
    }
    switch (blll_trame_lire(
        octets, longueur, &fonction, &vmac, &npdu, &npdu_longueur)) {
        case BLLL_LECTURE_OK:
            break;
        case BLLL_LECTURE_TROP_COURTE:
            debug_printf("blll: trame de %u octets, trop courte, jetée\n",
                (unsigned)longueur);
            return;
        case BLLL_LECTURE_TROP_LONGUE:
            debug_printf("blll: trame de %u octets, trop longue, jetée\n",
                (unsigned)longueur);
            return;
        case BLLL_LECTURE_FONCTION_INCONNUE:
            debug_printf("blll: fonction %02X inconnue, trame jetée\n",
                (unsigned)octets[0]);
            return;
        default:
            debug_printf("blll: VMAC source %02X%02X%02X invalide (12.1.1), "
                         "trame jetée\n",
                (unsigned)octets[1], (unsigned)octets[2], (unsigned)octets[3]);
            return;
    }
    /* Ma propre diffusion, remise par le centre à tous les membres (Q3) */
    if (vmac == ma_vmac()) {
        debug_printf("blll: ma propre trame (VMAC %06lX), jetée\n",
            (unsigned long)vmac);
        return;
    }
    if (Recues_Nombre == BLLL_RECEPTION_PLACES) {
        debug_printf("blll: réception pleine, trame de %06lX jetée\n",
            (unsigned long)vmac);
        return;
    }
    place = &Recues[(Recues_Premiere + Recues_Nombre) % BLLL_RECEPTION_PLACES];
    place->vmac = vmac;
    place->longueur = npdu_longueur;
    memcpy(place->npdu, npdu, npdu_longueur);
    Recues_Nombre++;
    debug_printf("blll: trame %s de %06lX, NPDU de %u octets\n",
        (fonction == BLLL_FONCTION_DIFFUSION) ? "diffusée" : "adressée",
        (unsigned long)vmac, (unsigned)npdu_longueur);
}

uint16_t blll_receive(BACNET_ADDRESS *src, uint8_t *pdu, uint16_t max_pdu,
    unsigned timeout)
{
    const struct reception *place;

    /* L'accès ne tourne que si rien n'attend : une trame déjà reçue part
       tout de suite */
    if (Recues_Nombre == 0) {
        blll_acces_task(timeout);
    }
    vider_file();
    if (Recues_Nombre == 0 || src == NULL || pdu == NULL) {
        return 0;
    }
    place = &Recues[Recues_Premiere];
    Recues_Premiere = (Recues_Premiere + 1U) % BLLL_RECEPTION_PLACES;
    Recues_Nombre--;
    if (place->longueur > max_pdu) {
        debug_printf("blll: NPDU de %u octets, plus que le tampon de %u, "
                     "jeté\n",
            (unsigned)place->longueur, (unsigned)max_pdu);
        return 0;
    }
    memcpy(pdu, place->npdu, place->longueur);
    /* L'auteur, sur le réseau local (net 0), comme ZigBee */
    adresse_depuis_vmac(src, place->vmac);
    return place->longueur;
}

bool blll_annonce_ttl_set(uint16_t secondes)
{
    if (secondes < 2U) {
        return false;
    }
    Annonce_Ttl = secondes;
    return true;
}

void blll_maintenance_timer(uint16_t seconds)
{
    uint8_t trame[BLLL_ANNONCE_TAILLE];
    uint16_t taille_max = blll_acces_max_payload();
    uint16_t longueur;

    if (Annonce_Dans == 0) {
        return;
    }
    if (Annonce_Dans > seconds) {
        Annonce_Dans = (uint16_t)(Annonce_Dans - seconds);
        return;
    }
    /* Une trame attend dans la file : en partant, elle relancera le
       compteur, l'annonce est inutile */
    if (Envois_Nombre != 0) {
        return;
    }
    if (taille_max > sizeof(trame)) {
        taille_max = sizeof(trame);
    }
    debug_printf("blll: annonce, durée de vie %u s\n", (unsigned)Annonce_Ttl);
    longueur = blll_trame_annonce(trame, taille_max, ma_vmac(), Annonce_Ttl);
    /* Envoyée, elle relance le compteur comme tout uplink */
    if (longueur != 0 && envoyer(trame, longueur)) {
        return;
    }
    /* Pas de nouvel essai chaque seconde : comme dlenv.c:966-969 */
    Annonce_Dans = (uint16_t)(Annonce_Ttl / 2U);
    debug_printf("blll: annonce non envoyée, nouvel essai dans %u s\n",
        (unsigned)Annonce_Dans);
}

unsigned blll_vmac_count(void)
{
    uint8_t deveui[BLLL_DEVEUI_TAILLE];

    if (!blll_acces_deveui(deveui)) {
        debug_printf("blll: DevEUI inconnu, table des VMAC vide\n");
        return 0;
    }
    return 1;
}

bool blll_vmac_entry_by_index(unsigned index, BACNET_VMAC_ENTRY *entry)
{
    uint8_t deveui[BLLL_DEVEUI_TAILLE];
    uint32_t vmac = ma_vmac();

    /* Le DevEUI n'est pas copié ici : il est demandé à l'accès à chaque
       lecture */
    if (index != 0 || entry == NULL || !blll_acces_deveui(deveui)) {
        return false;
    }
    entry->virtual_mac_address.len = BLLL_VMAC_TAILLE;
    entry->virtual_mac_address.adr[0] = (uint8_t)(vmac >> 16);
    entry->virtual_mac_address.adr[1] = (uint8_t)(vmac >> 8);
    entry->virtual_mac_address.adr[2] = (uint8_t)vmac;
    entry->native_mac_address_len = BLLL_DEVEUI_TAILLE;
    memcpy(entry->native_mac_address, deveui, BLLL_DEVEUI_TAILLE);
    return true;
}

void blll_get_broadcast_address(BACNET_ADDRESS *dest)
{
    /* Comme ZigBee (h_bzll.c:525) : VMAC FFFFFF, diffusion globale */
    if (dest) {
        adresse_depuis_vmac(dest, 0xFFFFFFUL);
        dest->net = BACNET_BROADCAST_NETWORK;
    }
}

void blll_get_my_address(BACNET_ADDRESS *my_address)
{
    if (my_address) {
        adresse_depuis_vmac(my_address, ma_vmac());
    }
}

/* bacnet-stack, compilé avec BACDL_CUSTOM, appelle ces fonctions */
bool datalink_init(const char *ifname)
{
    return blll_init(ifname);
}

int datalink_send_pdu(BACNET_ADDRESS *dest, BACNET_NPDU_DATA *npdu_data,
    uint8_t *pdu, unsigned pdu_len)
{
    return blll_send_pdu(dest, npdu_data, pdu, pdu_len);
}

uint16_t datalink_receive(BACNET_ADDRESS *src, uint8_t *pdu, uint16_t max_pdu,
    unsigned timeout)
{
    return blll_receive(src, pdu, max_pdu, timeout);
}

void datalink_get_broadcast_address(BACNET_ADDRESS *dest)
{
    blll_get_broadcast_address(dest);
}

void datalink_get_my_address(BACNET_ADDRESS *my_address)
{
    blll_get_my_address(my_address);
}

void datalink_maintenance_timer(uint16_t seconds)
{
    blll_maintenance_timer(seconds);
}
