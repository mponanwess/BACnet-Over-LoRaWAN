/**
 * @file
 * @brief Fonction de hub de la BLLL : le relais central, sans adresse
 * BACnet, comme la fonction de hub de BACnet/SC (AB.5.3). Compilée dans le
 * client seulement (bibliothèque blll-hub), jamais dans le nœud.
 *
 * Le client est le membre local du hub. Le hub apprend VMAC <-> DevEUI sur
 * chaque uplink, et oublie un nœud resté T + 30 s sans trame (hub.c) ; il
 * remet au client ce qui lui est destiné, et envoie ses messages en
 * downlink : adressé vers un DevEUI, ou multicast.
 *
 * Étoile stricte : le hub ne relaie rien d'un nœud vers un autre. Un
 * uplink ne produit jamais de downlink, et la diffusion d'un nœud n'atteint
 * que le client. C'est un écart avec la diffusion locale de BACnet (3.2,
 * 6.3), que le hub de BACnet/SC et le BBMD relaient (AB.5.3.3, U.4.4) :
 * les nœuds ne font que répondre (L.4.3 à L.4.5), et chaque downlink coûte
 * cher.
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#ifndef HUB_H
#define HUB_H

#include <stdbool.h>
#include <stdint.h>

#include "bacnet/bacdef.h"
#include "bacnet/npdu.h"

#include "blll.h"

/* Nœuds que la table peut tenir, dans un tableau fixe comme les connexions
   du hub de BACnet/SC (bsc-conf.h:67-68, bsc-hub-function.c:68) */
#ifndef BLLL_HUB_NOEUDS
#define BLLL_HUB_NOEUDS 32U
#endif

/* Interface A, vers bacnet-stack : les mêmes fonctions que blll_*. Les
   datalink_* de bacnet-stack (BACDL_CUSTOM) les appellent. */
bool blll_hub_init(const char *ifname);
int blll_hub_send_pdu(BACNET_ADDRESS *dest, BACNET_NPDU_DATA *npdu_data,
    uint8_t *pdu, unsigned pdu_len);
uint16_t blll_hub_receive(BACNET_ADDRESS *src, uint8_t *pdu,
    uint16_t max_pdu, unsigned timeout);
void blll_hub_get_broadcast_address(BACNET_ADDRESS *dest);
void blll_hub_get_my_address(BACNET_ADDRESS *my_address);

/**
 * @brief Tâche d'une seconde, comme blll_maintenance_timer côté nœud :
 * l'Inactivity Timer des uplinks fragmentés en cours de reconstitution, et
 * le retrait des nœuds restés T + 30 s sans trame.
 * @param seconds secondes écoulées depuis l'appel précédent
 */
void blll_hub_maintenance_timer(uint16_t seconds);

/**
 * @brief Nombre d'entrées de la table des VMAC du hub, comme
 * blll_vmac_count côté nœud : une par nœud connu.
 */
unsigned blll_hub_vmac_count(void);

/**
 * @brief Donne une entrée de la table des VMAC du hub, pour la
 * Virtual_MAC_Address_Table du Network Port de la BLLL (12.56) : la VMAC
 * sur 3 octets, puis le DevEUI sur 8 octets, poids fort en premier.
 * @param index de 0 à blll_hub_vmac_count() - 1
 * @param entry [out] l'entrée ; son champ next n'est pas touché
 * @return false si l'entrée n'existe pas ; entry n'est alors pas touchée
 */
bool blll_hub_vmac_entry_by_index(unsigned index, BACNET_VMAC_ENTRY *entry);

/**
 * @brief Rappel de l'application quand le hub apprend un nœud : premier
 * uplink accepté d'une VMAC, nouveau DevEUI pour une VMAC, ou retour d'un
 * nœud retiré. Le routeur s'en sert pour donner l'heure au nœud (16.7),
 * si sa liste de destinataires le couvre (vide par défaut). Il est appelé
 * pendant la réception : il note la VMAC, et l'application envoie ensuite.
 * @param vmac la VMAC apprise
 */
typedef void (*blll_hub_appris_t)(uint32_t vmac);

/**
 * @brief Enregistre le rappel, ou NULL pour aucun (par défaut).
 */
void blll_hub_appris_set(blll_hub_appris_t rappel);

/* Interface B, vers l'accès côté serveur : fournie par l'application (son
   serveur LoRaWAN, par exemple par MQTT), appelée par le hub. */
bool blll_hub_acces_init(void);
/* Fait tourner l'accès pendant au plus timeout millisecondes */
void blll_hub_acces_task(unsigned timeout);
/* Downlink adressé au nœud de ce DevEUI, poids fort en premier */
bool blll_hub_acces_send(const uint8_t deveui[BLLL_DEVEUI_TAILLE],
    uint8_t fport, const uint8_t *octets, uint16_t longueur);
/* Downlink multicast, vers le groupe de tous les nœuds */
bool blll_hub_acces_send_groupe(
    uint8_t fport, const uint8_t *octets, uint16_t longueur);
/* Taille maximale d'un downlink, en octets */
uint16_t blll_hub_acces_max_downlink(void);

/* Interface B, dans l'autre sens : fournie par le hub, appelée par l'accès
   pour chaque uplink reçu, pendant blll_hub_acces_task. La trame est lue
   tout de suite, et le NPDU copié s'il est pour le client : l'accès peut
   réutiliser son tampon au retour. */
void blll_hub_receive_uplink(const uint8_t deveui[BLLL_DEVEUI_TAILLE],
    uint8_t fport, const uint8_t *octets, uint16_t longueur);

#endif
