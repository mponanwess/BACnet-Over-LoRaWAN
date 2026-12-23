/**
 * @file
 * @brief La sortie du nœud : le Binary Output 1 et sa sortie physique.
 *
 * L'objet est celui de bacnet-stack (bo.c) : Present_Value commandable par
 * le tableau des priorités (19.2), Polarity et Out_Of_Service. bo.c ne
 * prévient la plate-forme qu'aux écritures de Present_Value, et pas quand
 * Polarity change ou qu'Out_Of_Service repasse à FALSE ; sortie_tache
 * recalcule donc l'état physique à chaque tour de boucle (12.7, p. 197-199) :
 * - Table 12-9 : en NORMAL, ACTIVE donne ON ; en REVERSE, ACTIVE donne OFF ;
 * - Out_Of_Service TRUE : Present_Value est découplée de la sortie physique
 *   et Polarity n'a plus d'effet ; la sortie garde son état.
 *
 * Nom, description et textes des deux états sont fixés à la compilation
 * (SORTIE_NOM, SORTIE_DESCRIPTION, SORTIE_TEXTE_ACTIF, SORTIE_TEXTE_INACTIF) :
 * le nœud n'accepte pas leur écriture, et Database_Revision reste
 * constante (device.c).
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <stdbool.h>
#include <stdint.h>

#include "bacnet/bacenum.h"
#include "bacnet/basic/object/bo.h"
#include "bacnet/basic/sys/debug.h"

#include "sortie.h"

#ifndef SORTIE_NOM
#define SORTIE_NOM "SORTIE-1"
#endif
#ifndef SORTIE_DESCRIPTION
#define SORTIE_DESCRIPTION "Sortie tout ou rien"
#endif
/* Inactive_Text et Active_Text vont ensemble (Table 12-8, note 1) */
#ifndef SORTIE_TEXTE_ACTIF
#define SORTIE_TEXTE_ACTIF "ACTIVE"
#endif
#ifndef SORTIE_TEXTE_INACTIF
#define SORTIE_TEXTE_INACTIF "INACTIVE"
#endif

/* -1 tant que la sortie physique n'a jamais été écrite */
static int Etat = -1;

/* Par défaut, pas de sortie physique : la plate-forme la remplace */
__attribute__((weak)) void sortie_physique(bool marche)
{
    (void)marche;
}

bool sortie_init(void)
{
    Binary_Output_Init();
    if (Binary_Output_Create(SORTIE_INSTANCE) != SORTIE_INSTANCE ||
        !Binary_Output_Name_Set(SORTIE_INSTANCE, SORTIE_NOM) ||
        !Binary_Output_Description_Set(SORTIE_INSTANCE, SORTIE_DESCRIPTION) ||
        !Binary_Output_Active_Text_Set(SORTIE_INSTANCE, SORTIE_TEXTE_ACTIF) ||
        !Binary_Output_Inactive_Text_Set(
            SORTIE_INSTANCE, SORTIE_TEXTE_INACTIF)) {
        return false;
    }
    /* Valeurs de bo.c à la création : Polarity NORMAL, Relinquish_Default
       INACTIVE, tableau des priorités vide, Out_Of_Service FALSE */
    sortie_tache();
    return true;
}

void sortie_tache(void)
{
    bool marche;

    if (Binary_Output_Out_Of_Service(SORTIE_INSTANCE)) {
        return;
    }
    marche = (Binary_Output_Present_Value(SORTIE_INSTANCE) == BINARY_ACTIVE) !=
        (Binary_Output_Polarity(SORTIE_INSTANCE) == POLARITY_REVERSE);
    if (Etat != (int)marche) {
        Etat = (int)marche;
        sortie_physique(marche);
        debug_printf("noeud: BO %u, sortie physique %s\n", SORTIE_INSTANCE,
            marche ? "ON" : "OFF");
    }
}
