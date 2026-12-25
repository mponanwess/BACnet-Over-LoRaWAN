/**
 * @file
 * @brief Le planning de la sortie : le Schedule 1 (12.24, p. 308-313), qui
 * écrit la Present_Value du Binary Output 1 (sortie.c).
 *
 * Profil SCHED-I-B (K.3.2, p. 1099) : un Weekly_Schedule modifiable d'au
 * moins 6 entrées par jour, un Exception_Schedule (8 jours particuliers,
 * BACNET_EXCEPTION_SCHEDULE_SIZE de schedule.h), le Calendar 1
 * (calendrier.c), des valeurs BACnetBinaryPV, Priority_For_Writing
 * modifiable, et l'heure du Device (DM-TS-B, NOEUD_HEURE). La
 * Present_Value est recalculée chaque seconde sur l'heure du Device
 * (12.24.4 : à 00:00, au redémarrage, après une écriture et quand l'heure
 * change) et écrite dans la sortie quand elle change. Un jour particulier
 * en vigueur l'emporte sur la semaine : celui de plus haute EventPriority,
 * à égalité celui de plus petit index (12.24.8, p. 310-311).
 *
 * L'objet est celui de bacnet-stack (schedule.c). Une période de jour
 * particulier est une BACnetCalendarEntry, comparée par calendar_entry.c
 * (copie corrigée), ou une référence à un Calendar, dont schedule.c lit la
 * Present_Value par Device_Read_Property. Écarts de schedule.c à la
 * 135-2020 corrigés ici, avant de lui passer l'écriture :
 * - Priority_For_Writing ne s'écrit pas (WRITE_ACCESS_DENIED) et n'a pas
 *   de fonction de réglage : elle est gardée ici, lue ici et appliquée à
 *   chaque écriture de la sortie (ecrire_membre) ;
 * - une heure en double dans un jour du Weekly_Schedule ou dans un jour
 *   particulier est acceptée ; 12.24.7 (p. 310) et 12.24.8 (p. 311)
 *   demandent DUPLICATE_ENTRY ;
 * - Reliability vaut toujours NO_FAULT_DETECTED, même quand les valeurs
 *   n'ont pas toutes le même type (12.24.13, p. 312) : ici, seules des
 *   valeurs BACnetBinaryPV ou NULL sont acceptées (DATATYPE_NOT_SUPPORTED,
 *   12.24.7 à 12.24.9), toutes écrivables dans la sortie ;
 * - un jour particulier ajouté en agrandissant le tableau (index 0) a une
 *   EventPriority 0 et une date à zéro, hors de leurs plages ; 12.24.8 ne
 *   demande qu'une liste vide : il reçoit ici toute date (X'FF') et la
 *   priorité 16, sans effet tant que sa liste est vide.
 * Les vérifications sont faites sur toute la valeur reçue, avant toute
 * modification : schedule.c écrit les éléments un à un. Les formes de
 * dates sont celles de calendrier_entree_valide (VALUE_OUT_OF_RANGE).
 *
 * List_Of_Object_Property_References (la Present_Value du Binary Output
 * 1), le nom et la description sont fixés à la compilation : 12.24.10
 * laisse l'écriture de la liste facultative. Le planning est en RAM ; au
 * démarrage, il reçoit un planning de démonstration : du lundi au
 * vendredi, ACTIVE de 08:00 à 18:00, et un jour particulier qui désigne le
 * Calendar 1 (les jours fériés, calendrier.c), INACTIVE dès 00:00, à la
 * priorité 16, la plus basse : un jour particulier ajouté de priorité 1 à
 * 15 l'emporte ; à 16, c'est celui-ci, d'index 1 (12.24.8).
 * Pas encore traité : l'écriture à l'entrée dans l'Effective_Period
 * (12.24.6), qui vaut par défaut « toujours ».
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <stdbool.h>
#include <stdint.h>

#include "bacnet/bacdcode.h"
#include "bacnet/bacenum.h"
#include "bacnet/bactimevalue.h"
#include "bacnet/dailyschedule.h"
#include "bacnet/datetime.h"
#include "bacnet/proplist.h"
#include "bacnet/special_event.h"
#include "bacnet/basic/object/bo.h"
#include "bacnet/basic/object/calendar.h"
#include "bacnet/basic/object/device.h"
#include "bacnet/basic/object/schedule.h"
#include "bacnet/basic/sys/debug.h"

#include "calendrier.h"
#include "planning.h"
#include "sortie.h"

#ifndef PLANNING_NOM
#define PLANNING_NOM "PLANNING-1"
#endif
#ifndef PLANNING_DESCRIPTION
#define PLANNING_DESCRIPTION "Planning de la sortie"
#endif

/* Priority_For_Writing (12.24.11), 16 par défaut comme schedule.c */
static uint8_t Priorite = BACNET_MAX_PRIORITY;

/* Écrit la Present_Value du Schedule dans la sortie, à Priority_For_Writing
   (rappel de schedule.c) */
static bool ecrire_membre(BACNET_WRITE_PROPERTY_DATA *wp_data)
{
    uint32_t valeur = 0;
    bool ok;

    wp_data->priority = Priorite;
    ok = Device_Write_Property(wp_data);
    if (bacnet_enumerated_application_decode(wp_data->application_data,
            (uint32_t)wp_data->application_data_len, &valeur) <= 0) {
        valeur = UINT32_MAX;
    }
    debug_printf("noeud: planning %u, BO %u = %s à la priorité %u%s\n",
        PLANNING_INSTANCE, wp_data->object_instance,
        valeur == BINARY_ACTIVE         ? "ACTIVE"
            : valeur == BINARY_INACTIVE ? "INACTIVE"
                                        : "NULL",
        Priorite, ok ? "" : ", refusé");
    return ok;
}

/* Une heure et une valeur BACnetBinaryPV du planning */
static BACNET_TIME_VALUE heure_valeur(uint8_t heure, BACNET_BINARY_PV valeur)
{
    BACNET_TIME_VALUE tv = { 0 };

    tv.Time.hour = heure;
    tv.Value.tag = BACNET_APPLICATION_TAG_ENUMERATED;
    tv.Value.type.Enumerated = (uint32_t)valeur;
    return tv;
}

/* Le planning de démonstration (voir en tête) ; le Calendar 1 existe déjà */
static bool planning_demonstration(void)
{
    const BACNET_TIME_VALUE ouverture = heure_valeur(8U, BINARY_ACTIVE);
    const BACNET_TIME_VALUE fermeture = heure_valeur(18U, BINARY_INACTIVE);
    BACNET_DAILY_SCHEDULE_ENTRY ferie_valeur = { 0 };
    BACNET_SPECIAL_EVENT_ENTRY ferie = { 0 };
    unsigned jour;

    /* Weekly_Schedule : index 0 à 6 de schedule.c, du lundi au dimanche */
    for (jour = 0; jour < 5U; jour++) {
        if (!Schedule_Weekly_Schedule_Time_Value_Set(
                PLANNING_INSTANCE, jour, 0, &ouverture) ||
            !Schedule_Weekly_Schedule_Time_Value_Set(
                PLANNING_INSTANCE, jour, 1, &fermeture)) {
            return false;
        }
    }
    /* schedule.c copie la liste des valeurs */
    ferie_valeur.Time_Value = heure_valeur(0U, BINARY_INACTIVE);
    ferie_valeur.next = NULL;
    ferie.periodTag = BACNET_SPECIAL_EVENT_PERIOD_CALENDAR_REFERENCE;
    ferie.period.calendarReference.type = OBJECT_CALENDAR;
    ferie.period.calendarReference.instance = CALENDRIER_INSTANCE;
    ferie.timeValues = &ferie_valeur;
    ferie.priority = BACNET_MAX_PRIORITY;
    return Schedule_Exception_Schedule_Add(PLANNING_INSTANCE, &ferie);
}

bool planning_init(void)
{
    BACNET_CHARACTER_STRING nom_sortie;
    BACNET_DEVICE_OBJECT_PROPERTY_REFERENCE cible = { 0 };
    BACNET_WRITE_PROPERTY_DATA wp_data = { 0 };

    /* Deux noms différents dans le Device (12.1.1.2) : la sortie et le
       Calendar sont créés avant */
    if ((Binary_Output_Object_Name(SORTIE_INSTANCE, &nom_sortie) &&
            characterstring_ansi_same(&nom_sortie, PLANNING_NOM)) ||
        (Calendar_Object_Name(CALENDRIER_INSTANCE, &nom_sortie) &&
            characterstring_ansi_same(&nom_sortie, PLANNING_NOM))) {
        return false;
    }
    Schedule_Init();
    if (Schedule_Create(PLANNING_INSTANCE) != PLANNING_INSTANCE ||
        !Schedule_Name_Set(PLANNING_INSTANCE, PLANNING_NOM) ||
        !Schedule_Description_Set(PLANNING_INSTANCE, PLANNING_DESCRIPTION)) {
        return false;
    }
    /* La Present_Value de la sortie, dans ce Device (sans Device
       Identifier) */
    cible.objectIdentifier.type = OBJECT_BINARY_OUTPUT;
    cible.objectIdentifier.instance = SORTIE_INSTANCE;
    cible.propertyIdentifier = PROP_PRESENT_VALUE;
    cible.arrayIndex = BACNET_ARRAY_ALL;
    cible.deviceIdentifier.type = BACNET_NO_DEV_TYPE;
    if (!Schedule_List_Of_Object_Property_References_Add(
            PLANNING_INSTANCE, &cible)) {
        return false;
    }
    /* Schedule_Default INACTIVE : le type du planning est BACnetBinaryPV
       (schedule.c n'a pas de fonction de réglage, d'où l'écriture) */
    wp_data.object_type = OBJECT_SCHEDULE;
    wp_data.object_instance = PLANNING_INSTANCE;
    wp_data.object_property = PROP_SCHEDULE_DEFAULT;
    wp_data.array_index = BACNET_ARRAY_ALL;
    wp_data.priority = BACNET_NO_PRIORITY;
    wp_data.application_data_len = encode_application_enumerated(
        wp_data.application_data, BINARY_INACTIVE);
    if (!Schedule_Write_Property(&wp_data) || !planning_demonstration()) {
        return false;
    }
    Schedule_Write_Property_Internal_Callback_Set(ecrire_membre);
    /* Pour un jour particulier qui désigne un Calendar : schedule.c lit sa
       Present_Value */
    Schedule_Read_Property_Internal_Callback_Set(Device_Read_Property);
    return true;
}

void planning_tache(void)
{
    Schedule_Timer(PLANNING_INSTANCE, 1000);
}

int planning_lire(BACNET_READ_PROPERTY_DATA *rpdata)
{
    const int32_t *requises;
    const int32_t *optionnelles;
    const int32_t *proprietaires;

    switch (rpdata->object_property) {
        case PROP_PROPERTY_LIST:
            /* Encodée pour chaque objet, comme pour la sortie */
            Schedule_Property_Lists(&requises, &optionnelles, &proprietaires);
            return property_list_encode(
                rpdata, requises, optionnelles, proprietaires);
        case PROP_PRIORITY_FOR_WRITING:
            return encode_application_unsigned(
                rpdata->application_data, Priorite);
        default:
            return Schedule_Read_Property(rpdata);
    }
}

/* Une valeur du planning : BACnetBinaryPV ou NULL */
static BACNET_ERROR_CODE verifier_valeur(
    const BACNET_PRIMITIVE_DATA_VALUE *valeur)
{
    if (valeur->tag == BACNET_APPLICATION_TAG_NULL) {
        return ERROR_CODE_SUCCESS;
    }
    if (valeur->tag != BACNET_APPLICATION_TAG_ENUMERATED) {
        return ERROR_CODE_DATATYPE_NOT_SUPPORTED;
    }
    if (valeur->type.Enumerated > BINARY_ACTIVE) {
        return ERROR_CODE_VALUE_OUT_OF_RANGE;
    }
    return ERROR_CODE_SUCCESS;
}

/* Les heures d'un jour déjà vues, et la première erreur trouvée */
struct jour {
    BACNET_TIME heures[BACNET_SCHEDULE_DAILY_TIME_VALUES_MAX];
    unsigned nombre;
    BACNET_ERROR_CODE erreur;
};

/* Rappel du décodage d'un jour, pour chaque BACnetTimeValue : false arrête
   le décodage */
static bool verifier_entree(const BACNET_TIME_VALUE *entree, void *contexte)
{
    struct jour *jour = contexte;
    unsigned i;

    /* « The time portion of each BACnetTimeValue shall contain a specific
       time » (12.24.7, p. 310) : ni joker (X'FF') ni champ hors plage
       (heure 0..23, minute 0..59, seconde 0..59, centième 0..99, 21,
       p. 881) ; schedule.c accepte les deux */
    if (entree->Time.hour > 23U || entree->Time.min > 59U ||
        entree->Time.sec > 59U || entree->Time.hundredths > 99U) {
        jour->erreur = ERROR_CODE_VALUE_OUT_OF_RANGE;
        return false;
    }
    jour->erreur = verifier_valeur(&entree->Value);
    if (jour->erreur != ERROR_CODE_SUCCESS) {
        return false;
    }
    for (i = 0; i < jour->nombre; i++) {
        if (datetime_compare_time(&jour->heures[i], &entree->Time) == 0) {
            jour->erreur = ERROR_CODE_DUPLICATE_ENTRY;
            return false;
        }
    }
    /* schedule.c n'en garde pas plus par jour */
    if (jour->nombre >= BACNET_SCHEDULE_DAILY_TIME_VALUES_MAX) {
        jour->erreur = ERROR_CODE_NO_SPACE_TO_WRITE_PROPERTY;
        return false;
    }
    jour->heures[jour->nombre++] = entree->Time;
    return true;
}

/* Le Weekly_Schedule reçu, tout le tableau ou un jour : la première erreur
   de valeur ou d'heure ; un codage invalide est laissé à schedule.c */
static BACNET_ERROR_CODE verifier_semaine(
    const uint8_t *apdu, int taille, BACNET_ARRAY_INDEX index)
{
    struct jour jour;
    unsigned numero;
    int position = 0;
    int len;

    if (index == 0) {
        return ERROR_CODE_SUCCESS;
    }
    for (numero = 0; numero < BACNET_WEEKLY_SCHEDULE_SIZE && position < taille;
         numero++) {
        jour.nombre = 0;
        jour.erreur = ERROR_CODE_SUCCESS;
        len = bacnet_dailyschedule_list_context_decode(&apdu[position],
            taille - position, 0, verifier_entree, &jour);
        if (len <= 0) {
            return jour.erreur;
        }
        position += len;
        if (index != BACNET_ARRAY_ALL) {
            break;
        }
    }
    return ERROR_CODE_SUCCESS;
}

/* L'Exception_Schedule reçu, tout le tableau, un élément ou la taille : la
   première erreur de valeur, d'heure, de forme de date ou de référence, ou
   plus d'éléments que le nœud n'en garde ; un codage invalide et une
   EventPriority hors de 1..16 sont laissés à schedule.c (special_event.c,
   VALUE_OUT_OF_RANGE pour la seconde) */
static BACNET_ERROR_CODE verifier_exceptions(
    const uint8_t *apdu, int taille, BACNET_ARRAY_INDEX index)
{
    BACNET_SPECIAL_EVENT_ENTRY evenement = { 0 };
    BACNET_OBJECT_TYPE type = OBJECT_NONE;
    BACNET_UNSIGNED_INTEGER nombre = 0;
    uint32_t instance = 0;
    struct jour jour;
    unsigned numero;
    int position = 0;
    int len;

    /* Plus de BACNET_EXCEPTION_SCHEDULE_SIZE éléments : « There is not
       enough space to store the new value » (15.9.1.3, p. 753), et non le
       VALUE_OUT_OF_RANGE de schedule.c */
    if (index == 0) {
        if (bacnet_unsigned_application_decode(
                apdu, (uint32_t)taille, &nombre) > 0 &&
            nombre > BACNET_EXCEPTION_SCHEDULE_SIZE) {
            return ERROR_CODE_NO_SPACE_TO_WRITE_PROPERTY;
        }
        return ERROR_CODE_SUCCESS;
    }
    for (numero = 0;
         numero < BACNET_EXCEPTION_SCHEDULE_SIZE && position < taille;
         numero++) {
        jour.nombre = 0;
        jour.erreur = ERROR_CODE_SUCCESS;
        /* Une référence ne désigne qu'un Calendar (12.24.8) : pour un autre
           objet, special_event.c rendrait INVALID_DATA_ENCODING, que h_wp.c
           change en Reject */
        if (bacnet_object_id_context_decode(&apdu[position],
                (uint32_t)(taille - position), 1, &type, &instance) > 0 &&
            type != OBJECT_CALENDAR) {
            return ERROR_CODE_VALUE_OUT_OF_RANGE;
        }
        len = bacnet_special_event_entry_decode(&apdu[position],
            taille - position, &evenement, verifier_entree, &jour);
        if (len <= 0) {
            return jour.erreur;
        }
        if (evenement.periodTag == BACNET_SPECIAL_EVENT_PERIOD_CALENDAR_ENTRY &&
            !calendrier_entree_valide(&evenement.period.calendarEntry)) {
            return ERROR_CODE_VALUE_OUT_OF_RANGE;
        }
        position += len;
        if (index != BACNET_ARRAY_ALL) {
            break;
        }
    }
    if (index == BACNET_ARRAY_ALL && position < taille) {
        return ERROR_CODE_NO_SPACE_TO_WRITE_PROPERTY;
    }
    return ERROR_CODE_SUCCESS;
}

/* Les jours particuliers ajoutés en agrandissant le tableau, à partir de
   l'index premier (0 pour le premier) : toute date, priorité 16, liste
   vide, à la place des zéros de schedule.c */
static void completer_exceptions(uint32_t instance, unsigned premier)
{
    BACNET_SPECIAL_EVENT_ENTRY vide = { 0 };
    unsigned nombre = Schedule_Exception_Schedule_Count(instance);
    unsigned i;

    vide.periodTag = BACNET_SPECIAL_EVENT_PERIOD_CALENDAR_ENTRY;
    vide.period.calendarEntry.tag = BACNET_CALENDAR_DATE;
    datetime_date_wildcard_set(&vide.period.calendarEntry.type.Date);
    vide.timeValues = NULL;
    vide.priority = BACNET_MAX_PRIORITY;
    for (i = premier; i < nombre; i++) {
        (void)Schedule_Exception_Schedule_Set(instance, i, &vide);
    }
}

/* NULL écrit dans une propriété non commandable qui ne l'accepte pas :
   l'écriture réussit sans rien changer (15.9.2, p. 753) */
static bool null_seul(const BACNET_WRITE_PROPERTY_DATA *wp_data)
{
    int len = bacnet_null_application_decode(
        wp_data->application_data, (uint32_t)wp_data->application_data_len);

    return len > 0 && len == wp_data->application_data_len;
}

/* Un NULL à un index au-delà du tableau n'est pas sans effet : c'est une
   autre erreur (« if no other error conditions exist », 15.9.2, p. 753 ;
   INVALID_ARRAY_INDEX, 15.9.1.3) */
static bool null_dans_tableau(
    BACNET_WRITE_PROPERTY_DATA *wp_data, BACNET_ARRAY_INDEX taille)
{
    if (wp_data->array_index != BACNET_ARRAY_ALL &&
        wp_data->array_index > taille) {
        wp_data->error_class = ERROR_CLASS_PROPERTY;
        wp_data->error_code = ERROR_CODE_INVALID_ARRAY_INDEX;
        return false;
    }
    return true;
}

bool planning_ecrire(BACNET_WRITE_PROPERTY_DATA *wp_data)
{
    BACNET_PRIMITIVE_DATA_VALUE valeur = { 0 };
    BACNET_UNSIGNED_INTEGER priorite = 0;
    BACNET_ERROR_CODE erreur = ERROR_CODE_SUCCESS;
    int len;

    switch (wp_data->object_property) {
        case PROP_WEEKLY_SCHEDULE:
            if (null_seul(wp_data)) {
                return null_dans_tableau(wp_data, BACNET_WEEKLY_SCHEDULE_SIZE);
            }
            erreur = verifier_semaine(wp_data->application_data,
                wp_data->application_data_len, wp_data->array_index);
            break;
        case PROP_EXCEPTION_SCHEDULE:
            if (null_seul(wp_data)) {
                return null_dans_tableau(wp_data,
                    Schedule_Exception_Schedule_Count(wp_data->object_instance));
            }
            erreur = verifier_exceptions(wp_data->application_data,
                wp_data->application_data_len, wp_data->array_index);
            if (erreur == ERROR_CODE_SUCCESS && wp_data->array_index == 0) {
                /* La taille du tableau : les éléments ajoutés sont
                   complétés */
                len = (int)Schedule_Exception_Schedule_Count(
                    wp_data->object_instance);
                if (!Schedule_Write_Property(wp_data)) {
                    return false;
                }
                completer_exceptions(wp_data->object_instance, (unsigned)len);
                return true;
            }
            break;
        case PROP_PRESENT_VALUE:
            /* Écrivable seulement si Out_Of_Service vaut TRUE (12.24.4) :
               sinon schedule.c refuse */
            if (!Schedule_Out_Of_Service(wp_data->object_instance)) {
                break;
            }
            /* fall through */
        case PROP_SCHEDULE_DEFAULT:
            if (bacnet_primitive_value_decode(wp_data->application_data,
                    (uint32_t)wp_data->application_data_len, &valeur) > 0) {
                erreur = verifier_valeur(&valeur);
            }
            break;
        case PROP_PRIORITY_FOR_WRITING:
            if (null_seul(wp_data)) {
                return true;
            }
            len = bacnet_unsigned_application_decode(wp_data->application_data,
                (uint32_t)wp_data->application_data_len, &priorite);
            if (len <= 0) {
                erreur = len < 0 ? ERROR_CODE_INVALID_DATA_ENCODING
                                 : ERROR_CODE_INVALID_DATA_TYPE;
            } else if (priorite < BACNET_MIN_PRIORITY ||
                priorite > BACNET_MAX_PRIORITY || priorite == 6U) {
                /* Unsigned(1..16), tableau 12-28 ; la priorité 6 est
                   réservée au minimum on/off et « may not be used for other
                   purposes in any object » (19.2, p. 810) : bo.c refuserait
                   chaque écriture du planning */
                erreur = ERROR_CODE_VALUE_OUT_OF_RANGE;
            } else {
                Priorite = (uint8_t)priorite;
                return true;
            }
            break;
        case PROP_OUT_OF_SERVICE:
        case PROP_EFFECTIVE_PERIOD:
            if (null_seul(wp_data)) {
                return true;
            }
            break;
        default:
            wp_data->error_class = ERROR_CLASS_PROPERTY;
            wp_data->error_code = ERROR_CODE_WRITE_ACCESS_DENIED;
            return false;
    }
    if (erreur != ERROR_CODE_SUCCESS) {
        /* NO_SPACE_TO_WRITE_PROPERTY est de la classe RESOURCES (15.9.1.3,
           p. 753) */
        wp_data->error_class = erreur == ERROR_CODE_NO_SPACE_TO_WRITE_PROPERTY
            ? ERROR_CLASS_RESOURCES
            : ERROR_CLASS_PROPERTY;
        wp_data->error_code = erreur;
        return false;
    }
    return Schedule_Write_Property(wp_data);
}
