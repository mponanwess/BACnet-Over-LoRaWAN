/**
 * @file
 * @brief BLLL : la couche de liaison BACnet sur LoRaWAN
 * (BACnet/LoRaWAN Link Layer, nommée comme la BZLL de ZigBee, O.6).
 *
 * Bibliothèque portable : C99, sans allocation dynamique.
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#ifndef BLLL_H
#define BLLL_H

#include <stdbool.h>
#include <stdint.h>

#include "bacnet/bacaddr.h"
#include "bacnet/bacdef.h"
#include "bacnet/datetime.h"
#include "bacnet/npdu.h"

/* Règle SCHC « non compressé » : toute trame part sur ce FPort
   (RuleID = FPort, RFC 9011 §5.1 ; valeur de RFC 9011 §5.2) */
#define BLLL_FPORT_NON_COMPRESSE 22U

/* Codes de fonction : ceux de BACnet/IPv6 (tableau U-1) */
#define BLLL_FONCTION_ADRESSEE 0x01U /* U.2.2 Original-Unicast-NPDU */
#define BLLL_FONCTION_DIFFUSION 0x02U /* U.2.3 Original-Broadcast-NPDU */
#define BLLL_FONCTION_ANNONCE 0x09U /* U.2.10 Register-Foreign-Device */

/* DevEUI, l'adresse native d'un nœud : un EUI-64 (TS001 l. 1401). Un nœud
   ZigBee a lui aussi un EUI64 dans son adresse native, avec le point d'accès
   BACnet (O.6.1) */
#define BLLL_DEVEUI_TAILLE 8U

/* VMAC = instance du Device, sur 3 octets, poids fort en premier (H.7.2) */
#define BLLL_VMAC_TAILLE 3U
/* Aucun objet ne porte l'instance 4194303 (12.1.1). La VMAC d'un Device
   commence par les bits 00 (H.7.2) : FFFFFF n'est celle d'aucun nœud, et
   sert à la diffusion comme pour ZigBee (h_bzll.c:525) */
#define BLLL_VMAC_MAX 4194302UL

/* En-tête d'une diffusion : la fonction, puis la VMAC de l'auteur (U.2.3.1,
   sans le type ni la longueur) */
#define BLLL_ENTETE_DIFFUSION (1U + BLLL_VMAC_TAILLE)

/* En-tête d'un uplink adressé : la fonction, la VMAC de l'auteur, puis
   celle du destinataire (U.2.2.1, sans le type ni la longueur) */
#define BLLL_ENTETE_ADRESSEE (1U + BLLL_VMAC_TAILLE + BLLL_VMAC_TAILLE)

/* Annonce, uplink seulement : la fonction, la VMAC de l'auteur, puis sa
   durée de vie T sur 2 octets (U.2.10.1, sans le type ni la longueur) */
#define BLLL_ANNONCE_TAILLE (1U + BLLL_VMAC_TAILLE + 2U)

/* Durée de vie T annoncée, en secondes (U.2.10.1). Le nœud s'annonce après
   T/2 sans uplink. Le hub retire son entrée après T + 30 s sans trame de
   lui (U.4.5.5, mais relancée par toute trame, pas seulement l'annonce),
   et compte avec cette valeur avant sa première annonce. Avec 14400, un
   nœud muet s'annonce 12 fois par jour, 1,3 s d'antenne chacune en SF12,
   soit 16 s par jour ; la bande en permet 36 par heure (1 %, ETSI EN 300
   220-2 V3.3.1, 4.2.4 tableau 4 et 4.4.3.2). */
#ifndef BLLL_ANNONCE_TTL
#define BLLL_ANNONCE_TTL 14400U
#endif
#if (BLLL_ANNONCE_TTL < 2) || (BLLL_ANNONCE_TTL > 65535)
#error "BLLL_ANNONCE_TTL : de 2 à 65535 secondes"
#endif

/* Attente après une trame de groupe, en secondes : tous les nœuds la
   reçoivent au même instant (downlink multicast) ; leurs uplinks attendent
   un délai pseudo-aléatoire de 0 à BLLL_ATTENTE_GROUPE_MAX secondes, pour
   ne pas partir ensemble (TS001-1.0.4 l. 294-295, p. 7 : éviter la
   synchronisation des populations d'appareils). */
#ifndef BLLL_ATTENTE_GROUPE_MAX
#define BLLL_ATTENTE_GROUPE_MAX 4U
#endif
#if (BLLL_ATTENTE_GROUPE_MAX > 3600)
#error "BLLL_ATTENTE_GROUPE_MAX : de 0 à 3600 secondes"
#endif

/* En-tête de toute trame descendante, diffusée ou adressée : la fonction,
   puis la VMAC de l'auteur ; le downlink ne va qu'à un DevEUI, donc pas de
   VMAC de destination (Q5) */
#define BLLL_ENTETE_DESCENTE (1U + BLLL_VMAC_TAILLE)

/* Plus grande trame : en-tête adressé (7 octets) + NPDU de 501 octets
   (135-2020, tableau 6-1, p. 61), où tient un APDU de 480 octets
   (20.1.2.5, p. 830). Le NPCI d'un message vers ou depuis un nœud fait au
   plus 13 octets (étoile stricte, aucun réseau de transit) ; le plus long
   que permet le tableau 6-2 (p. 66) en fait 22. Réglable à la
   construction : 234 pour l'ancien plafond (NPDU de 227, APDU de 206, Q4),
   un octet sous les 228 de LonTalk (tableau 6-1). De 78 (APDU de 50,
   5.2.1.2 c) à 1504 (NPDU de 1497, tableau 6-1). */
#ifndef BLLL_TRAME_MAX
#define BLLL_TRAME_MAX 508U
#endif
#if (BLLL_TRAME_MAX < 78) || (BLLL_TRAME_MAX > 1504)
#error "BLLL_TRAME_MAX : de 78 à 1504 octets"
#endif

/* Résultat de la lecture d'une trame, descendante ou montante */
typedef enum {
    BLLL_LECTURE_OK = 0,
    /* moins de 4 octets, pas de NPDU, ou annonce de moins de 6 octets */
    BLLL_LECTURE_TROP_COURTE,
    /* plus de BLLL_TRAME_MAX octets, ou annonce de plus de 6 octets */
    BLLL_LECTURE_TROP_LONGUE,
    BLLL_LECTURE_FONCTION_INCONNUE,
    /* VMAC de l'auteur, ou du destinataire, au-delà de BLLL_VMAC_MAX */
    BLLL_LECTURE_VMAC_INVALIDE
} BLLL_LECTURE;

/**
 * @brief Écrit une trame de diffusion : fonction 02, VMAC de l'auteur,
 * puis le NPDU tel quel.
 * @param trame tampon de sortie
 * @param taille_max taille maximale de la trame, en octets
 * @param vmac VMAC de l'auteur, de 0 à BLLL_VMAC_MAX
 * @param npdu NPDU à transporter
 * @param npdu_longueur longueur du NPDU, en octets
 * @return la longueur de la trame, ou 0 si elle est refusée (VMAC invalide,
 * trame plus grande que taille_max) ; le tampon n'est alors pas touché
 */
uint16_t blll_trame_diffusion(uint8_t *trame, uint16_t taille_max,
    uint32_t vmac, const uint8_t *npdu, uint16_t npdu_longueur);

/**
 * @brief Écrit un uplink adressé : fonction 01, VMAC de l'auteur, VMAC du
 * destinataire, puis le NPDU tel quel.
 * @param trame tampon de sortie
 * @param taille_max taille maximale de la trame, en octets
 * @param vmac_source VMAC de l'auteur, de 0 à BLLL_VMAC_MAX
 * @param vmac_destination VMAC du destinataire, de 0 à BLLL_VMAC_MAX ; une
 * diffusion passe par blll_trame_diffusion
 * @param npdu NPDU à transporter
 * @param npdu_longueur longueur du NPDU, en octets
 * @return la longueur de la trame, ou 0 si elle est refusée (VMAC invalide,
 * trame plus grande que taille_max) ; le tampon n'est alors pas touché
 */
uint16_t blll_trame_adressee(uint8_t *trame, uint16_t taille_max,
    uint32_t vmac_source, uint32_t vmac_destination, const uint8_t *npdu,
    uint16_t npdu_longueur);

/**
 * @brief Écrit une annonce : fonction 09, VMAC de l'auteur, puis la durée
 * de vie T, poids fort en premier.
 * @param trame tampon de sortie
 * @param taille_max taille maximale de la trame, en octets
 * @param vmac VMAC de l'auteur, de 0 à BLLL_VMAC_MAX
 * @param ttl durée de vie T, en secondes : le nœud se réannonce avant
 * qu'elle ne s'écoule (U.2.10.1)
 * @return BLLL_ANNONCE_TAILLE, ou 0 si l'annonce est refusée (VMAC
 * invalide, trame plus grande que taille_max) ; le tampon n'est alors pas
 * touché
 */
uint16_t blll_trame_annonce(
    uint8_t *trame, uint16_t taille_max, uint32_t vmac, uint16_t ttl);

/**
 * @brief Lit une trame descendante : fonction 01 ou 02, VMAC de l'auteur,
 * puis le NPDU, qui n'est pas copié.
 * @param trame octets reçus
 * @param longueur nombre d'octets reçus
 * @param fonction [out] BLLL_FONCTION_ADRESSEE ou BLLL_FONCTION_DIFFUSION
 * @param vmac [out] VMAC de l'auteur
 * @param npdu [out] début du NPDU, dans la trame
 * @param npdu_longueur [out] longueur du NPDU, au moins 1 octet
 * @return BLLL_LECTURE_OK, ou la raison du refus ; les sorties ne sont
 * alors pas touchées
 */
BLLL_LECTURE blll_trame_lire(const uint8_t *trame, uint16_t longueur,
    uint8_t *fonction, uint32_t *vmac, const uint8_t **npdu,
    uint16_t *npdu_longueur);

/**
 * @brief Écrit un downlink adressé : fonction 01, VMAC de l'auteur, puis le
 * NPDU tel quel ; le DevEUI désigne le destinataire, donc pas de VMAC de
 * destination (Q5).
 * @param trame tampon de sortie
 * @param taille_max taille maximale de la trame, en octets
 * @param vmac VMAC de l'auteur, de 0 à BLLL_VMAC_MAX
 * @param npdu NPDU à transporter
 * @param npdu_longueur longueur du NPDU, en octets
 * @return la longueur de la trame, ou 0 si elle est refusée (VMAC invalide,
 * trame plus grande que taille_max) ; le tampon n'est alors pas touché
 */
uint16_t blll_trame_descente_adressee(uint8_t *trame, uint16_t taille_max,
    uint32_t vmac, const uint8_t *npdu, uint16_t npdu_longueur);

/**
 * @brief Lit une trame montante, pour le hub : 01 (auteur, destinataire,
 * NPDU), 02 (auteur, NPDU) ou 09 (auteur, durée T, exactement 6 octets).
 * Le NPDU n'est pas copié.
 * @param trame octets reçus
 * @param longueur nombre d'octets reçus
 * @param fonction [out] BLLL_FONCTION_ADRESSEE, _DIFFUSION ou _ANNONCE
 * @param source [out] VMAC de l'auteur
 * @param destination [out] VMAC du destinataire, écrite pour 01 seulement
 * @param npdu [out] début du NPDU, dans la trame ; NULL pour 09
 * @param npdu_longueur [out] longueur du NPDU, au moins 1 octet ; 0 pour 09
 * @return BLLL_LECTURE_OK, ou la raison du refus ; les sorties ne sont
 * alors pas touchées
 */
BLLL_LECTURE blll_trame_lire_montante(const uint8_t *trame, uint16_t longueur,
    uint8_t *fonction, uint32_t *source, uint32_t *destination,
    const uint8_t **npdu, uint16_t *npdu_longueur);

/**
 * @brief Lit la durée de vie T d'une annonce, poids fort en premier
 * (U.2.10.1).
 * @param trame une annonce que blll_trame_lire_montante a acceptée, donc de
 * BLLL_ANNONCE_TAILLE octets
 * @return T, en secondes
 */
uint16_t blll_trame_lire_ttl(const uint8_t *trame);

/* Interface A, vers bacnet-stack : les mêmes fonctions que bzll_*.
   Les datalink_* de bacnet-stack (BACDL_CUSTOM) les appellent. */
bool blll_init(const char *ifname);
int blll_send_pdu(BACNET_ADDRESS *dest, BACNET_NPDU_DATA *npdu_data,
    uint8_t *pdu, unsigned pdu_len);
uint16_t blll_receive(BACNET_ADDRESS *src, uint8_t *pdu, uint16_t max_pdu,
    unsigned timeout);
void blll_get_broadcast_address(BACNET_ADDRESS *dest);
void blll_get_my_address(BACNET_ADDRESS *my_address);

/**
 * @brief Tâche d'une seconde, comme bzll_maintenance_timer : envoie
 * l'annonce quand aucun uplink n'est parti depuis T/2 secondes.
 * @param seconds secondes écoulées depuis l'appel précédent
 */
void blll_maintenance_timer(uint16_t seconds);

/**
 * @brief Règle la durée de vie T, comme dlenv_bbmd_ttl_set. Elle compte à
 * partir du prochain uplink, et blll_init ne la remet pas.
 * @param secondes de 2 à 65535 : T/2 doit valoir au moins 1 s
 * @return false si la valeur est refusée ; T ne change pas
 */
bool blll_annonce_ttl_set(uint16_t secondes);

/**
 * @brief Nombre d'entrées de la table des VMAC, comme BZLL_VMAC_Count et
 * VMAC_Count. Un nœud ne connaît que sa propre entrée (8b) : 1, ou 0 si
 * l'accès ne donne pas le DevEUI.
 */
unsigned blll_vmac_count(void);

/**
 * @brief Donne une entrée de la table des VMAC, comme
 * BZLL_VMAC_Entry_By_Index et VMAC_Entry_By_Index : la VMAC sur 3 octets,
 * puis l'adresse native, le DevEUI sur 8 octets, poids fort en premier comme
 * on l'écrit, alors que LoRaWAN l'envoie poids faible en premier (TS001
 * l. 322-323). C'est une entrée de Virtual_MAC_Address_Table (12.56, p. 562).
 * @param index de 0 à blll_vmac_count() - 1
 * @param entry [out] l'entrée ; son champ next n'est pas touché
 * @return false si l'entrée n'existe pas ; entry n'est alors pas touchée
 */
bool blll_vmac_entry_by_index(unsigned index, BACNET_VMAC_ENTRY *entry);

/* Interface B, vers l'accès LoRaWAN : fournie par l'application (son modem
   LoRaWAN, par exemple en commandes AT), appelée par la bibliothèque. */
bool blll_acces_init(void);
/* Fait tourner l'accès pendant au plus timeout millisecondes */
void blll_acces_task(unsigned timeout);
bool blll_acces_send(uint8_t fport, const uint8_t *octets, uint16_t longueur,
    bool confirme);
bool blll_acces_joined(void);
/* true si l'accès prend une trame tout de suite : join fait, et aucune
   trame n'attend son compte rendu (TS001 3.3.6, l. 425-427). Sinon la
   bibliothèque garde la trame dans sa file d'envoi. */
bool blll_acces_pret(void);
uint16_t blll_acces_max_payload(void);
/* Le DevEUI du nœud, poids fort en premier ; false s'il n'est pas connu */
bool blll_acces_deveui(uint8_t deveui[BLLL_DEVEUI_TAILLE]);

/* Interface B, dans l'autre sens : fournie par la bibliothèque, appelée par
   l'accès pour chaque downlink reçu, pendant blll_acces_task. La trame est
   copiée : l'accès peut réutiliser son tampon au retour. */
void blll_receive_frame(uint8_t fport, const uint8_t *octets,
    uint16_t longueur);

/* L'heure du réseau LoRaWAN, demandée au réveil du nœud puis
   BLLL_HEURE_PERIODE secondes après chaque réponse, 86400 par défaut
   (DeviceTimeReq, TS001-1.0.4 §5.9, p. 41), en UTC. Avec un rappel, l'accès
   la demande avec chaque trame jusqu'à la recevoir, puis la remet à la
   bibliothèque, qui la passe à l'application. Sans rappel, rien n'est
   demandé. Pas de trame à part : la demande attend la trame suivante, au
   plus tard l'annonce. */
typedef void (*blll_heure_cb)(BACNET_DATE *date, BACNET_TIME *heure);
/* Fournie par la bibliothèque, appelée par l'application avant blll_init */
void blll_heure_set_callback(blll_heure_cb rappel);
/* Interface B, dans l'autre sens : fournies par la bibliothèque, appelées
   par l'accès. true tant que l'heure est voulue : pas encore reçue, ou
   redemandée. */
bool blll_heure_voulue(void);
void blll_receive_heure(BACNET_DATE *date, BACNET_TIME *heure);

#endif
