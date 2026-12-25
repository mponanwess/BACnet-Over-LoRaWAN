/**
 * @file
 * @brief L'objet Device du nœud, réduit à ce que le nœud appelle.
 *
 * Comme les petits portages de bacnet-stack (ports/atmega328/device.c) :
 * pas de table d'objets, seulement les fonctions appelées, et les valeurs
 * constantes écrites en dur. Le device.c de bacnet-stack tirerait toute la
 * bibliothèque d'objets (sa table par défaut, device.c:1260-1265).
 *
 * Trois objets : le Device, son Network Port (netport.c) et le Binary
 * Output de la sortie (sortie.c, bo.c de bacnet-stack). Seules cinq
 * propriétés du Binary Output s'écrivent (Device_Write_Property). Avec
 * l'heure, deux de plus : le Schedule qui la commande (planning.c,
 * schedule.c de bacnet-stack) et le Calendar que ses jours particuliers
 * peuvent désigner (calendrier.c, calendar.c de bacnet-stack), SCHED-I-B.
 * L'heure (DM-TS-B, K.5.12, p. 1107), si la plate-forme a une horloge
 * (NOEUD_HEURE) : Local_Time et Local_Date, lues sur l'horloge que
 * TimeSynchronization et l'heure du réseau règlent (main.c ; sous Linux,
 * datetime-init.c de bacnet-stack, et avant, l'horloge du système ; sur le
 * STM32, apps/noeud-stm32/horloge.c, et avant, 1990-01-01 00:00 depuis le
 * démarrage), « to the best of the device's knowledge » (12.11, p. 225).
 * ReadPropertyMultiple (h_rpm.c) lit les listes de propriétés de chaque
 * objet (Device_Objects_Property_List).
 *
 * Fichier d'origine : ports/atmega328/device.c de bacnet-stack 1.8.0
 * @author Steve Karg <skarg@users.sourceforge.net>
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2007
 * @copyright SPDX-License-Identifier: MIT
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "bacnet/bacdcode.h"
#include "bacnet/bacdef.h"
#include "bacnet/bacenum.h"
#include "bacnet/bacstr.h"
#include "bacnet/bacapp.h"
#include "bacnet/datetime.h"
#include "bacnet/basic/object/bo.h"
#include "bacnet/basic/object/device.h"
#include "bacnet/basic/object/netport.h"
#include "bacnet/basic/service/h_apdu.h"
#include "bacnet/proplist.h"
#include "bacnet/rp.h"
#include "bacnet/version.h"
#include "bacnet/wp.h"

#include "sortie.h"
#if defined(NOEUD_HEURE)
#include "bacnet/basic/object/calendar.h"
#include "bacnet/basic/object/schedule.h"
#include "calendrier.h"
#include "planning.h"
#endif

/* Valeurs choisies par le fabricant (12.11, point 5 validé) ; le modèle
   dépend de la plate-forme (NOEUD_MODELE) */
#ifndef NOEUD_MODELE
#define NOEUD_MODELE "noeud"
#endif
#define MODEL_NAME NOEUD_MODELE
#define APPLICATION_SOFTWARE_VERSION "1.0"
/* 12.11 : 10 000 ms par défaut quand la valeur n'est pas modifiable */
#define APDU_TIMEOUT_MS 10000U
/* 12.11 : 0 pour un équipement qui ne relance jamais ; sans TSM, le nœud
   n'envoie aucune requête confirmée */
#define NUMBER_OF_APDU_RETRIES 0U
/* Les objets sont fixés à la compilation : rien n'est créé, effacé ni
   renommé pendant que le nœud tourne */
#define DATABASE_REVISION 0U

/* Les 21 propriétés requises du tableau 12-13. property_list_encode
   retire elle-même de Property_List les 4 que 12.1.1 exclut. */
static const int32_t Proprietes_Requises[] = {
    PROP_OBJECT_IDENTIFIER,
    PROP_OBJECT_NAME,
    PROP_OBJECT_TYPE,
    PROP_SYSTEM_STATUS,
    PROP_VENDOR_NAME,
    PROP_VENDOR_IDENTIFIER,
    PROP_MODEL_NAME,
    PROP_FIRMWARE_REVISION,
    PROP_APPLICATION_SOFTWARE_VERSION,
    PROP_PROTOCOL_VERSION,
    PROP_PROTOCOL_REVISION,
    PROP_PROTOCOL_SERVICES_SUPPORTED,
    PROP_PROTOCOL_OBJECT_TYPES_SUPPORTED,
    PROP_OBJECT_LIST,
    PROP_MAX_APDU_LENGTH_ACCEPTED,
    PROP_SEGMENTATION_SUPPORTED,
    PROP_APDU_TIMEOUT,
    PROP_NUMBER_OF_APDU_RETRIES,
    PROP_DEVICE_ADDRESS_BINDING,
    PROP_DATABASE_REVISION,
    PROP_PROPERTY_LIST,
    -1
};

/* Optionnelles (tableau 12-13) : l'heure, pour DM-TS-B */
static const int32_t Proprietes_Optionnelles[] = {
#if defined(NOEUD_HEURE)
    PROP_LOCAL_TIME,
    PROP_LOCAL_DATE,
#endif
    -1
};

/* Les deux valeurs données au démarrage : l'instance et le nom */
static uint32_t Object_Instance_Number;
static char Object_Name[MAX_DEV_NAME_LEN + 1];

uint32_t Device_Object_Instance_Number(void)
{
    return Object_Instance_Number;
}

bool Device_Set_Object_Instance_Number(uint32_t object_id)
{
    /* Aucun objet ne porte l'instance 4194303 (12.1.1) */
    if (object_id >= BACNET_MAX_INSTANCE) {
        return false;
    }
    Object_Instance_Number = object_id;
    return true;
}

/* Le nom doit pouvoir changer pour rester unique (12.1.1.4) : il est donné
   au démarrage. Au moins un caractère, tous imprimables, et pas celui d'un
   autre objet du Device (12.1.1.2). La sortie, le planning et le
   Calendar sont créés avant. */
bool Device_Object_Name_ANSI_Init(const char *object_name)
{
    BACNET_CHARACTER_STRING nom_port;
    BACNET_CHARACTER_STRING nom_sortie;
    size_t longueur;
    size_t i;

    if (object_name == NULL) {
        return false;
    }
    longueur = strlen(object_name);
    if (longueur == 0 || longueur > MAX_DEV_NAME_LEN) {
        return false;
    }
    for (i = 0; i < longueur; i++) {
        if (object_name[i] < 0x20 || object_name[i] > 0x7E) {
            return false;
        }
    }
    if (Network_Port_Object_Name(Network_Port_Index_To_Instance(0),
            &nom_port) &&
        characterstring_ansi_same(&nom_port, object_name)) {
        return false;
    }
    if (Binary_Output_Object_Name(SORTIE_INSTANCE, &nom_sortie) &&
        characterstring_ansi_same(&nom_sortie, object_name)) {
        return false;
    }
#if defined(NOEUD_HEURE)
    if (Schedule_Object_Name(PLANNING_INSTANCE, &nom_sortie) &&
        characterstring_ansi_same(&nom_sortie, object_name)) {
        return false;
    }
    if (Calendar_Object_Name(CALENDRIER_INSTANCE, &nom_sortie) &&
        characterstring_ansi_same(&nom_sortie, object_name)) {
        return false;
    }
#endif
    memcpy(Object_Name, object_name, longueur + 1);
    return true;
}

/* Pour Who-Has : le Device, son Network Port, la sortie, le planning et
   le Calendar */
bool Device_Object_Name_Copy(BACNET_OBJECT_TYPE object_type,
    uint32_t object_instance, BACNET_CHARACTER_STRING *object_name)
{
    if (object_type == OBJECT_NETWORK_PORT) {
        return Network_Port_Object_Name(object_instance, object_name);
    }
    if (object_type == OBJECT_BINARY_OUTPUT) {
        return Binary_Output_Valid_Instance(object_instance) &&
            Binary_Output_Object_Name(object_instance, object_name);
    }
#if defined(NOEUD_HEURE)
    if (object_type == OBJECT_SCHEDULE) {
        return Schedule_Valid_Instance(object_instance) &&
            Schedule_Object_Name(object_instance, object_name);
    }
    if (object_type == OBJECT_CALENDAR) {
        return Calendar_Valid_Instance(object_instance) &&
            Calendar_Object_Name(object_instance, object_name);
    }
#endif
    if (object_type != OBJECT_DEVICE ||
        object_instance != Object_Instance_Number) {
        return false;
    }
    return characterstring_init_ansi(object_name, Object_Name);
}

bool Device_Valid_Object_Name(const BACNET_CHARACTER_STRING *object_name,
    BACNET_OBJECT_TYPE *object_type, uint32_t *object_instance)
{
    BACNET_CHARACTER_STRING nom;
    BACNET_OBJECT_TYPE type = OBJECT_DEVICE;
    uint32_t instance = Object_Instance_Number;

    if (!characterstring_ansi_same(object_name, Object_Name)) {
        instance = Network_Port_Index_To_Instance(0);
        type = OBJECT_NETWORK_PORT;
        if (!Network_Port_Object_Name(instance, &nom) ||
            !characterstring_same(object_name, &nom)) {
            instance = SORTIE_INSTANCE;
            type = OBJECT_BINARY_OUTPUT;
            if (!Binary_Output_Object_Name(instance, &nom) ||
                !characterstring_same(object_name, &nom)) {
#if defined(NOEUD_HEURE)
                instance = PLANNING_INSTANCE;
                type = OBJECT_SCHEDULE;
                if (!Schedule_Object_Name(instance, &nom) ||
                    !characterstring_same(object_name, &nom)) {
                    instance = CALENDRIER_INSTANCE;
                    type = OBJECT_CALENDAR;
                    if (!Calendar_Object_Name(instance, &nom) ||
                        !characterstring_same(object_name, &nom)) {
                        return false;
                    }
                }
#else
                return false;
#endif
            }
        }
    }
    if (object_type) {
        *object_type = type;
    }
    if (object_instance) {
        *object_instance = instance;
    }
    return true;
}

/* Pas de segmentation (Q4) */
BACNET_SEGMENTATION Device_Segmentation_Supported(void)
{
    return SEGMENTATION_NONE;
}

/* Identifiant fabricant par défaut de bacnet-stack, provisoire (Q8) */
uint16_t Device_Vendor_Identifier(void)
{
    return BACNET_VENDOR_ID;
}

/* Object_List : le Device, son Network Port, la sortie, et avec l'heure,
   le planning et le Calendar */
#if defined(NOEUD_HEURE)
#define NOMBRE_OBJETS 5U
#else
#define NOMBRE_OBJETS 3U
#endif

static int object_list_element(
    uint32_t object_instance, BACNET_ARRAY_INDEX index, uint8_t *apdu)
{
    (void)object_instance;
    if (index == 0) {
        return encode_application_object_id(
            apdu, OBJECT_DEVICE, Object_Instance_Number);
    }
    if (index == 1) {
        return encode_application_object_id(apdu, OBJECT_NETWORK_PORT,
            Network_Port_Index_To_Instance(0));
    }
    if (index == 2) {
        return encode_application_object_id(
            apdu, OBJECT_BINARY_OUTPUT, SORTIE_INSTANCE);
    }
#if defined(NOEUD_HEURE)
    if (index == 3) {
        return encode_application_object_id(
            apdu, OBJECT_SCHEDULE, PLANNING_INSTANCE);
    }
    if (index == 4) {
        return encode_application_object_id(
            apdu, OBJECT_CALENDAR, CALENDRIER_INSTANCE);
    }
#endif
    return BACNET_STATUS_ERROR;
}

static int encode_texte(uint8_t *apdu, const char *texte)
{
    BACNET_CHARACTER_STRING chaine;

    characterstring_init_ansi(&chaine, texte);
    return encode_application_character_string(apdu, &chaine);
}

/**
 * @brief Lit une propriété du Device, pour handler_read_property.
 * @return la longueur encodée, ou BACNET_STATUS_ERROR / ABORT avec la
 * raison dans rpdata (tableau des résultats négatifs, 15.5.1.3)
 */
int Device_Read_Property(BACNET_READ_PROPERTY_DATA *rpdata)
{
    BACNET_BIT_STRING bits;
#if defined(NOEUD_HEURE)
    BACNET_DATE date;
    BACNET_TIME heure;
#endif
    const int32_t *requises;
    const int32_t *optionnelles;
    const int32_t *proprietaires;
    uint8_t *apdu;
    int len = 0;
    unsigned i;

    if (rpdata == NULL || rpdata->application_data == NULL ||
        rpdata->application_data_len == 0) {
        return 0;
    }
    /* L'instance 4194303 est déjà remplacée par h_rp.c (15.5.2). Le
       Network Port d'abord, comme le device.c de bacnet-stack : instance
       vérifiée ici, propriété lue par l'objet (device.c:3536-3541) */
    if (rpdata->object_type == OBJECT_NETWORK_PORT &&
        Network_Port_Valid_Instance(rpdata->object_instance)) {
        return Network_Port_Read_Property(rpdata);
    }
    /* La sortie : bo.c lit tout sauf Property_List, que le device.c de
       bacnet-stack encode pour chaque objet (device.c:3485-3490) */
    if (rpdata->object_type == OBJECT_BINARY_OUTPUT &&
        Binary_Output_Valid_Instance(rpdata->object_instance)) {
        if (rpdata->object_property == PROP_PROPERTY_LIST) {
            Binary_Output_Property_Lists(
                &requises, &optionnelles, &proprietaires);
            return property_list_encode(
                rpdata, requises, optionnelles, proprietaires);
        }
        return Binary_Output_Read_Property(rpdata);
    }
#if defined(NOEUD_HEURE)
    if (rpdata->object_type == OBJECT_SCHEDULE &&
        Schedule_Valid_Instance(rpdata->object_instance)) {
        return planning_lire(rpdata);
    }
    if (rpdata->object_type == OBJECT_CALENDAR &&
        Calendar_Valid_Instance(rpdata->object_instance)) {
        return calendrier_lire(rpdata);
    }
#endif
    if (rpdata->object_type != OBJECT_DEVICE ||
        rpdata->object_instance != Object_Instance_Number) {
        rpdata->error_class = ERROR_CLASS_OBJECT;
        rpdata->error_code = ERROR_CODE_UNKNOWN_OBJECT;
        return BACNET_STATUS_ERROR;
    }
    apdu = rpdata->application_data;
    switch (rpdata->object_property) {
        case PROP_OBJECT_IDENTIFIER:
            len = encode_application_object_id(
                apdu, OBJECT_DEVICE, Object_Instance_Number);
            break;
        case PROP_OBJECT_NAME:
            len = encode_texte(apdu, Object_Name);
            break;
        case PROP_OBJECT_TYPE:
            len = encode_application_enumerated(apdu, OBJECT_DEVICE);
            break;
        case PROP_SYSTEM_STATUS:
            len = encode_application_enumerated(apdu, STATUS_OPERATIONAL);
            break;
        case PROP_VENDOR_NAME:
            len = encode_texte(apdu, BACNET_VENDOR_NAME);
            break;
        case PROP_VENDOR_IDENTIFIER:
            len = encode_application_unsigned(apdu, BACNET_VENDOR_ID);
            break;
        case PROP_MODEL_NAME:
            len = encode_texte(apdu, MODEL_NAME);
            break;
        case PROP_FIRMWARE_REVISION:
            len = encode_texte(apdu, BACNET_VERSION_TEXT);
            break;
        case PROP_APPLICATION_SOFTWARE_VERSION:
            len = encode_texte(apdu, APPLICATION_SOFTWARE_VERSION);
            break;
        case PROP_PROTOCOL_VERSION:
            len = encode_application_unsigned(apdu, BACNET_PROTOCOL_VERSION);
            break;
        case PROP_PROTOCOL_REVISION:
            len = encode_application_unsigned(apdu, BACNET_PROTOCOL_REVISION);
            break;
        case PROP_PROTOCOL_SERVICES_SUPPORTED:
            /* Les services exécutés, d'après les gestionnaires enregistrés,
               comme le device.c de bacnet-stack (device.c:3275-3285) */
            bitstring_init(&bits);
            for (i = 0; i < MAX_BACNET_SERVICES_SUPPORTED; i++) {
                bitstring_set_bit(&bits, (uint8_t)i,
                    apdu_service_supported((BACNET_SERVICES_SUPPORTED)i));
            }
            len = encode_application_bitstring(apdu, &bits);
            break;
        case PROP_PROTOCOL_OBJECT_TYPES_SUPPORTED:
            bitstring_init(&bits);
            for (i = 0; i < MAX_ASHRAE_OBJECT_TYPE; i++) {
                bitstring_set_bit(&bits, (uint8_t)i, false);
            }
            bitstring_set_bit(&bits, OBJECT_DEVICE, true);
            bitstring_set_bit(&bits, OBJECT_NETWORK_PORT, true);
            bitstring_set_bit(&bits, OBJECT_BINARY_OUTPUT, true);
#if defined(NOEUD_HEURE)
            bitstring_set_bit(&bits, OBJECT_SCHEDULE, true);
            bitstring_set_bit(&bits, OBJECT_CALENDAR, true);
#endif
            len = encode_application_bitstring(apdu, &bits);
            break;
        case PROP_OBJECT_LIST:
            len = bacnet_array_encode(rpdata->object_instance,
                rpdata->array_index, object_list_element, NOMBRE_OBJETS, apdu,
                rpdata->application_data_len);
            if (len == BACNET_STATUS_ABORT) {
                rpdata->error_code =
                    ERROR_CODE_ABORT_SEGMENTATION_NOT_SUPPORTED;
            } else if (len == BACNET_STATUS_ERROR) {
                rpdata->error_class = ERROR_CLASS_PROPERTY;
                rpdata->error_code = ERROR_CODE_INVALID_ARRAY_INDEX;
            }
            break;
        case PROP_MAX_APDU_LENGTH_ACCEPTED:
            len = encode_application_unsigned(apdu, MAX_APDU);
            break;
        case PROP_SEGMENTATION_SUPPORTED:
            len = encode_application_enumerated(
                apdu, Device_Segmentation_Supported());
            break;
        case PROP_APDU_TIMEOUT:
            len = encode_application_unsigned(apdu, APDU_TIMEOUT_MS);
            break;
        case PROP_NUMBER_OF_APDU_RETRIES:
            len = encode_application_unsigned(apdu, NUMBER_OF_APDU_RETRIES);
            break;
        case PROP_DEVICE_ADDRESS_BINDING:
            /* Liste vide : le nœud ne connaît l'adresse d'aucun autre
               équipement (12.11) */
            len = 0;
            break;
        case PROP_DATABASE_REVISION:
            len = encode_application_unsigned(apdu, DATABASE_REVISION);
            break;
        case PROP_PROPERTY_LIST:
            len = property_list_encode(
                rpdata, Proprietes_Requises, Proprietes_Optionnelles, NULL);
            break;
#if defined(NOEUD_HEURE)
        case PROP_LOCAL_DATE:
        case PROP_LOCAL_TIME:
            if (!datetime_local(&date, &heure, NULL, NULL)) {
                rpdata->error_class = ERROR_CLASS_DEVICE;
                rpdata->error_code = ERROR_CODE_OPERATIONAL_PROBLEM;
                len = BACNET_STATUS_ERROR;
            } else if (rpdata->object_property == PROP_LOCAL_DATE) {
                len = encode_application_date(apdu, &date);
            } else {
                len = encode_application_time(apdu, &heure);
            }
            break;
#endif
        default:
            rpdata->error_class = ERROR_CLASS_PROPERTY;
            rpdata->error_code = ERROR_CODE_UNKNOWN_PROPERTY;
            len = BACNET_STATUS_ERROR;
            break;
    }
    return len;
}

/* Les propriétés présentes dans un objet du Device */
static bool propriete_presente(BACNET_OBJECT_TYPE object_type,
    uint32_t object_instance, BACNET_PROPERTY_ID object_property)
{
    const int32_t *requises = NULL;
    const int32_t *optionnelles = NULL;
    const int32_t *proprietaires = NULL;

    if (object_type == OBJECT_DEVICE &&
        object_instance == Object_Instance_Number) {
        return property_lists_member(
            Proprietes_Requises, Proprietes_Optionnelles, NULL,
            object_property);
    }
    if (object_type == OBJECT_NETWORK_PORT &&
        Network_Port_Valid_Instance(object_instance)) {
        Network_Port_Property_List(
            object_instance, &requises, &optionnelles, &proprietaires);
    } else if (object_type == OBJECT_BINARY_OUTPUT &&
        Binary_Output_Valid_Instance(object_instance)) {
        Binary_Output_Property_Lists(&requises, &optionnelles, &proprietaires);
        /* Property_List est encodée par Device_Read_Property */
        if (object_property == PROP_PROPERTY_LIST) {
            return true;
        }
#if defined(NOEUD_HEURE)
    } else if (object_type == OBJECT_SCHEDULE &&
        Schedule_Valid_Instance(object_instance)) {
        Schedule_Property_Lists(&requises, &optionnelles, &proprietaires);
        /* Property_List est encodée par planning_lire */
        if (object_property == PROP_PROPERTY_LIST) {
            return true;
        }
    } else if (object_type == OBJECT_CALENDAR &&
        Calendar_Valid_Instance(object_instance)) {
        Calendar_Property_Lists(&requises, &optionnelles, &proprietaires);
        /* Property_List est encodée par calendrier_lire */
        if (object_property == PROP_PROPERTY_LIST) {
            return true;
        }
#endif
    } else {
        return false;
    }
    return property_lists_member(
        requises, optionnelles, proprietaires, object_property);
}

/* Pour h_wp.c : un NULL écrit dans une propriété commandable n'est un
   abandon de commande que si l'objet a un Priority_Array (wp.c:813-851).
   Sans Priority_Array, wp.c rend Result(+) sans rien écrire, même si
   l'objet n'existe pas ; un objet absent est donc dit en avoir un, pour
   que l'écriture aille à Device_Write_Property, qui rend UNKNOWN_OBJECT
   (15.9.1.3 ; la règle du NULL ne vaut que « if no other error conditions
   exist », 15.9.2, p. 753) */
bool Device_Objects_Property_List_Member(BACNET_OBJECT_TYPE object_type,
    uint32_t object_instance, BACNET_PROPERTY_ID object_property)
{
    if (!Device_Valid_Object_Id(object_type, object_instance)) {
        return object_property == PROP_PRIORITY_ARRAY;
    }
    return propriete_presente(object_type, object_instance, object_property);
}

/* Pour h_rpm.c et Device_Write_Property : les objets du Device */
bool Device_Valid_Object_Id(
    BACNET_OBJECT_TYPE object_type, uint32_t object_instance)
{
    return (object_type == OBJECT_DEVICE &&
               object_instance == Object_Instance_Number) ||
        (object_type == OBJECT_NETWORK_PORT &&
            Network_Port_Valid_Instance(object_instance)) ||
#if defined(NOEUD_HEURE)
        (object_type == OBJECT_SCHEDULE &&
            Schedule_Valid_Instance(object_instance)) ||
        (object_type == OBJECT_CALENDAR &&
            Calendar_Valid_Instance(object_instance)) ||
#endif
        (object_type == OBJECT_BINARY_OUTPUT &&
            Binary_Output_Valid_Instance(object_instance));
}

/* Pour h_rpm.c : les listes que parcourent ALL, REQUIRED et OPTIONAL
   (15.7.3.1.2, p. 743), rangées selon les codes R et O des tableaux 12-13
   (Device : l'heure en optionnel), 12-8 (Binary Output, bo.c), 12-28
   (Schedule, schedule.c), 12-11 (Calendar, calendar.c) et 12-71 (Network
   Port, netport.c). h_rpm.c saute lui-même Property_List. Un objet inconnu
   a des listes vides ; h_rpm.c le vérifie avant. */
void Device_Objects_Property_List(BACNET_OBJECT_TYPE object_type,
    uint32_t object_instance, struct special_property_list_t *pPropertyList)
{
    static const int32_t Vide[] = { -1 };
    const int32_t *requises = Vide;
    const int32_t *optionnelles = Vide;
    const int32_t *proprietaires = Vide;

    if (pPropertyList == NULL) {
        return;
    }
    if (object_type == OBJECT_DEVICE &&
        object_instance == Object_Instance_Number) {
        requises = Proprietes_Requises;
        optionnelles = Proprietes_Optionnelles;
    } else if (object_type == OBJECT_NETWORK_PORT &&
        Network_Port_Valid_Instance(object_instance)) {
        Network_Port_Property_List(
            object_instance, &requises, &optionnelles, &proprietaires);
    } else if (object_type == OBJECT_BINARY_OUTPUT &&
        Binary_Output_Valid_Instance(object_instance)) {
        Binary_Output_Property_Lists(&requises, &optionnelles, &proprietaires);
#if defined(NOEUD_HEURE)
    } else if (object_type == OBJECT_SCHEDULE &&
        Schedule_Valid_Instance(object_instance)) {
        Schedule_Property_Lists(&requises, &optionnelles, &proprietaires);
    } else if (object_type == OBJECT_CALENDAR &&
        Calendar_Valid_Instance(object_instance)) {
        Calendar_Property_Lists(&requises, &optionnelles, &proprietaires);
#endif
    }
    pPropertyList->Required.pList = requises;
    pPropertyList->Required.count = property_list_count(requises);
    pPropertyList->Optional.pList = optionnelles;
    pPropertyList->Optional.count = property_list_count(optionnelles);
    pPropertyList->Proprietary.pList = proprietaires;
    pPropertyList->Proprietary.count = property_list_count(proprietaires);
}

/* Écrit une propriété de la sortie. Present_Value passe par bo.c, avec le
   tableau des priorités et l'abandon de commande par NULL (19.2) ;
   Out_Of_Service, Polarity, Relinquish_Default et Reliability aussi, avec
   deux corrections. Le reste est en lecture seule : les noms et la
   description sont fixés à la compilation, et bo.c accepterait un nom en
   double ou non imprimable (12.1.1.2) sans changer Database_Revision. */
static bool ecrire_sortie(BACNET_WRITE_PROPERTY_DATA *wp_data)
{
    BACNET_APPLICATION_DATA_VALUE valeur = { 0 };
    int len;

    switch (wp_data->object_property) {
        case PROP_PRESENT_VALUE:
            return Binary_Output_Write_Property(wp_data);
        case PROP_OUT_OF_SERVICE:
        case PROP_POLARITY:
        case PROP_RELINQUISH_DEFAULT:
        case PROP_RELIABILITY:
            break;
        default:
            wp_data->error_class = ERROR_CLASS_PROPERTY;
            wp_data->error_code = ERROR_CODE_WRITE_ACCESS_DENIED;
            return false;
    }
    /* Reliability ne s'écrit qu'avec Out_Of_Service TRUE (bo.c, comme
       wp.c:636) ; un NULL n'y fait pas exception, la règle du NULL ne valant
       que « if no other error conditions exist » (15.9.2, p. 753) */
    if (wp_data->object_property == PROP_RELIABILITY &&
        !Binary_Output_Out_Of_Service(wp_data->object_instance)) {
        wp_data->error_class = ERROR_CLASS_PROPERTY;
        wp_data->error_code = ERROR_CODE_WRITE_ACCESS_DENIED;
        return false;
    }
    /* NULL dans une propriété non commandable qui ne l'accepte pas :
       l'écriture réussit sans rien changer (15.9.2, p. 753 ; 19.2).
       bo.c rendrait INVALID_DATATYPE (même écart que le routeur). */
    len = bacnet_null_application_decode(
        wp_data->application_data, wp_data->application_data_len);
    if (len > 0 && len == wp_data->application_data_len) {
        return true;
    }
    /* bo.c ignore le refus de Binary_Output_Polarity_Set et de
       Binary_Output_Relinquish_Default_Set : une valeur hors plage
       donnerait Result(+) sans rien changer. 15.9.1.3 (p. 753) demande
       VALUE_OUT_OF_RANGE. */
    if (wp_data->object_property == PROP_POLARITY ||
        wp_data->object_property == PROP_RELINQUISH_DEFAULT) {
        len = bacapp_decode_application_data(wp_data->application_data,
            wp_data->application_data_len, &valeur);
        if (len > 0 && valeur.tag == BACNET_APPLICATION_TAG_ENUMERATED &&
            valeur.type.Enumerated >=
                (wp_data->object_property == PROP_POLARITY
                        ? (uint32_t)MAX_POLARITY
                        : (uint32_t)BINARY_PV_MAX)) {
            wp_data->error_class = ERROR_CLASS_PROPERTY;
            wp_data->error_code = ERROR_CODE_VALUE_OUT_OF_RANGE;
            return false;
        }
    }
    return Binary_Output_Write_Property(wp_data);
}

/**
 * @brief Écrit une propriété, pour handler_write_property, et pour le
 * planning, qui écrit la sortie. Le Device et son Network Port sont en
 * lecture seule ; l'heure se règle par TimeSynchronization (16.7).
 * @return true si l'écriture a réussi ; sinon la raison est dans wp_data
 * (15.9.1.3)
 */
bool Device_Write_Property(BACNET_WRITE_PROPERTY_DATA *wp_data)
{
    if (wp_data == NULL) {
        return false;
    }
    if (!Device_Valid_Object_Id(wp_data->object_type, wp_data->object_instance)) {
        wp_data->error_class = ERROR_CLASS_OBJECT;
        wp_data->error_code = ERROR_CODE_UNKNOWN_OBJECT;
        return false;
    }
    if (!propriete_presente(wp_data->object_type, wp_data->object_instance,
            wp_data->object_property)) {
        wp_data->error_class = ERROR_CLASS_PROPERTY;
        wp_data->error_code = ERROR_CODE_UNKNOWN_PROPERTY;
        return false;
    }
    if (wp_data->object_type == OBJECT_BINARY_OUTPUT) {
        return ecrire_sortie(wp_data);
    }
#if defined(NOEUD_HEURE)
    if (wp_data->object_type == OBJECT_SCHEDULE) {
        return planning_ecrire(wp_data);
    }
    if (wp_data->object_type == OBJECT_CALENDAR) {
        return calendrier_ecrire(wp_data);
    }
#endif
    wp_data->error_class = ERROR_CLASS_PROPERTY;
    wp_data->error_code = ERROR_CODE_WRITE_ACCESS_DENIED;
    return false;
}
