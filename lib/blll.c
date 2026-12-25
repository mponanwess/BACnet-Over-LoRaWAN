/**
 * @file
 * @brief BLLL : envoi et réception des trames, entières ou en fragments
 * SCHC, attente du join, attente pseudo-aléatoire après une trame de
 * groupe, annonce régulière, et les datalink_* de bacnet-stack.
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "bacnet/bacdef.h"
#include "bacnet/basic/object/device.h"
#include "bacnet/basic/sys/debug.h"
#include "bacnet/basic/sys/mstimer.h"
#include "bacnet/datalink/datalink.h"
#include "bacnet/npdu.h"

#include "blll.h"
#include "schc.h"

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

/* Fragmentation SCHC (schc.h), un paquet à la fois dans chaque sens : une
   trame plus grande que la taille permise part en fragments sur le FPort
   20, avant les trames de la file ; les fragments d'un downlink arrivent
   sur le FPort 21 */
static SCHC_EMETTEUR Emetteur;
static SCHC_RECEPTEUR Recepteur;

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

/* Après une trame de groupe, rien ne part pendant un délai tiré au hasard,
   en millisecondes, de 0 à BLLL_ATTENTE_GROUPE_MAX secondes (blll.h) : son
   échéance, et si elle court (une mstimer de 0 ms n'expire jamais,
   mstimer.c:162-171). Décompté en millisecondes : à la seconde près, les
   nœuds, réveillés ensemble par la même trame de groupe, repartaient
   ensemble (essai S du 2026-12-22). L'état du générateur pseudo-aléatoire
   est semé par ma VMAC : une suite différente pour chaque nœud, comme pour
   les renvois de TS001-1.0.4 (l. 1593-1595, p. 49). */
static struct mstimer Attente_Groupe;
static bool Attente_En_Cours;
static uint32_t Hasard;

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
 * @brief Tire le prochain nombre pseudo-aléatoire : xorshift32 (Marsaglia,
 * « Xorshift RNGs », 2003), jamais nul si l'état ne l'est pas.
 */
static uint32_t hasard(void)
{
    Hasard ^= Hasard << 13;
    Hasard ^= Hasard >> 17;
    Hasard ^= Hasard << 5;
    return Hasard;
}

/**
 * @brief Si l'attente après une trame de groupe court encore.
 */
static bool en_attente(void)
{
    if (Attente_En_Cours && mstimer_expired(&Attente_Groupe)) {
        Attente_En_Cours = false;
    }
    return Attente_En_Cours;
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
 * @brief Remet une trame, ou un fragment, à l'accès ; le premier uplink
 * après le join part en confirmé (TS001 6.2.7), les suivants en non
 * confirmé (Q7).
 */
static bool emettre(uint8_t fport, const uint8_t *octets, uint16_t longueur)
{
    if (!blll_acces_send(fport, octets, longueur, !Premiere_Envoyee)) {
        return false;
    }
    Premiere_Envoyee = true;
    uplink_parti();
    return true;
}

/**
 * @brief Envoie le prochain fragment du paquet en cours, coupé à la taille
 * permise à cet instant. Refusé par l'accès prêt, le paquet est abandonné :
 * comme une trame, il ne passerait pas mieux plus tard.
 */
static bool emettre_fragment(void)
{
    static uint8_t fragment[SCHC_ENTETE + SCHC_RCS + SCHC_PAQUET_MAX];
    uint16_t taille_max = blll_acces_max_payload();
    uint16_t longueur;

    if (taille_max > sizeof(fragment)) {
        taille_max = sizeof(fragment);
    }
    longueur = schc_emetteur_fragment(&Emetteur, fragment, taille_max);
    if (longueur != 0 &&
        emettre(BLLL_FPORT_FRAGMENT_MONTEE, fragment, longueur)) {
        schc_emetteur_parti(&Emetteur);
        debug_printf("blll: fragment FCN %u, %u octets\n",
            (unsigned)(fragment[0] & SCHC_FCN_DERNIER), (unsigned)longueur);
        return true;
    }
    debug_printf("blll: fragment refusé (%u octets permis), paquet "
                 "abandonné\n",
        (unsigned)taille_max);
    schc_emetteur_abandon(&Emetteur);
    return false;
}

/**
 * @brief Fait partir une trame : entière sur le FPort 22 si elle tient
 * dans la taille permise à cet instant, sinon en fragments SCHC, à
 * commencer par le premier.
 */
static bool partir(const uint8_t *trame, uint16_t longueur)
{
    if (longueur <= blll_acces_max_payload()) {
        return emettre(BLLL_FPORT_NON_COMPRESSE, trame, longueur);
    }
    if (!schc_emetteur_debut(&Emetteur, trame, longueur)) {
        return false;
    }
    debug_printf("blll: trame de %u octets en fragments, %u octets permis\n",
        (unsigned)longueur, (unsigned)blll_acces_max_payload());
    return emettre_fragment();
}

/**
 * @brief Fait partir, tant que l'accès est prêt et hors de l'attente après
 * une trame de groupe, les fragments du paquet en cours, puis les trames de
 * la file, la plus ancienne d'abord.
 */
static void vider_file(void)
{
    const struct envoi *tete;

    while (!en_attente() && blll_acces_pret()) {
        if (schc_emetteur_en_cours(&Emetteur)) {
            (void)emettre_fragment();
            continue;
        }
        if (Envois_Nombre == 0) {
            break;
        }
        tete = &Envois[Envois_Premiere];
        Envois_Premiere = (Envois_Premiere + 1U) % BLLL_ENVOI_PLACES;
        Envois_Nombre--;
        if (partir(tete->trame, tete->longueur)) {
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
 * @brief Envoie une trame, ou la met en file si l'accès n'est pas prêt ou
 * pendant l'attente après une trame de groupe.
 */
static bool envoyer(const uint8_t *trame, uint16_t longueur)
{
    struct envoi *place;

    /* Le paquet en cours et les trames en file partent les premiers : prêt
       au retour, l'accès n'a plus rien d'autre à envoyer */
    vider_file();
    if (Envois_Nombre == 0 && !en_attente() && blll_acces_pret()) {
        return partir(trame, longueur);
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
        en_attente()          ? "attente après une trame de groupe"
            : blll_acces_joined() ? "accès occupé"
                                  : "pas encore de join",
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
    schc_emetteur_init(&Emetteur);
    schc_recepteur_init(&Recepteur);
    Recues_Premiere = 0;
    Recues_Nombre = 0;
    Annonce_Dans = 0;
    Attente_En_Cours = false;
    /* Semé par la VMAC, mélangée (hachage multiplicatif de Knuth) : des
       VMAC voisines donnent des suites différentes ; jamais nul, car
       vmac + 1 n'est pas nul et le multiplicateur est impair */
    Hasard = (uint32_t)((vmac + 1UL) * 2654435761UL);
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
    /* Seule BLLL_TRAME_MAX limite la trame : plus grande que la taille
       permise au moment de partir, elle partira en fragments */
    if (pdu_len <= UINT16_MAX) {
        longueur = diffusion
            ? blll_trame_diffusion(
                  trame, sizeof(trame), ma_vmac(), pdu, (uint16_t)pdu_len)
            : blll_trame_adressee(trame, sizeof(trame), ma_vmac(),
                  vmac_destination, pdu, (uint16_t)pdu_len);
    }
    if (longueur == 0) {
        debug_printf(
            "blll: trame refusée, NPDU de %u octets, trame max %u octets\n",
            pdu_len, (unsigned)sizeof(trame));
        return -1;
    }
    if (!envoyer(trame, longueur)) {
        return -1;
    }
    return (int)pdu_len;
}

/**
 * @brief Lit une trame descendante entière, arrivée sur le FPort 22 ou
 * recollée par SCHC, et garde son NPDU pour blll_receive.
 */
static void trame_recue(const uint8_t *octets, uint16_t longueur)
{
    uint8_t fonction = 0;
    uint32_t vmac = 0;
    const uint8_t *npdu = NULL;
    uint16_t npdu_longueur = 0;
    struct reception *place;
    unsigned long delai;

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
    /* Ma VMAC en source : le hub ne relaie rien d'un nœud à un autre
       (étoile stricte, hub.h), la trame vient donc de l'application qui
       porte le hub, réglée sur mon instance de Device. Une erreur de
       configuration : l'instance est unique dans l'interréseau (12.1.1.3)
       et sert de VMAC (H.7.2). */
    if (vmac == ma_vmac()) {
        debug_printf("blll: VMAC source %06lX, la mienne (instance de Device "
                     "en double, 12.1.1.3), trame jetée\n",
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
    if (fonction == BLLL_FONCTION_DIFFUSION) {
        /* Une trame de groupe : les autres nœuds l'ont reçue au même
           instant, mes réponses attendent un délai tiré au hasard */
        delai = hasard() % ((BLLL_ATTENTE_GROUPE_MAX * 1000UL) + 1UL);
        mstimer_set(&Attente_Groupe, delai);
        Attente_En_Cours = (delai != 0);
        debug_printf("blll: trame de groupe, envois retenus %lu ms\n", delai);
    }
}

void blll_receive_frame(uint8_t fport, const uint8_t *octets,
    uint16_t longueur)
{
    const uint8_t *trame = NULL;
    uint16_t trame_longueur = 0;

    /* Règle 22 : une trame entière ; règle 21 : un fragment de downlink.
       Rien ne doit arriver sur la 20 : en No-ACK, il n'y a aucun message
       de contrôle (RFC 9011 §5.2) */
    if (fport == BLLL_FPORT_NON_COMPRESSE) {
        trame_recue(octets, longueur);
    } else if (fport == BLLL_FPORT_FRAGMENT_DESCENTE) {
        if (schc_recepteur_fragment(&Recepteur, octets, longueur, &trame,
                &trame_longueur) == SCHC_RECU_COMPLET) {
            trame_recue(trame, trame_longueur);
        }
    } else {
        debug_printf("blll: FPort %u, trame jetée\n", (unsigned)fport);
    }
}

/* L'heure du réseau : le rappel de l'application, si elle l'a reçue, et les
   secondes avant de la redemander, BLLL_HEURE_PERIODE après chaque
   réponse. blll_init ne les remet pas : le rappel est donné avant. */
#ifndef BLLL_HEURE_PERIODE
#define BLLL_HEURE_PERIODE 86400UL
#endif
#if (BLLL_HEURE_PERIODE < 1)
#error "BLLL_HEURE_PERIODE : au moins 1 s"
#endif
static blll_heure_cb Heure_Rappel;
static bool Heure_Recue;
static uint32_t Heure_Dans;

void blll_heure_set_callback(blll_heure_cb rappel)
{
    Heure_Rappel = rappel;
    Heure_Recue = false;
    Heure_Dans = 0;
}

bool blll_heure_voulue(void)
{
    return (Heure_Rappel != NULL) && !Heure_Recue;
}

void blll_receive_heure(BACNET_DATE *date, BACNET_TIME *heure)
{
    if ((Heure_Rappel == NULL) || (date == NULL) || (heure == NULL)) {
        return;
    }
    Heure_Recue = true;
    Heure_Dans = BLLL_HEURE_PERIODE;
    Heure_Rappel(date, heure);
}

/* Le compte à rebours de l'heure : à zéro, elle est de nouveau voulue, et
   la trame suivante la redemande (TS001-1.0.4 §5.9, p. 41 : sans fréquence
   imposée) */
static void heure_minuterie(uint16_t seconds)
{
    if (!Heure_Recue) {
        return;
    }
    if (Heure_Dans > seconds) {
        Heure_Dans -= seconds;
        return;
    }
    Heure_Dans = 0;
    Heure_Recue = false;
    debug_printf("blll: heure redemandée au réseau (%lu s après la "
                 "dernière)\n",
        (unsigned long)BLLL_HEURE_PERIODE);
}

uint16_t blll_receive(BACNET_ADDRESS *src, uint8_t *pdu, uint16_t max_pdu,
    unsigned timeout)
{
    const struct reception *place;

    /* L'accès ne tourne que si rien n'attend : une trame déjà reçue part
       tout de suite. Si un envoi attend la fin de l'attente après une
       trame de groupe, l'accès rend la main à cette fin : l'envoi part à
       l'instant tiré, pas au prochain réveil, commun à tous les nœuds */
    if (Recues_Nombre == 0) {
        if (en_attente() &&
            (Envois_Nombre != 0 || schc_emetteur_en_cours(&Emetteur)) &&
            mstimer_remaining(&Attente_Groupe) < timeout) {
            timeout = (unsigned)mstimer_remaining(&Attente_Groupe);
        }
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

    /* Inactivity Timer du paquet SCHC en cours de réception */
    schc_recepteur_minuterie(&Recepteur, seconds);
    /* Avant l'annonce, qui ne compte rien avant le premier uplink */
    heure_minuterie(seconds);
    if (Annonce_Dans == 0) {
        return;
    }
    if (Annonce_Dans > seconds) {
        Annonce_Dans = (uint16_t)(Annonce_Dans - seconds);
        return;
    }
    /* Une trame attend dans la file, ou des fragments : en partant, ils
       relanceront le compteur, l'annonce est inutile */
    if (Envois_Nombre != 0 || schc_emetteur_en_cours(&Emetteur)) {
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
