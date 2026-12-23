/**
 * @file
 * @brief La sortie du nœud : le Binary Output 1 (12.7) et la sortie
 * physique qu'il commande.
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#ifndef SORTIE_H
#define SORTIE_H

#include <stdbool.h>

/* L'instance du Binary Output */
#define SORTIE_INSTANCE 1U

/**
 * @brief Crée le Binary Output et met la sortie physique dans l'état de
 * Relinquish_Default.
 * @return false si l'objet n'a pas pu être créé
 */
bool sortie_init(void);

/**
 * @brief Met la sortie physique dans l'état que demandent Present_Value,
 * Polarity et Out_Of_Service. À appeler à chaque tour de boucle.
 */
void sortie_tache(void);

/**
 * @brief Fournie par la plate-forme : allume (true) ou éteint la sortie
 * physique. Par défaut, rien : le nœud Linux n'a que le log.
 */
void sortie_physique(bool marche);

#endif
