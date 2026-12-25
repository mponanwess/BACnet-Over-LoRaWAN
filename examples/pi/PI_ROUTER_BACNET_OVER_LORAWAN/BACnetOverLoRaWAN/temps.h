/**
 * @file
 * @brief L'heure donnée par le routeur aux nœuds du réseau BLLL
 * (TimeSynchronization, 16.7) et les propriétés de temps de son Device
 * (12.11). Voir temps.c.
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#ifndef ROUTEUR_TEMPS_H
#define ROUTEUR_TEMPS_H

#include <stdbool.h>
#include <stdint.h>

#include "bacnet/bacenum.h"
#include "bacnet/rp.h"
#include "bacnet/wp.h"

/* Les propriétés optionnelles du Device que temps.c porte, terminées par
   -1 : Local_Time, Local_Date et les cinq de la synchronisation */
extern const int32_t Temps_Proprietes[];

/**
 * @brief Valeurs par défaut : liste des destinataires vide, rien n'est
 * envoyé (avec ROUTEUR_HEURE : diffusion sur le réseau BLLL) ; chaque jour
 * à 03:30. À appeler après ports_init.
 * @param reseau_blll le numéro du réseau BLLL
 */
void temps_init(uint16_t reseau_blll);

/**
 * @brief Nouveau numéro du réseau BLLL (ACTIVATE_CHANGES) : les
 * destinataires de l'ancien réseau passent au nouveau.
 */
void temps_reseau_blll_set(uint16_t reseau_blll);

/**
 * @brief Rappel du hub (blll_hub_appris_set) : le nœud recevra l'heure au
 * prochain temps_tache, s'il est dans la liste des destinataires.
 */
void temps_noeud_appris(uint32_t vmac);

/**
 * @brief À chaque tour de boucle : l'heure aux nœuds appris, puis l'envoi
 * périodique à l'échéance.
 */
void temps_tache(void);

/**
 * @brief Lit une des Temps_Proprietes du Device.
 * @return la longueur encodée, ou BACNET_STATUS_ERROR / ABORT avec la
 * raison dans rpdata
 */
int temps_read_property(BACNET_READ_PROPERTY_DATA *rpdata);

/**
 * @brief Écrit une des Temps_Proprietes du Device ; Local_Time et
 * Local_Date sont en lecture seule.
 * @return true si l'écriture réussit ; sinon la raison est dans wp_data
 */
bool temps_write_property(BACNET_WRITE_PROPERTY_DATA *wp_data);

#endif
