/**
 * @file
 * @brief Fonction de hub de la BLLL : table VMAC <-> DevEUI, réception des
 * uplinks pour le client, envoi de ses messages en downlink, entiers ou en
 * fragments SCHC. Les datalink_* de bacnet-stack côté client sont dans
 * hub-datalink.c.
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
#include "bacnet/npdu.h"

#include "hub.h"
#include "schc.h"

/* Table des nœuds connus. La plus récente gagne : toute entrée qui a la
   même VMAC ou le même DevEUI qu'un nouvel uplink est remplacée (O.6.1,
   p. 1182 ; bzllvmac.c:138-155).

   Une entrée périmée est retirée (O.6.1) : après T + 30 s sans trame
   entière de son nœud, T étant la durée de vie de sa dernière annonce,
   comme une entrée de la FDT d'un BBMD (U.4.5.5 ; bvlc.c:1572-1576 et
   bvlc_foreign_device_table_maintenance_timer). Deux écarts, voulus : la
   minuterie repart à toute trame, et pas seulement à l'annonce, puisque
   le nœud ne s'annonce qu'après T/2 sans uplink ; et le hub n'interroge
   pas le nœud avant de le retirer, comme le fait la BZLL (O.6.1) : chaque
   downlink coûte cher, et l'annonce régulière tient lieu de réponse. */
struct noeud {
    uint32_t vmac;
    uint8_t deveui[BLLL_DEVEUI_TAILLE];
    /* DTag du dernier downlink fragmenté vers ce nœud */
    uint8_t dtag;
    /* T de sa dernière annonce, BLLL_ANNONCE_TTL avant la première */
    uint16_t ttl;
    /* Secondes avant son retrait */
    uint32_t reste;
};

/* La période de grâce ajoutée à T, fixe (U.4.5.5) */
#define GRACE_SECONDES 30U

static struct noeud Noeuds[BLLL_HUB_NOEUDS];
static unsigned Noeuds_Nombre;

/* Une place pour le NPDU destiné au client, comme côté nœud : l'accès
   remet au plus un uplink par appel, et blll_hub_receive la vide aussitôt */
static uint32_t Recue_Vmac;
static uint16_t Recue_Longueur;
static uint8_t Recue_Npdu[BLLL_TRAME_MAX - BLLL_ENTETE_DIFFUSION];
static bool Recue_Pleine;

/* Reconstitution des uplinks fragmentés (schc.h) : une par nœud qui envoie
   un paquet, repérée par son DevEUI, puisque la VMAC n'est connue qu'une
   fois la trame recollée. Celle d'un nœud qui n'a rien en cours sert au
   prochain qui commence un paquet. */
struct reconstitution {
    uint8_t deveui[BLLL_DEVEUI_TAILLE];
    SCHC_RECEPTEUR recepteur;
};

static struct reconstitution Reconstitutions[BLLL_HUB_NOEUDS];

/* Découpage des downlinks trop grands : tous les fragments d'un message
   sont remis d'un coup à l'accès, à la suite, et partent dans cet ordre :
   l'accès simulé les met dans la file du réseau, l'accès TTN les publie
   un à un, chacun au down/sent du précédent. Le DTag
   change à chaque message vers un même nœud, et vers le groupe. Celui d'un
   nœud retiré puis rappris repart de 0, comme après un redémarrage du
   routeur : sans conséquence, le nœud commence un nouveau paquet à chaque
   FCN 0, et le RCS jette un mélange de deux paquets (RFC 8724 §8.2.4 : des
   DTag différents seulement pour des envois qui peuvent se chevaucher).
   Tant que l'accès fait d'une diffusion une copie par nœud (TTN,
   simulateur), un message de groupe ne se glisse jamais entre les
   fragments d'un message adressé (RFC 9011 §5.6) ; un vrai multicast
   demanderait un FPort à part pour les fragments de groupe (RFC 8724
   §8.2.4). */
static SCHC_EMETTEUR Emetteur;
static uint8_t Dtag_Groupe;

/* Le rappel de l'application quand un nœud est appris (hub.h) */
static blll_hub_appris_t Rappel_Appris;

/* VMAC du client : l'instance de son Device, comme pour le nœud (H.7.2) */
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

/* DevEUI en 16 chiffres hexadécimaux, pour les logs */
static const char *texte_deveui(
    char texte[2U * BLLL_DEVEUI_TAILLE + 1U], const uint8_t *deveui)
{
    static const char chiffres[] = "0123456789ABCDEF";
    unsigned i;

    for (i = 0; i < BLLL_DEVEUI_TAILLE; i++) {
        texte[2U * i] = chiffres[deveui[i] >> 4];
        texte[(2U * i) + 1U] = chiffres[deveui[i] & 0x0FU];
    }
    texte[2U * BLLL_DEVEUI_TAILLE] = '\0';
    return texte;
}

static struct noeud *trouver(uint32_t vmac)
{
    unsigned i;

    for (i = 0; i < Noeuds_Nombre; i++) {
        if (Noeuds[i].vmac == vmac) {
            return &Noeuds[i];
        }
    }
    return NULL;
}

/**
 * @brief La reconstitution du nœud de ce DevEUI ; à défaut, une qui n'a
 * rien en cours, et qui lui est donnée.
 * @return NULL si toutes ont un paquet en cours
 */
static SCHC_RECEPTEUR *recepteur_de(const uint8_t *deveui)
{
    struct reconstitution *libre = NULL;
    unsigned i;

    for (i = 0; i < BLLL_HUB_NOEUDS; i++) {
        if (memcmp(Reconstitutions[i].deveui, deveui, BLLL_DEVEUI_TAILLE) ==
            0) {
            return &Reconstitutions[i].recepteur;
        }
        if (libre == NULL && !Reconstitutions[i].recepteur.en_cours) {
            libre = &Reconstitutions[i];
        }
    }
    if (libre == NULL) {
        return NULL;
    }
    memcpy(libre->deveui, deveui, BLLL_DEVEUI_TAILLE);
    schc_recepteur_init(&libre->recepteur);
    return &libre->recepteur;
}

/**
 * @brief Apprend VMAC <-> DevEUI depuis une trame montante entière.
 * @return l'entrée du nœud, nouvelle ou non, dont l'appelant relance la
 * minuterie ; NULL si la table est pleine
 */
static struct noeud *apprendre(uint32_t vmac, const uint8_t *deveui)
{
    char ancien[2U * BLLL_DEVEUI_TAILLE + 1U];
    char nouveau[2U * BLLL_DEVEUI_TAILLE + 1U];
    struct noeud *noeud;
    unsigned i = 0;
    bool meme_vmac;
    bool meme_deveui;

    while (i < Noeuds_Nombre) {
        meme_vmac = Noeuds[i].vmac == vmac;
        meme_deveui =
            memcmp(Noeuds[i].deveui, deveui, BLLL_DEVEUI_TAILLE) == 0;
        if (meme_vmac && meme_deveui) {
            return &Noeuds[i];
        }
        if (!meme_vmac && !meme_deveui) {
            i++;
            continue;
        }
        if (meme_vmac) {
            debug_printf("blll-hub: VMAC %06lX, DevEUI %s remplacé par %s\n",
                (unsigned long)vmac, texte_deveui(ancien, Noeuds[i].deveui),
                texte_deveui(nouveau, deveui));
        } else {
            debug_printf("blll-hub: DevEUI %s, VMAC %06lX remplacée par "
                         "%06lX\n",
                texte_deveui(nouveau, deveui),
                (unsigned long)Noeuds[i].vmac, (unsigned long)vmac);
        }
        /* L'entrée est retirée : la dernière prend sa place */
        Noeuds[i] = Noeuds[--Noeuds_Nombre];
    }
    if (Noeuds_Nombre == BLLL_HUB_NOEUDS) {
        debug_printf("blll-hub: table pleine (%u nœuds), %06lX non appris\n",
            (unsigned)BLLL_HUB_NOEUDS, (unsigned long)vmac);
        return NULL;
    }
    noeud = &Noeuds[Noeuds_Nombre++];
    noeud->vmac = vmac;
    memcpy(noeud->deveui, deveui, BLLL_DEVEUI_TAILLE);
    noeud->dtag = 0;
    noeud->ttl = BLLL_ANNONCE_TTL;
    debug_printf("blll-hub: %06lX appris, DevEUI %s\n", (unsigned long)vmac,
        texte_deveui(nouveau, deveui));
    if (Rappel_Appris != NULL) {
        Rappel_Appris(vmac);
    }
    return noeud;
}

/**
 * @brief Retire l'entrée périmée index : la dernière prend sa place.
 */
static void retirer_perimee(unsigned index)
{
    char texte[2U * BLLL_DEVEUI_TAILLE + 1U];

    debug_printf("blll-hub: %06lX retiré, DevEUI %s : aucune trame en %lu s "
                 "(T + 30 s)\n",
        (unsigned long)Noeuds[index].vmac,
        texte_deveui(texte, Noeuds[index].deveui),
        (unsigned long)Noeuds[index].ttl + GRACE_SECONDES);
    Noeuds[index] = Noeuds[--Noeuds_Nombre];
}

void blll_hub_appris_set(blll_hub_appris_t rappel)
{
    Rappel_Appris = rappel;
}

bool blll_hub_init(const char *ifname)
{
    uint32_t vmac = ma_vmac();

    (void)ifname;
    if (vmac > BLLL_VMAC_MAX) {
        debug_printf("blll-hub: instance %lu invalide (12.1.1)\n",
            (unsigned long)vmac);
        return false;
    }
    Noeuds_Nombre = 0;
    Recue_Pleine = false;
    memset(Reconstitutions, 0, sizeof(Reconstitutions));
    schc_emetteur_init(&Emetteur);
    Dtag_Groupe = 0;
    debug_printf("blll-hub: VMAC %06lX, table de %u nœuds\n",
        (unsigned long)vmac, (unsigned)BLLL_HUB_NOEUDS);
    return blll_hub_acces_init();
}

/**
 * @brief Remet un downlink à l'accès : adressé au nœud, ou au groupe si
 * noeud vaut NULL.
 */
static bool envoyer_descente(const struct noeud *noeud, uint8_t fport,
    const uint8_t *octets, uint16_t longueur)
{
    return (noeud == NULL)
        ? blll_hub_acces_send_groupe(fport, octets, longueur)
        : blll_hub_acces_send(noeud->deveui, fport, octets, longueur);
}

/**
 * @brief Envoie une trame plus grande qu'un downlink en fragments SCHC sur
 * le FPort 21, tous à la suite, coupés à taille_max.
 * @param noeud le destinataire, ou NULL pour le groupe
 * @return false si l'accès refuse un fragment : le message est abandonné,
 * et le nœud jettera ce qu'il en a reçu
 */
static bool envoyer_fragments(struct noeud *noeud, const uint8_t *trame,
    uint16_t longueur, uint16_t taille_max)
{
    uint8_t fragment[SCHC_ENTETE + SCHC_RCS + SCHC_PAQUET_MAX];
    uint8_t *dtag = (noeud == NULL) ? &Dtag_Groupe : &noeud->dtag;
    uint16_t fragment_longueur;
    unsigned nombre = 0;

    if (taille_max > sizeof(fragment)) {
        taille_max = sizeof(fragment);
    }
    /* schc_emetteur_debut change le DTag : il part de celui du dernier
       message vers ce destinataire */
    Emetteur.dtag = *dtag;
    if (!schc_emetteur_debut(&Emetteur, trame, longueur)) {
        return false;
    }
    *dtag = Emetteur.dtag;
    while (schc_emetteur_en_cours(&Emetteur)) {
        fragment_longueur =
            schc_emetteur_fragment(&Emetteur, fragment, taille_max);
        if (fragment_longueur == 0 ||
            !envoyer_descente(noeud, BLLL_FPORT_FRAGMENT_DESCENTE, fragment,
                fragment_longueur)) {
            debug_printf("blll-hub: fragment %u refusé, message abandonné\n",
                nombre);
            schc_emetteur_abandon(&Emetteur);
            return false;
        }
        schc_emetteur_parti(&Emetteur);
        nombre++;
    }
    debug_printf("blll-hub: trame de %u octets en %u fragments, %u octets "
                 "au plus\n",
        (unsigned)longueur, nombre, (unsigned)taille_max);
    return true;
}

int blll_hub_send_pdu(BACNET_ADDRESS *dest, BACNET_NPDU_DATA *npdu_data,
    uint8_t *pdu, unsigned pdu_len)
{
    uint8_t trame[BLLL_TRAME_MAX];
    uint16_t taille_max = blll_hub_acces_max_downlink();
    uint16_t longueur = 0;
    struct noeud *noeud = NULL;
    uint32_t vmac;
    bool diffusion;
    bool parti;

    (void)npdu_data;
    /* Même ordre que blll_send_pdu : diffusion, puis adresse de 3 octets */
    if (dest->net == BACNET_BROADCAST_NETWORK || dest->mac_len == 0) {
        diffusion = true;
    } else if (dest->mac_len == BLLL_VMAC_TAILLE) {
        diffusion = false;
        vmac = ((uint32_t)dest->mac[0] << 16) |
            ((uint32_t)dest->mac[1] << 8) | (uint32_t)dest->mac[2];
        noeud = trouver(vmac);
        if (noeud == NULL) {
            /* Comme le hub de BACnet/SC (AB.5.3.2, bsc-hub-function.c:342) */
            debug_printf("blll-hub: VMAC %06lX inconnue, envoi refusé\n",
                (unsigned long)vmac);
            return -1;
        }
    } else {
        debug_printf("blll-hub: adresse de %u octets, envoi impossible\n",
            (unsigned)dest->mac_len);
        return -1;
    }
    /* Seule BLLL_TRAME_MAX limite la trame : plus grande qu'un downlink,
       elle part en fragments */
    if (pdu_len <= UINT16_MAX) {
        longueur = diffusion
            ? blll_trame_diffusion(
                  trame, sizeof(trame), ma_vmac(), pdu, (uint16_t)pdu_len)
            : blll_trame_descente_adressee(
                  trame, sizeof(trame), ma_vmac(), pdu, (uint16_t)pdu_len);
    }
    if (longueur == 0) {
        debug_printf("blll-hub: trame refusée, NPDU de %u octets, trame max "
                     "%u octets\n",
            pdu_len, (unsigned)sizeof(trame));
        return -1;
    }
    parti = (longueur <= taille_max)
        ? envoyer_descente(noeud, BLLL_FPORT_NON_COMPRESSE, trame, longueur)
        : envoyer_fragments(noeud, trame, longueur, taille_max);
    if (!parti) {
        return -1;
    }
    return (int)pdu_len;
}

/**
 * @brief Lit une trame montante entière, arrivée sur le FPort 22 ou
 * recollée par SCHC : apprend son auteur, et garde son NPDU s'il est pour
 * le client.
 */
static void trame_montante_recue(
    const uint8_t *deveui, const uint8_t *octets, uint16_t longueur)
{
    uint8_t fonction = 0;
    uint32_t source = 0;
    uint32_t destination = 0;
    const uint8_t *npdu = NULL;
    uint16_t npdu_longueur = 0;
    struct noeud *noeud;

    switch (blll_trame_lire_montante(octets, longueur, &fonction, &source,
        &destination, &npdu, &npdu_longueur)) {
        case BLLL_LECTURE_OK:
            break;
        case BLLL_LECTURE_TROP_COURTE:
            debug_printf("blll-hub: trame de %u octets, trop courte, jetée\n",
                (unsigned)longueur);
            return;
        case BLLL_LECTURE_TROP_LONGUE:
            debug_printf("blll-hub: trame de %u octets, trop longue, jetée\n",
                (unsigned)longueur);
            return;
        case BLLL_LECTURE_FONCTION_INCONNUE:
            debug_printf("blll-hub: fonction %02X inconnue, trame jetée\n",
                (unsigned)octets[0]);
            return;
        default:
            debug_printf("blll-hub: VMAC invalide (12.1.1), trame jetée\n");
            return;
    }
    /* Sa source reste valable, même si la trame n'est pas pour le client :
       sa minuterie repart, avec le T de l'annonce s'il en apporte un */
    noeud = apprendre(source, deveui);
    if (noeud != NULL) {
        if (fonction == BLLL_FONCTION_ANNONCE) {
            noeud->ttl = blll_trame_lire_ttl(octets);
        }
        noeud->reste = (uint32_t)noeud->ttl + GRACE_SECONDES;
    }
    if (fonction == BLLL_FONCTION_ANNONCE) {
        debug_printf("blll-hub: annonce de %06lX, durée de vie %u s\n",
            (unsigned long)source, (unsigned)blll_trame_lire_ttl(octets));
        return;
    }
    if (fonction == BLLL_FONCTION_ADRESSEE && destination != ma_vmac()) {
        debug_printf("blll-hub: trame de %06lX pour %06lX, pas pour le "
                     "client, jetée\n",
            (unsigned long)source, (unsigned long)destination);
        return;
    }
    if (Recue_Pleine) {
        debug_printf("blll-hub: réception pleine, trame de %06lX jetée\n",
            (unsigned long)source);
        return;
    }
    Recue_Vmac = source;
    Recue_Longueur = npdu_longueur;
    memcpy(Recue_Npdu, npdu, npdu_longueur);
    Recue_Pleine = true;
    debug_printf("blll-hub: trame %s de %06lX, NPDU de %u octets\n",
        (fonction == BLLL_FONCTION_DIFFUSION) ? "diffusée" : "adressée",
        (unsigned long)source, (unsigned)npdu_longueur);
}

void blll_hub_receive_uplink(const uint8_t deveui[BLLL_DEVEUI_TAILLE],
    uint8_t fport, const uint8_t *octets, uint16_t longueur)
{
    char texte[2U * BLLL_DEVEUI_TAILLE + 1U];
    SCHC_RECEPTEUR *recepteur;
    const uint8_t *trame = NULL;
    uint16_t trame_longueur = 0;

    /* Règle 22 : une trame entière ; règle 20 : un fragment d'uplink. Rien
       ne doit arriver sur la 21 : en No-ACK, il n'y a aucun message de
       contrôle (RFC 9011 §5.2) */
    if (fport == BLLL_FPORT_NON_COMPRESSE) {
        trame_montante_recue(deveui, octets, longueur);
        return;
    }
    if (fport != BLLL_FPORT_FRAGMENT_MONTEE) {
        debug_printf("blll-hub: FPort %u, trame jetée\n", (unsigned)fport);
        return;
    }
    debug_printf("blll-hub: fragment de %s, %u octets\n",
        texte_deveui(texte, deveui), (unsigned)longueur);
    recepteur = recepteur_de(deveui);
    if (recepteur == NULL) {
        debug_printf("blll-hub: %u reconstitutions en cours, fragment jeté\n",
            (unsigned)BLLL_HUB_NOEUDS);
        return;
    }
    if (schc_recepteur_fragment(recepteur, octets, longueur, &trame,
            &trame_longueur) == SCHC_RECU_COMPLET) {
        trame_montante_recue(deveui, trame, trame_longueur);
    }
}

void blll_hub_maintenance_timer(uint16_t seconds)
{
    unsigned i;

    for (i = 0; i < BLLL_HUB_NOEUDS; i++) {
        schc_recepteur_minuterie(&Reconstitutions[i].recepteur, seconds);
    }
    /* Les entrées périmées, décomptées comme celles de la FDT (bvlc.c) */
    i = 0;
    while (i < Noeuds_Nombre) {
        if (Noeuds[i].reste > seconds) {
            Noeuds[i].reste -= seconds;
            i++;
        } else {
            retirer_perimee(i);
        }
    }
}

uint16_t blll_hub_receive(BACNET_ADDRESS *src, uint8_t *pdu,
    uint16_t max_pdu, unsigned timeout)
{
    if (!Recue_Pleine) {
        blll_hub_acces_task(timeout);
    }
    if (!Recue_Pleine || src == NULL || pdu == NULL) {
        return 0;
    }
    Recue_Pleine = false;
    if (Recue_Longueur > max_pdu) {
        debug_printf("blll-hub: NPDU de %u octets, plus que le tampon de "
                     "%u, jeté\n",
            (unsigned)Recue_Longueur, (unsigned)max_pdu);
        return 0;
    }
    memcpy(pdu, Recue_Npdu, Recue_Longueur);
    /* L'auteur, sur le réseau local (net 0), comme côté nœud */
    adresse_depuis_vmac(src, Recue_Vmac);
    return Recue_Longueur;
}

void blll_hub_get_broadcast_address(BACNET_ADDRESS *dest)
{
    /* Comme le nœud : VMAC FFFFFF, diffusion globale */
    if (dest) {
        adresse_depuis_vmac(dest, 0xFFFFFFUL);
        dest->net = BACNET_BROADCAST_NETWORK;
    }
}

void blll_hub_get_my_address(BACNET_ADDRESS *my_address)
{
    if (my_address) {
        adresse_depuis_vmac(my_address, ma_vmac());
    }
}

unsigned blll_hub_vmac_count(void)
{
    return Noeuds_Nombre;
}

bool blll_hub_vmac_entry_by_index(unsigned index, BACNET_VMAC_ENTRY *entry)
{
    if (index >= Noeuds_Nombre || entry == NULL) {
        return false;
    }
    entry->virtual_mac_address.len = BLLL_VMAC_TAILLE;
    entry->virtual_mac_address.adr[0] = (uint8_t)(Noeuds[index].vmac >> 16);
    entry->virtual_mac_address.adr[1] = (uint8_t)(Noeuds[index].vmac >> 8);
    entry->virtual_mac_address.adr[2] = (uint8_t)Noeuds[index].vmac;
    entry->native_mac_address_len = BLLL_DEVEUI_TAILLE;
    memcpy(entry->native_mac_address, Noeuds[index].deveui, BLLL_DEVEUI_TAILLE);
    return true;
}
