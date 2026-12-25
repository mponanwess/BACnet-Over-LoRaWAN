/**
 * @file
 * @brief Le Network Port du nœud (12.56) : un seul port, la BLLL, en
 * lecture seule.
 *
 * Comme les petits portages de bacnet-stack (ports/stm32f4xx/netport.c) :
 * une seule instance et seulement les fonctions appelées. Les valeurs sont
 * celles que bacnet_port_bzll.c:91-102 donne au port ZigBee, autre couche
 * de liaison à VMAC (Annexe O), sauf Network_Type et le nom.
 *
 * Fichier d'origine : ports/stm32f4xx/netport.c de bacnet-stack 1.8.0
 * @author Steve Karg
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2016
 * @copyright SPDX-License-Identifier: MIT
 */
#include <stdbool.h>
#include <stdint.h>

#include "bacnet/bacaddr.h"
#include "bacnet/bacdcode.h"
#include "bacnet/bacdef.h"
#include "bacnet/bacenum.h"
#include "bacnet/bacstr.h"
#include "bacnet/basic/object/netport.h"
#include "bacnet/proplist.h"
#include "bacnet/rp.h"

#include "blll.h"

/* L'instance est le Port ID du réseau (12.56, Object_Identifier, p. 547),
   et un Port ID de 0 purge les entrées du DNET dans Initialize-Routing-Table
   (clause 6, p. 70) : le seul port prend 1 */
#define INSTANCE 1U
#define NOM "BACnet/LoRaWAN Port"
/* Valeur propriétaire provisoire : BACnetNetworkType laisse les valeurs de
   64 à 255 aux extensions (clause 21, p. 916 ; tableau 23-1, p. 956) */
#define NETWORK_TYPE_BLLL 99U

/* Les 16 propriétés présentes, dans l'ordre du tableau 12-71 (p. 542-543),
   rangées selon leur code : ReadPropertyMultiple rend REQUIRED et OPTIONAL
   d'après lui (15.7.3.1.2, p. 743). property_list_encode retire elle-même
   de Property_List les 4 que 12.1.1 exclut. */
/* Code R : les 11 requises */
static const int32_t Proprietes_Requises[] = {
    PROP_OBJECT_IDENTIFIER,
    PROP_OBJECT_NAME,
    PROP_OBJECT_TYPE,
    PROP_STATUS_FLAGS,
    PROP_RELIABILITY,
    PROP_OUT_OF_SERVICE,
    PROP_NETWORK_TYPE,
    PROP_PROTOCOL_LEVEL,
    PROP_CHANGES_PENDING,
    PROP_LINK_SPEED,
    PROP_PROPERTY_LIST,
    -1
};
/* Code O, mais présentes ici : Network_Number, Network_Number_Quality et
   APDU_Length (note 25, port de niveau BACNET_APPLICATION), MAC_Address
   (note 3, pas un lien PTP) et Virtual_MAC_Address_Table (note 22, réseau
   à VMAC) */
static const int32_t Proprietes_Optionnelles[] = {
    PROP_NETWORK_NUMBER,
    PROP_NETWORK_NUMBER_QUALITY,
    PROP_MAC_ADDRESS,
    PROP_APDU_LENGTH,
    PROP_VIRTUAL_MAC_ADDRESS_TABLE,
    -1
};

bool Network_Port_Valid_Instance(uint32_t object_instance)
{
    return object_instance == INSTANCE;
}

/* handler_read_property en a besoin dès la révision 17, pour l'instance
   4194303 (15.5.2) */
uint32_t Network_Port_Index_To_Instance(unsigned find_index)
{
    if (find_index == 0) {
        return INSTANCE;
    }
    /* La valeur que rend netport.c de bacnet-stack quand l'index n'existe
       pas (netport.c:737) */
    return BACNET_MAX_INSTANCE;
}

/* Pour Who-Has, et pour garder les noms uniques dans le Device (12.1.1.2) */
bool Network_Port_Object_Name(
    uint32_t object_instance, BACNET_CHARACTER_STRING *object_name)
{
    if (!Network_Port_Valid_Instance(object_instance)) {
        return false;
    }
    return characterstring_init_ansi(object_name, NOM);
}

/* Pour Device_Write_Property, Device_Objects_Property_List_Member et
   Device_Objects_Property_List (ReadPropertyMultiple) */
void Network_Port_Property_List(uint32_t object_instance,
    const int32_t **pRequired,
    const int32_t **pOptional,
    const int32_t **pProprietary)
{
    static const int32_t Vide[] = { -1 };

    (void)object_instance;
    if (pRequired) {
        *pRequired = Proprietes_Requises;
    }
    if (pOptional) {
        *pOptional = Proprietes_Optionnelles;
    }
    if (pProprietary) {
        *pProprietary = Vide;
    }
}

/* BACnetLIST of BACnetVMACEntry : la BLLL en donne 0 ou 1 entrée, la
   sienne */
static int encode_table_vmac(uint8_t *apdu, int apdu_max)
{
    BACNET_VMAC_ENTRY entree;
    unsigned i;
    int len;
    int apdu_len = 0;

    for (i = 0; i < blll_vmac_count(); i++) {
        if (!blll_vmac_entry_by_index(i, &entree)) {
            break;
        }
        len = bacnet_vmac_entry_encode(
            &apdu[apdu_len], (uint32_t)(apdu_max - apdu_len), &entree);
        if (len <= 0) {
            return BACNET_STATUS_ABORT;
        }
        apdu_len += len;
    }
    return apdu_len;
}

/**
 * @brief Lit une propriété du Network Port, pour Device_Read_Property qui
 * a déjà vérifié l'instance, comme le device.c de bacnet-stack
 * (device.c:3536-3541)
 * @return la longueur encodée, ou BACNET_STATUS_ERROR / ABORT avec la
 * raison dans rpdata (tableau des résultats négatifs, 15.5.1.3)
 */
int Network_Port_Read_Property(BACNET_READ_PROPERTY_DATA *rpdata)
{
    BACNET_BIT_STRING bits;
    BACNET_CHARACTER_STRING chaine;
    BACNET_OCTET_STRING octets;
    BACNET_ADDRESS adresse;
    uint8_t *apdu;
    int len = 0;

    if (rpdata == NULL || rpdata->application_data == NULL ||
        rpdata->application_data_len == 0) {
        return 0;
    }
    apdu = rpdata->application_data;
    switch (rpdata->object_property) {
        case PROP_OBJECT_IDENTIFIER:
            len = encode_application_object_id(
                apdu, OBJECT_NETWORK_PORT, INSTANCE);
            break;
        case PROP_OBJECT_NAME:
            characterstring_init_ansi(&chaine, NOM);
            len = encode_application_character_string(apdu, &chaine);
            break;
        case PROP_OBJECT_TYPE:
            len = encode_application_enumerated(apdu, OBJECT_NETWORK_PORT);
            break;
        case PROP_STATUS_FLAGS:
            /* Aucune alarme, aucun défaut (Reliability), rien de forcé,
               en service (Out_Of_Service) */
            bitstring_init(&bits);
            bitstring_set_bit(&bits, STATUS_FLAG_IN_ALARM, false);
            bitstring_set_bit(&bits, STATUS_FLAG_FAULT, false);
            bitstring_set_bit(&bits, STATUS_FLAG_OVERRIDDEN, false);
            bitstring_set_bit(&bits, STATUS_FLAG_OUT_OF_SERVICE, false);
            len = encode_application_bitstring(apdu, &bits);
            break;
        case PROP_RELIABILITY:
            len = encode_application_enumerated(
                apdu, RELIABILITY_NO_FAULT_DETECTED);
            break;
        case PROP_OUT_OF_SERVICE:
            len = encode_application_boolean(apdu, false);
            break;
        case PROP_NETWORK_TYPE:
            len = encode_application_enumerated(apdu, NETWORK_TYPE_BLLL);
            break;
        case PROP_PROTOCOL_LEVEL:
            len = encode_application_enumerated(
                apdu, BACNET_PROTOCOL_LEVEL_BACNET_APPLICATION);
            break;
        case PROP_NETWORK_NUMBER:
            /* 0 : numéro de réseau inconnu, comme bacnet_port_bzll.c:99 */
            len = encode_application_unsigned(apdu, 0);
            break;
        case PROP_NETWORK_NUMBER_QUALITY:
            len = encode_application_enumerated(apdu, PORT_QUALITY_UNKNOWN);
            break;
        case PROP_CHANGES_PENDING:
            /* Rien n'est modifiable */
            len = encode_application_boolean(apdu, false);
            break;
        case PROP_MAC_ADDRESS:
            /* La VMAC, donnée par la BLLL comme bzll_get_my_address pour le
               port ZigBee (bacnet_port_bzll.c:94-95) */
            blll_get_my_address(&adresse);
            octetstring_init(&octets, adresse.mac, adresse.mac_len);
            len = encode_application_octet_string(apdu, &octets);
            break;
        case PROP_APDU_LENGTH:
            len = encode_application_unsigned(apdu, MAX_APDU);
            break;
        case PROP_LINK_SPEED:
            /* 0 : débit inconnu (12.56, p. 556), comme
               bacnet_port_bzll.c:102 */
            len = encode_application_real(apdu, 0.0f);
            break;
        case PROP_VIRTUAL_MAC_ADDRESS_TABLE:
            len = encode_table_vmac(apdu, rpdata->application_data_len);
            if (len == BACNET_STATUS_ABORT) {
                rpdata->error_code =
                    ERROR_CODE_ABORT_SEGMENTATION_NOT_SUPPORTED;
            }
            break;
        case PROP_PROPERTY_LIST:
            len = property_list_encode(
                rpdata, Proprietes_Requises, Proprietes_Optionnelles, NULL);
            break;
        default:
            rpdata->error_class = ERROR_CLASS_PROPERTY;
            rpdata->error_code = ERROR_CODE_UNKNOWN_PROPERTY;
            len = BACNET_STATUS_ERROR;
            break;
    }
    return len;
}
