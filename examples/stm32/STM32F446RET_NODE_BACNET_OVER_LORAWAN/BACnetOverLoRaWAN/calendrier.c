/**
 * @file
 * @brief Le Calendar 1 (12.9, p. 212-214) : une liste de dates, que
 * l'Exception_Schedule du planning peut désigner (planning.c). Avec lui,
 * le nœud a le Calendar que demande le profil SCHED-I-B (K.3.2, p. 1099).
 *
 * L'objet est celui de bacnet-stack (calendar.c). La Present_Value est
 * calculée à chaque lecture, sur l'heure du Device : TRUE si la date du
 * jour correspond à une entrée de Date_List. La comparaison des dates est
 * celle de calendar_entry.c, copie corrigée de celle de bacnet-stack.
 *
 * Date_List s'écrit (WriteProperty, toute la liste) ; 12.9.6 demande alors
 * toutes les formes de BACnetCalendarEntry. Vérifié ici avant de passer
 * l'écriture à calendar.c :
 * - chaque entrée a une forme permise (calendrier_entree_valide), sinon
 *   VALUE_OUT_OF_RANGE ;
 * - au plus CALENDRIER_DATES_MAX entrées, sinon NO_SPACE_TO_WRITE_PROPERTY
 *   (calendar.c n'a pas de limite) ;
 * - un NULL réussit sans rien changer (15.9.2, p. 753).
 * Le nom et la description sont fixés à la compilation. La liste est en
 * RAM ; au démarrage, elle reçoit celle du planning de démonstration : les
 * jours fériés à date fixe en France, de toute année (Feries).
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <stdbool.h>
#include <stdint.h>

#include "bacnet/bacdcode.h"
#include "bacnet/bacenum.h"
#include "bacnet/calendar_entry.h"
#include "bacnet/datetime.h"
#include "bacnet/proplist.h"
#include "bacnet/basic/object/bo.h"
#include "bacnet/basic/object/calendar.h"
#include "bacnet/basic/sys/days.h"

#include "calendrier.h"
#include "sortie.h"

#ifndef CALENDRIER_NOM
#define CALENDRIER_NOM "CALENDRIER-1"
#endif
#ifndef CALENDRIER_DESCRIPTION
#define CALENDRIER_DESCRIPTION "Jours fériés à date fixe en France"
#endif
/* Le nombre d'entrées gardées dans Date_List */
#ifndef CALENDRIER_DATES_MAX
#define CALENDRIER_DATES_MAX 16U
#endif

#define JOKER 0xFFU
#define ANNEE_JOKER (BACNET_DATE_YEAR_EPOCH + JOKER)

/* Les jours fériés à date fixe en France, {mois, jour} : jour de l'an,
   fête du Travail, 8 mai 1945, fête nationale, Assomption, Toussaint,
   armistice de 1918, Noël. Les fêtes mobiles (Pâques, Ascension,
   Pentecôte) changent de date chaque année. */
static const uint8_t Feries[][2] = { { 1U, 1U }, { 5U, 1U }, { 5U, 8U },
    { 7U, 14U }, { 8U, 15U }, { 11U, 1U }, { 11U, 11U }, { 12U, 25U } };

bool calendrier_init(void)
{
    BACNET_CHARACTER_STRING nom_sortie;
    BACNET_CALENDAR_ENTRY entree = { 0 };
    unsigned i;

    /* Deux noms différents dans le Device (12.1.1.2) */
    if (Binary_Output_Object_Name(SORTIE_INSTANCE, &nom_sortie) &&
        characterstring_ansi_same(&nom_sortie, CALENDRIER_NOM)) {
        return false;
    }
    Calendar_Init();
    if (Calendar_Create(CALENDRIER_INSTANCE) != CALENDRIER_INSTANCE ||
        !Calendar_Name_Set(CALENDRIER_INSTANCE, CALENDRIER_NOM) ||
        !Calendar_Description_Set(
            CALENDRIER_INSTANCE, CALENDRIER_DESCRIPTION)) {
        return false;
    }
    /* calendar.c refuse d'écrire Date_List tant que ce n'est pas permis */
    Calendar_Write_Enable(CALENDRIER_INSTANCE);
    /* Une date par jour férié, toute année et tout jour de la semaine
       (20.2.12, p. 846) ; calendar.c en garde une copie */
    entree.tag = BACNET_CALENDAR_DATE;
    entree.type.Date.year = ANNEE_JOKER;
    entree.type.Date.wday = JOKER;
    for (i = 0; i < sizeof(Feries) / sizeof(Feries[0]); i++) {
        entree.type.Date.month = Feries[i][0];
        entree.type.Date.day = Feries[i][1];
        if (!Calendar_Date_List_Add(CALENDRIER_INSTANCE, &entree)) {
            return false;
        }
    }
    return true;
}

int calendrier_lire(BACNET_READ_PROPERTY_DATA *rpdata)
{
    const int32_t *requises;
    const int32_t *optionnelles;
    const int32_t *proprietaires;

    if (rpdata->object_property == PROP_PROPERTY_LIST) {
        /* Encodée pour chaque objet, comme pour la sortie */
        Calendar_Property_Lists(&requises, &optionnelles, &proprietaires);
        return property_list_encode(
            rpdata, requises, optionnelles, proprietaires);
    }
    return Calendar_Read_Property(rpdata);
}

static bool octet_dans(uint8_t valeur, uint8_t min, uint8_t max)
{
    return valeur == JOKER || (valeur >= min && valeur <= max);
}

/* Un motif de date (20.2.12, p. 846-847) : mois 1 à 14, jour 1 à 34, jour
   de la semaine 1 à 7, chacun ou X'FF' ; l'année, tout octet */
static bool motif_valide(const BACNET_DATE *date)
{
    return octet_dans(date->month, 1U, 14U) && octet_dans(date->day, 1U, 34U) &&
        octet_dans(date->wday, 1U, 7U);
}

/* Une borne de BACnetDateRange : non précisée (les 4 octets X'FF') ou une
   date précise (12.1, p. 163). Le jour de la semaine n'entre pas dans la
   comparaison : il peut rester non précisé. */
static bool borne_valide(const BACNET_DATE *date)
{
    if (date->year == ANNEE_JOKER && date->month == JOKER &&
        date->day == JOKER && date->wday == JOKER) {
        return true;
    }
    return date->year != ANNEE_JOKER && date->month >= 1U &&
        date->month <= 12U && date->day >= 1U &&
        date->day <= days_per_month(date->year, date->month) &&
        octet_dans(date->wday, 1U, 7U);
}

bool calendrier_entree_valide(const BACNET_CALENDAR_ENTRY *entree)
{
    switch (entree->tag) {
        case BACNET_CALENDAR_DATE:
            return motif_valide(&entree->type.Date);
        case BACNET_CALENDAR_DATE_RANGE:
            return borne_valide(&entree->type.DateRange.startdate) &&
                borne_valide(&entree->type.DateRange.enddate);
        case BACNET_CALENDAR_WEEK_N_DAY:
            /* Mois 1 à 14, semaine 1 à 9, jour 1 à 7 (21, p. 950) */
            return octet_dans(entree->type.WeekNDay.month, 1U, 14U) &&
                octet_dans(entree->type.WeekNDay.weekofmonth, 1U, 9U) &&
                octet_dans(entree->type.WeekNDay.dayofweek, 1U, 7U);
        default:
            return false;
    }
}

/* La Date_List reçue : la première erreur de forme ou de place ; un
   codage invalide est laissé à calendar.c */
static void verifier_dates(BACNET_WRITE_PROPERTY_DATA *wp_data,
    BACNET_ERROR_CLASS *classe, BACNET_ERROR_CODE *erreur)
{
    BACNET_CALENDAR_ENTRY entree = { 0 };
    unsigned nombre = 0;
    int position = 0;
    int len;

    while (position < wp_data->application_data_len) {
        len = bacnet_calendar_entry_decode(
            &wp_data->application_data[position],
            (uint32_t)(wp_data->application_data_len - position), &entree);
        if (len <= 0) {
            return;
        }
        if (!calendrier_entree_valide(&entree)) {
            *classe = ERROR_CLASS_PROPERTY;
            *erreur = ERROR_CODE_VALUE_OUT_OF_RANGE;
            return;
        }
        if (++nombre > CALENDRIER_DATES_MAX) {
            /* 15.9.1.3, p. 753 */
            *classe = ERROR_CLASS_RESOURCES;
            *erreur = ERROR_CODE_NO_SPACE_TO_WRITE_PROPERTY;
            return;
        }
        position += len;
    }
}

bool calendrier_ecrire(BACNET_WRITE_PROPERTY_DATA *wp_data)
{
    BACNET_ERROR_CLASS classe = ERROR_CLASS_PROPERTY;
    BACNET_ERROR_CODE erreur = ERROR_CODE_SUCCESS;
    int len;

    if (wp_data->object_property != PROP_DATE_LIST) {
        /* Present_Value est calculée ; le nom et la description sont
           fixés à la compilation */
        wp_data->error_class = ERROR_CLASS_PROPERTY;
        wp_data->error_code = ERROR_CODE_WRITE_ACCESS_DENIED;
        return false;
    }
    /* NULL dans une propriété non commandable qui ne l'accepte pas :
       l'écriture réussit sans rien changer (15.9.2, p. 753) */
    len = bacnet_null_application_decode(
        wp_data->application_data, (uint32_t)wp_data->application_data_len);
    if (len > 0 && len == wp_data->application_data_len) {
        return true;
    }
    verifier_dates(wp_data, &classe, &erreur);
    if (erreur != ERROR_CODE_SUCCESS) {
        wp_data->error_class = classe;
        wp_data->error_code = erreur;
        return false;
    }
    return Calendar_Write_Property(wp_data);
}
