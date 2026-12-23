/**
 * @file
 * @brief Le planning de la sortie : le Schedule 1 (12.24), qui écrit la
 * Present_Value du Binary Output 1 selon un Weekly_Schedule et des jours
 * particuliers (Exception_Schedule).
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#ifndef PLANNING_H
#define PLANNING_H

#include <stdbool.h>

#include "bacnet/rp.h"
#include "bacnet/wp.h"

/* L'instance du Schedule */
#define PLANNING_INSTANCE 1U

/**
 * @brief Crée le Schedule, après la sortie (sortie_init) et le Calendar
 * (calendrier_init) : le planning de démonstration (planning.c),
 * Schedule_Default INACTIVE, Priority_For_Writing 16.
 * @return false si l'objet n'a pas pu être créé
 */
bool planning_init(void);

/**
 * @brief Recalcule la Present_Value sur l'heure du Device et l'écrit dans
 * la sortie quand elle change. À appeler chaque seconde.
 */
void planning_tache(void);

/**
 * @brief Lit une propriété du Schedule, pour Device_Read_Property.
 * @return la longueur encodée, ou BACNET_STATUS_ERROR / ABORT
 */
int planning_lire(BACNET_READ_PROPERTY_DATA *rpdata);

/**
 * @brief Écrit une propriété du Schedule, pour Device_Write_Property.
 * @return true si l'écriture a réussi ; sinon la raison est dans wp_data
 */
bool planning_ecrire(BACNET_WRITE_PROPERTY_DATA *wp_data);

#endif
