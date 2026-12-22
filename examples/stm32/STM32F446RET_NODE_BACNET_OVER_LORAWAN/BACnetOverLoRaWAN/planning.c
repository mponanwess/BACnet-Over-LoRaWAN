/**
 * @file
 * @brief Le planning de la sortie : le Schedule 1 (12.24, p. 308-313), qui
 * écrit la Present_Value du Binary Output 1 (sortie.c).
 *
 * Profil SCHED-WS-I-B (K.3.8, p. 1102) : un Weekly_Schedule sans
 * Exception_Schedule, au moins 6 entrées par jour, des valeurs
 * BACnetBinaryPV, Priority_For_Writing modifiable, et l'heure du Device
 * (DM-TS-B, NOEUD_HEURE). La Present_Value est recalculée chaque seconde
 * sur l'heure du Device (12.24.4 : à 00:00, au redémarrage, après une
 * écriture et quand l'heure change) et écrite dans la sortie quand elle
 * change.
 *
 * L'objet est celui de bacnet-stack (schedule.c), compilé sans
 * Exception_Schedule (BACNET_EXCEPTION_SCHEDULE_SIZE=0). Trois écarts de
 * schedule.c à la 135-2020 sont corrigés ici, avant de lui passer
 * l'écriture :
 * - Priority_For_Writing ne s'écrit pas (WRITE_ACCESS_DENIED) et n'a pas
 *   de fonction de réglage : elle est gardée ici, lue ici et appliquée à
 *   chaque écriture de la sortie (ecrire_membre) ;
 * - une heure en double dans un jour du Weekly_Schedule est acceptée ;
 *   12.24.7 (p. 310) demande DUPLICATE_ENTRY ;
 * - Reliability vaut toujours NO_FAULT_DETECTED, même quand les valeurs
 *   n'ont pas toutes le même type (12.24.13, p. 312) : ici, seules des
 *   valeurs BACnetBinaryPV ou NULL sont acceptées (DATATYPE_NOT_SUPPORTED,
 *   12.24.7 et 12.24.9), toutes écrivables dans la sortie.
 * Les vérifications sont faites sur toute la valeur reçue, avant toute
 * modification : schedule.c écrit les jours un à un.
 *
 * List_Of_Object_Property_References (la Present_Value du Binary Output
 * 1), le nom et la description sont fixés à la compilation : 12.24.10
 * laisse l'écriture de la liste facultative. Le planning est en RAM et
 * repart vide au redémarrage. Pas encore traité : l'écriture à l'entrée
 * dans l'Effective_Period (12.24.6), qui vaut par défaut « toujours ».
 */
#include <stdbool.h>
#include <stdint.h>

#include "bacnet/bacdcode.h"
#include "bacnet/bacenum.h"
#include "bacnet/bactimevalue.h"
#include "bacnet/dailyschedule.h"
#include "bacnet/datetime.h"
#include "bacnet/proplist.h"
#include "bacnet/basic/object/bo.h"
#include "bacnet/basic/object/device.h"
#include "bacnet/basic/object/schedule.h"
#include "bacnet/basic/sys/debug.h"

#include "planning.h"
#include "sortie.h"

#ifndef PLANNING_NOM
#define PLANNING_NOM "PLANNING-1"
#endif
#ifndef PLANNING_DESCRIPTION
#define PLANNING_DESCRIPTION "Planning hebdomadaire de la sortie"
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

bool planning_init(void)
{
    BACNET_CHARACTER_STRING nom_sortie;
    BACNET_DEVICE_OBJECT_PROPERTY_REFERENCE cible = { 0 };
    BACNET_WRITE_PROPERTY_DATA wp_data = { 0 };

    /* Deux noms différents dans le Device (12.1.1.2) */
    if (Binary_Output_Object_Name(SORTIE_INSTANCE, &nom_sortie) &&
        characterstring_ansi_same(&nom_sortie, PLANNING_NOM)) {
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
    if (!Schedule_Write_Property(&wp_data)) {
        return false;
    }
    Schedule_Write_Property_Internal_Callback_Set(ecrire_membre);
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

/* NULL écrit dans une propriété non commandable qui ne l'accepte pas :
   l'écriture réussit sans rien changer (15.9.2, p. 753) */
static bool null_seul(const BACNET_WRITE_PROPERTY_DATA *wp_data)
{
    int len = bacnet_null_application_decode(
        wp_data->application_data, (uint32_t)wp_data->application_data_len);

    return len > 0 && len == wp_data->application_data_len;
}

bool planning_ecrire(BACNET_WRITE_PROPERTY_DATA *wp_data)
{
    BACNET_PRIMITIVE_DATA_VALUE valeur = { 0 };
    BACNET_UNSIGNED_INTEGER priorite = 0;
    BACNET_ERROR_CODE erreur = ERROR_CODE_SUCCESS;
    int len;

    switch (wp_data->object_property) {
        case PROP_WEEKLY_SCHEDULE:
            erreur = verifier_semaine(wp_data->application_data,
                wp_data->application_data_len, wp_data->array_index);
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
                priorite > BACNET_MAX_PRIORITY) {
                /* Unsigned(1..16), tableau 12-28 */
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
        wp_data->error_class = ERROR_CLASS_PROPERTY;
        wp_data->error_code = erreur;
        return false;
    }
    return Schedule_Write_Property(wp_data);
}
