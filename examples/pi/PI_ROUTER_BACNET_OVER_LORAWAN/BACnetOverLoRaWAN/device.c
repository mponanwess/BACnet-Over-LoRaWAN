/**
 * @file
 * @brief L'objet Device du routeur (6.6 et 22.1.5), réduit à ce que le
 * routeur appelle.
 *
 * Comme les petits portages de bacnet-stack (ports/atmega328/device.c) :
 * pas de table d'objets, seulement les fonctions appelées, et les valeurs
 * constantes écrites en dur. Le device.c de bacnet-stack tirerait toute la
 * bibliothèque d'objets (sa table par défaut, device.c:1260-1265).
 *
 * Copie de apps/noeud/device.c. Changements : le modèle « routeur », deux
 * Network Port au lieu d'un, le Max_APDU de BACnet/IP, WriteProperty
 * (Network_Number des ports et les propriétés de la synchronisation de
 * l'heure), ReinitializeDevice (16.4 : COLDSTART, WARMSTART,
 * ACTIVATE_CHANGES ; main.c les exécute après le SimpleACK), et les
 * propriétés de temps du Device, portées par temps.c.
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
#include "bacnet/basic/object/device.h"
#include "bacnet/basic/object/netport.h"
#include "bacnet/basic/service/h_apdu.h"
#include "bacnet/proplist.h"
#include "bacnet/rd.h"
#include "bacnet/rp.h"
#include "bacnet/version.h"
#include "bacnet/wp.h"
#include "temps.h"

/* Valeurs choisies par le fabricant (12.11, point 5 validé) */
#define MODEL_NAME "routeur"
#define APPLICATION_SOFTWARE_VERSION "1.0"
/* 12.11 : 10 000 ms par défaut quand la valeur n'est pas modifiable */
#define APDU_TIMEOUT_MS 10000U
/* 12.11 : 0 pour un équipement qui ne relance jamais ; le routeur
   n'envoie lui-même aucune requête confirmée */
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

/* Les deux valeurs données au démarrage : l'instance et le nom */
static uint32_t Object_Instance_Number;
static char Object_Name[MAX_DEV_NAME_LEN + 1];
/* La réinitialisation acceptée, que main.c exécute après le SimpleACK */
static BACNET_REINITIALIZED_STATE Reinitialized_State = BACNET_REINIT_IDLE;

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
   Network Port (12.1.1.2). */
bool Device_Object_Name_ANSI_Init(const char *object_name)
{
    BACNET_CHARACTER_STRING nom_port;
    size_t longueur;
    size_t i;
    unsigned port;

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
    for (port = 0; port < Network_Port_Count(); port++) {
        if (Network_Port_Object_Name(Network_Port_Index_To_Instance(port),
                &nom_port) &&
            characterstring_ansi_same(&nom_port, object_name)) {
            return false;
        }
    }
    memcpy(Object_Name, object_name, longueur + 1);
    return true;
}

/* Pour Who-Has : trois objets, le Device et ses deux Network Port */
bool Device_Object_Name_Copy(BACNET_OBJECT_TYPE object_type,
    uint32_t object_instance, BACNET_CHARACTER_STRING *object_name)
{
    if (object_type == OBJECT_NETWORK_PORT) {
        return Network_Port_Object_Name(object_instance, object_name);
    }
    if (object_type != OBJECT_DEVICE ||
        object_instance != Object_Instance_Number) {
        return false;
    }
    return characterstring_init_ansi(object_name, Object_Name);
}

bool Device_Valid_Object_Name(const BACNET_CHARACTER_STRING *object_name,
    BACNET_OBJECT_TYPE *object_type, uint32_t *object_instance)
{
    BACNET_CHARACTER_STRING nom_port;
    BACNET_OBJECT_TYPE type = OBJECT_DEVICE;
    uint32_t instance = Object_Instance_Number;
    unsigned port;

    if (!characterstring_ansi_same(object_name, Object_Name)) {
        for (port = 0; port < Network_Port_Count(); port++) {
            instance = Network_Port_Index_To_Instance(port);
            if (Network_Port_Object_Name(instance, &nom_port) &&
                characterstring_same(object_name, &nom_port)) {
                break;
            }
        }
        if (port == Network_Port_Count()) {
            return false;
        }
        type = OBJECT_NETWORK_PORT;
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

/* Object_List : le Device, puis ses Network Port */
static int object_list_element(
    uint32_t object_instance, BACNET_ARRAY_INDEX index, uint8_t *apdu)
{
    (void)object_instance;
    if (index == 0) {
        return encode_application_object_id(
            apdu, OBJECT_DEVICE, Object_Instance_Number);
    }
    if (index <= Network_Port_Count()) {
        return encode_application_object_id(apdu, OBJECT_NETWORK_PORT,
            Network_Port_Index_To_Instance((unsigned)index - 1U));
    }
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
            len = encode_application_bitstring(apdu, &bits);
            break;
        case PROP_OBJECT_LIST:
            len = bacnet_array_encode(rpdata->object_instance,
                rpdata->array_index, object_list_element,
                1U + Network_Port_Count(), apdu, rpdata->application_data_len);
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
            /* Liste vide : le Device du routeur ne lie aucun autre
               équipement (12.11) ; les nœuds sont dans la table des VMAC
               du port BLLL */
            len = 0;
            break;
        case PROP_DATABASE_REVISION:
            len = encode_application_unsigned(apdu, DATABASE_REVISION);
            break;
        case PROP_PROPERTY_LIST:
            len = property_list_encode(
                rpdata, Proprietes_Requises, Temps_Proprietes, NULL);
            break;
        case PROP_LOCAL_TIME:
        case PROP_LOCAL_DATE:
        case PROP_TIME_SYNCHRONIZATION_RECIPIENTS:
        case PROP_TIME_SYNCHRONIZATION_INTERVAL:
        case PROP_ALIGN_INTERVALS:
        case PROP_INTERVAL_OFFSET:
        case PROP_UTC_TIME_SYNCHRONIZATION_RECIPIENTS:
            len = temps_read_property(rpdata);
            break;
        default:
            rpdata->error_class = ERROR_CLASS_PROPERTY;
            rpdata->error_code = ERROR_CODE_UNKNOWN_PROPERTY;
            len = BACNET_STATUS_ERROR;
            break;
    }
    return len;
}

/* Pour le gestionnaire de WriteProperty de bacnet-stack, qui demande si
   un objet a un Priority_Array (wp.c:833-835) : aucun des nôtres n'en a.
   Sans Priority_Array, wp.c rend Result(+) à un NULL écrit dans une
   propriété commandable sans rien écrire, même si l'objet n'existe pas ;
   un objet absent est donc dit en avoir un, pour que l'écriture aille à
   Device_Write_Property, qui rend UNKNOWN_OBJECT (15.9.1.3 ; la règle du
   NULL ne vaut que « if no other error conditions exist », 15.9.2,
   p. 753) */
bool Device_Objects_Property_List_Member(BACNET_OBJECT_TYPE object_type,
    uint32_t object_instance, BACNET_PROPERTY_ID object_property)
{
    const int32_t *proprietes = NULL;

    if (object_type == OBJECT_NETWORK_PORT &&
        Network_Port_Valid_Instance(object_instance)) {
        Network_Port_Property_List(object_instance, &proprietes, NULL, NULL);
        return property_list_member(proprietes, object_property);
    }
    if (object_type == OBJECT_DEVICE &&
        object_instance == Object_Instance_Number) {
        return property_lists_member(
            Proprietes_Requises, Temps_Proprietes, NULL, object_property);
    }
    return object_property == PROP_PRIORITY_ARRAY;
}

/**
 * @brief Écrit une propriété, pour handler_write_property : Network_Number
 * des Network Port, et les propriétés du Device que temps.c porte ; les
 * autres sont en lecture seule (15.9).
 * @return true si l'écriture réussit ; sinon la raison est dans wp_data
 * (15.9.1.3)
 */
bool Device_Write_Property(BACNET_WRITE_PROPERTY_DATA *wp_data)
{
    if (wp_data == NULL) {
        return false;
    }
    if (wp_data->object_type == OBJECT_NETWORK_PORT &&
        Network_Port_Valid_Instance(wp_data->object_instance)) {
        return Network_Port_Write_Property(wp_data);
    }
    if (wp_data->object_type != OBJECT_DEVICE ||
        wp_data->object_instance != Object_Instance_Number) {
        wp_data->error_class = ERROR_CLASS_OBJECT;
        wp_data->error_code = ERROR_CODE_UNKNOWN_OBJECT;
        return false;
    }
    if (property_list_member(Temps_Proprietes, wp_data->object_property)) {
        return temps_write_property(wp_data);
    }
    wp_data->error_class = ERROR_CLASS_PROPERTY;
    wp_data->error_code =
        property_list_member(Proprietes_Requises, wp_data->object_property)
        ? ERROR_CODE_WRITE_ACCESS_DENIED
        : ERROR_CODE_UNKNOWN_PROPERTY;
    return false;
}

/**
 * @brief Accepte ou refuse une réinitialisation, pour
 * handler_reinitialize_device, qui envoie ensuite le SimpleACK ou l'erreur
 * (16.4.2). Aucun mot de passe n'est exigé : il est ignoré (16.4.1.1).
 * @return true si la demande est acceptée ; main.c l'exécute ensuite
 */
bool Device_Reinitialize(BACNET_REINITIALIZE_DEVICE_DATA *rd_data)
{
    uint32_t port_bip = Network_Port_Index_To_Instance(0);
    uint32_t port_blll = Network_Port_Index_To_Instance(1);

    switch (rd_data->state) {
        case BACNET_REINIT_COLDSTART:
            break;
        case BACNET_REINIT_WARMSTART:
        case BACNET_REINIT_ACTIVATE_CHANGES:
            /* Validation des valeurs à activer (16.4.1.3) : deux ports sur
               le même réseau ne sont pas une configuration valide */
            if (Network_Port_Network_Number(port_bip) ==
                Network_Port_Network_Number(port_blll)) {
                rd_data->error_class = ERROR_CLASS_PROPERTY;
                rd_data->error_code = ERROR_CODE_INVALID_CONFIGURATION_DATA;
                return false;
            }
            break;
        default:
            /* Sauvegarde et restauration, revendiquées à part (16.4) : non
               prises en charge (18.6) */
            rd_data->error_class = ERROR_CLASS_SERVICES;
            rd_data->error_code =
                ERROR_CODE_OPTIONAL_FUNCTIONALITY_NOT_SUPPORTED;
            return false;
    }
    Reinitialized_State = rd_data->state;
    return true;
}

BACNET_REINITIALIZED_STATE Device_Reinitialized_State(void)
{
    return Reinitialized_State;
}

bool Device_Reinitialize_State_Set(BACNET_REINITIALIZED_STATE state)
{
    Reinitialized_State = state;
    return true;
}
