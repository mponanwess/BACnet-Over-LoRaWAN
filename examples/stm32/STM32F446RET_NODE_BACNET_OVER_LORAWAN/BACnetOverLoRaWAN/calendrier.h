/**
 * @file
 * @brief Le Calendar 1 du nœud (12.9), que l'Exception_Schedule du planning
 * peut désigner (planning.c).
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#ifndef CALENDRIER_H
#define CALENDRIER_H

#include <stdbool.h>

#include "bacnet/calendar_entry.h"
#include "bacnet/rp.h"
#include "bacnet/wp.h"

#define CALENDRIER_INSTANCE 1U

/* Crée le Calendar 1, Date_List = les jours fériés à date fixe (planning de
   démonstration) ; false s'il ne peut pas être créé */
bool calendrier_init(void);
/* Lecture et écriture d'une propriété du Calendar, pour device.c */
int calendrier_lire(BACNET_READ_PROPERTY_DATA *rpdata);
bool calendrier_ecrire(BACNET_WRITE_PROPERTY_DATA *wp_data);
/* Une BACnetCalendarEntry de forme permise (20.2.12, 21, 12.1), pour
   Date_List et pour l'Exception_Schedule */
bool calendrier_entree_valide(const BACNET_CALENDAR_ENTRY *entree);

#endif
