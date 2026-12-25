/**
 * @file
 * @brief Les deux Network Port du routeur (12.56) : le port 1, BACnet/IP,
 * et le port 2, la BLLL.
 *
 * Copie de apps/noeud/netport.c. Changements : le port BACnet/IP, avec les
 * propriétés que le tableau 12-72 exige en mode NORMAL ; le port BLLL tire
 * son adresse et sa table des VMAC de la fonction de hub ; les deux ports
 * ont un numéro de réseau, donné par le routeur au démarrage (6.6), seule
 * propriété modifiable (12.56, Network_Number, p. 551) : la valeur écrite
 * se lit tout de suite et met Changes_Pending à vrai ; le routeur
 * l'applique à ACTIVATE_CHANGES ou WARMSTART (main.c).
 *
 * Fichier d'origine : ports/stm32f4xx/netport.c de bacnet-stack 1.8.0
 * @author Steve Karg
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2016
 * @copyright SPDX-License-Identifier: MIT
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <arpa/inet.h>

#include "bacnet/bacaddr.h"
#include "bacnet/bacdcode.h"
#include "bacnet/bacdef.h"
#include "bacnet/bacenum.h"
#include "bacnet/bacstr.h"
#include "bacnet/basic/object/netport.h"
#include "bacnet/datalink/bip.h"
#include "bacnet/datalink/bvlc.h"
#include "bacnet/proplist.h"
#include "bacnet/rp.h"
#include "bacnet/wp.h"

#include "hub.h"

/* Port ID 0 est réservé au port de configuration (clause 6, p. 70) */
#define INSTANCE_BIP 1U
#define INSTANCE_BLLL 2U
#define NOM_BIP "BACnet/IP Port"
#define NOM_BLLL "BACnet/LoRaWAN Port"
/* Valeur propriétaire provisoire, comme le port du nœud : de 64 à 255, les
   valeurs sont laissées aux fabricants (clause 21) */
#define NETWORK_TYPE_BLLL 99U
/* Le plus grand APDU de la BLLL, celui que disent les nœuds (BLLL_MAX_APDU
   par défaut, lib/blll/CMakeLists.txt) : le NPDU de la plus grande trame,
   moins les 21 octets qui séparent 501 de 480 (tableau 6-1 et 20.1.2.5).
   480 au plafond 501, 206 avec BLLL_TRAME_MAX=234. Le routeur est compilé
   avec le MAX_APDU de BACnet/IP (12.56, APDU_Length) */
#define APDU_LENGTH_BLLL (BLLL_TRAME_MAX - BLLL_ENTETE_ADRESSEE - 21U)
/* Au plus 3 serveurs DNS, comme MAXNS de resolv.conf */
#define DNS_MAX 3U
#define IPV4_TAILLE 4U

/* Les 21 propriétés du port BACnet/IP, dans l'ordre du tableau 12-71 :
   celles du port BLLL sans Virtual_MAC_Address_Table, puis celles que le
   tableau 12-72 ajoute pour IPV4 en mode NORMAL (notes 5 et 6). Sans BBMD,
   sans multicast, sans NAT ni DHCP, les autres ne sont pas exigées (notes 7
   à 12). */
static const int32_t Proprietes_Bip[] = {
    PROP_OBJECT_IDENTIFIER,
    PROP_OBJECT_NAME,
    PROP_OBJECT_TYPE,
    PROP_STATUS_FLAGS,
    PROP_RELIABILITY,
    PROP_OUT_OF_SERVICE,
    PROP_NETWORK_TYPE,
    PROP_PROTOCOL_LEVEL,
    PROP_NETWORK_NUMBER,
    PROP_NETWORK_NUMBER_QUALITY,
    PROP_CHANGES_PENDING,
    PROP_MAC_ADDRESS,
    PROP_APDU_LENGTH,
    PROP_LINK_SPEED,
    PROP_BACNET_IP_MODE,
    PROP_IP_ADDRESS,
    PROP_BACNET_IP_UDP_PORT,
    PROP_IP_SUBNET_MASK,
    PROP_IP_DEFAULT_GATEWAY,
    PROP_IP_DNS_SERVER,
    PROP_PROPERTY_LIST,
    -1
};

/* Les 16 propriétés du port BLLL, celles du port du nœud */
static const int32_t Proprietes_Blll[] = {
    PROP_OBJECT_IDENTIFIER,
    PROP_OBJECT_NAME,
    PROP_OBJECT_TYPE,
    PROP_STATUS_FLAGS,
    PROP_RELIABILITY,
    PROP_OUT_OF_SERVICE,
    PROP_NETWORK_TYPE,
    PROP_PROTOCOL_LEVEL,
    PROP_NETWORK_NUMBER,
    PROP_NETWORK_NUMBER_QUALITY,
    PROP_CHANGES_PENDING,
    PROP_MAC_ADDRESS,
    PROP_APDU_LENGTH,
    PROP_LINK_SPEED,
    PROP_VIRTUAL_MAC_ADDRESS_TABLE,
    PROP_PROPERTY_LIST,
    -1
};

/* Aucune propriété facultative ni propriétaire en dehors des listes
   ci-dessus */
static const int32_t Aucune[] = { -1 };

/* Numéros de réseau des deux ports, tels qu'ils se lisent : donnés par le
   routeur au démarrage, ou écrits et en attente d'activation */
static uint16_t Network_Number_Bip;
static uint16_t Network_Number_Blll;
/* Vrai quand le numéro écrit attend ACTIVATE_CHANGES ou WARMSTART */
static bool Changes_Pending_Bip;
static bool Changes_Pending_Blll;
/* Serveurs DNS lus au démarrage ; au moins une entrée, X'00000000' quand
   aucun n'est configuré (12.56, IP_DNS_Server, p. 557) */
static uint8_t Dns[DNS_MAX][IPV4_TAILLE];
static unsigned Dns_Nombre = 1;

/* Lit les serveurs DNS IPv4 de /etc/resolv.conf, sans rien configurer à
   la main (D3) */
void Network_Port_Init(void)
{
    FILE *fichier;
    char ligne[256];
    char adresse[64];
    struct in_addr ip;

    memset(Dns, 0, sizeof(Dns));
    Dns_Nombre = 0;
    fichier = fopen("/etc/resolv.conf", "r");
    if (fichier != NULL) {
        while (Dns_Nombre < DNS_MAX &&
            fgets(ligne, sizeof(ligne), fichier) != NULL) {
            if (sscanf(ligne, " nameserver %63s", adresse) == 1 &&
                inet_pton(AF_INET, adresse, &ip) == 1) {
                memcpy(Dns[Dns_Nombre], &ip.s_addr, IPV4_TAILLE);
                Dns_Nombre++;
            }
        }
        fclose(fichier);
    }
    if (Dns_Nombre == 0) {
        Dns_Nombre = 1;
    }
}

bool Network_Port_Valid_Instance(uint32_t object_instance)
{
    return object_instance == INSTANCE_BIP ||
        object_instance == INSTANCE_BLLL;
}

unsigned Network_Port_Count(void)
{
    return 2;
}

/* L'index 0 est le port BACnet/IP, l'index 1 le port BLLL */
uint32_t Network_Port_Index_To_Instance(unsigned find_index)
{
    if (find_index == 0) {
        return INSTANCE_BIP;
    }
    if (find_index == 1) {
        return INSTANCE_BLLL;
    }
    /* La valeur que rend netport.c de bacnet-stack quand l'index n'existe
       pas (netport.c:737) */
    return BACNET_MAX_INSTANCE;
}

/* Pour Who-Has, et pour garder les noms uniques dans le Device (12.1.1.2) */
bool Network_Port_Object_Name(
    uint32_t object_instance, BACNET_CHARACTER_STRING *object_name)
{
    if (object_instance == INSTANCE_BIP) {
        return characterstring_init_ansi(object_name, NOM_BIP);
    }
    if (object_instance == INSTANCE_BLLL) {
        return characterstring_init_ansi(object_name, NOM_BLLL);
    }
    return false;
}

uint16_t Network_Port_Network_Number(uint32_t object_instance)
{
    if (object_instance == INSTANCE_BIP) {
        return Network_Number_Bip;
    }
    if (object_instance == INSTANCE_BLLL) {
        return Network_Number_Blll;
    }
    return 0;
}

/* Le numéro qui se lit : celui du démarrage (routeur) ou celui écrit et
   en attente (Network_Port_Write_Property) */
bool Network_Port_Network_Number_Set(uint32_t object_instance, uint16_t value)
{
    if (object_instance == INSTANCE_BIP) {
        Network_Number_Bip = value;
    } else if (object_instance == INSTANCE_BLLL) {
        Network_Number_Blll = value;
    } else {
        return false;
    }
    return true;
}

bool Network_Port_Changes_Pending(uint32_t instance)
{
    if (instance == INSTANCE_BIP) {
        return Changes_Pending_Bip;
    }
    if (instance == INSTANCE_BLLL) {
        return Changes_Pending_Blll;
    }
    return false;
}

bool Network_Port_Changes_Pending_Set(uint32_t instance, bool flag)
{
    if (instance == INSTANCE_BIP) {
        Changes_Pending_Bip = flag;
    } else if (instance == INSTANCE_BLLL) {
        Changes_Pending_Blll = flag;
    } else {
        return false;
    }
    return true;
}

/* Les propriétés d'un port, pour Device_Objects_Property_List_Member et
   pour distinguer une propriété absente d'une propriété en lecture seule */
void Network_Port_Property_List(uint32_t object_instance,
    const int32_t **pRequired, const int32_t **pOptional,
    const int32_t **pProprietary)
{
    if (pRequired) {
        *pRequired = (object_instance == INSTANCE_BIP) ? Proprietes_Bip
                                                       : Proprietes_Blll;
    }
    if (pOptional) {
        *pOptional = Aucune;
    }
    if (pProprietary) {
        *pProprietary = Aucune;
    }
}

/**
 * @brief Écrit une propriété d'un Network Port, pour Device_Write_Property
 * qui a déjà vérifié l'instance. Seul Network_Number est modifiable
 * (12.56, p. 551) ; les erreurs sont celles de 15.9.1.3.
 * @return true si l'écriture réussit ; sinon la raison est dans wp_data
 */
bool Network_Port_Write_Property(BACNET_WRITE_PROPERTY_DATA *wp_data)
{
    BACNET_UNSIGNED_INTEGER valeur = 0;
    const int32_t *proprietes = NULL;
    int len;

    if (wp_data->object_property != PROP_NETWORK_NUMBER) {
        Network_Port_Property_List(
            wp_data->object_instance, &proprietes, NULL, NULL);
        wp_data->error_class = ERROR_CLASS_PROPERTY;
        wp_data->error_code =
            property_list_member(proprietes, wp_data->object_property)
            ? ERROR_CODE_WRITE_ACCESS_DENIED
            : ERROR_CODE_UNKNOWN_PROPERTY;
        return false;
    }
    /* NULL dans une propriété non commandable qui ne l'accepte pas :
       l'écriture réussit sans rien changer (15.9.2, p. 753 ; 19.2,
       p. 807). bacnet-stack ne le fait que pour quelques propriétés
       (wp.c:813-851) et rendrait INVALID_DATATYPE. */
    len = bacnet_null_application_decode(
        wp_data->application_data, wp_data->application_data_len);
    if (len > 0 && len == wp_data->application_data_len) {
        return true;
    }
    /* 0 à 65534 (12.56) ; INVALID_DATATYPE si ce n'est pas un Unsigned */
    if (!write_property_unsigned_decode(wp_data, &valeur, 65534U)) {
        return false;
    }
    /* Un routeur peut refuser 0 (12.56, p. 551) : il doit connaître le
       numéro de chacun de ses réseaux (6.6.1) */
    if (valeur == 0) {
        wp_data->error_class = ERROR_CLASS_PROPERTY;
        wp_data->error_code = ERROR_CODE_VALUE_OUT_OF_RANGE;
        return false;
    }
    /* Une valeur autre que 0 garde la qualité CONFIGURED (12.56) */
    Network_Port_Network_Number_Set(
        wp_data->object_instance, (uint16_t)valeur);
    Network_Port_Changes_Pending_Set(wp_data->object_instance, true);
    return true;
}

/* BACnetLIST of BACnetVMACEntry : les nœuds que le hub connaît */
static int encode_table_vmac(uint8_t *apdu, int apdu_max)
{
    BACNET_VMAC_ENTRY entree;
    unsigned i;
    int len;
    int apdu_len = 0;

    for (i = 0; i < blll_hub_vmac_count(); i++) {
        if (!blll_hub_vmac_entry_by_index(i, &entree)) {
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

static int encode_ipv4(uint8_t *apdu, const uint8_t *adresse)
{
    BACNET_OCTET_STRING octets;

    octetstring_init(&octets, adresse, IPV4_TAILLE);
    return encode_application_octet_string(apdu, &octets);
}

/* Un élément de IP_DNS_Server, BACnetARRAY of OCTET STRING */
static int dns_element(
    uint32_t object_instance, BACNET_ARRAY_INDEX index, uint8_t *apdu)
{
    (void)object_instance;
    if (index >= Dns_Nombre) {
        return BACNET_STATUS_ERROR;
    }
    return encode_ipv4(apdu, Dns[index]);
}

/* Les propriétés propres au port BACnet/IP ; 0 et error_code inchangé
   pour une propriété que ce port n'a pas */
static int lire_bip(BACNET_READ_PROPERTY_DATA *rpdata, bool *trouvee)
{
    BACNET_IP_ADDRESS ip;
    BACNET_ADDRESS adresse;
    BACNET_OCTET_STRING octets;
    uint8_t masque[IPV4_TAILLE];
    uint32_t bits;
    uint8_t prefixe;
    uint8_t *apdu = rpdata->application_data;
    int len = 0;

    *trouvee = true;
    switch (rpdata->object_property) {
        case PROP_NETWORK_TYPE:
            len = encode_application_enumerated(apdu, PORT_TYPE_BIP);
            break;
        case PROP_MAC_ADDRESS:
            /* Adresse IP puis port UDP, 6 octets, en lecture seule
               (12.56, MAC_Address, p. 555) */
            bip_get_my_address(&adresse);
            octetstring_init(&octets, adresse.mac, adresse.mac_len);
            len = encode_application_octet_string(apdu, &octets);
            break;
        case PROP_APDU_LENGTH:
            len = encode_application_unsigned(apdu, MAX_APDU);
            break;
        case PROP_BACNET_IP_MODE:
            len = encode_application_enumerated(apdu, BACNET_IP_MODE_NORMAL);
            break;
        case PROP_IP_ADDRESS:
            bip_get_addr(&ip);
            len = encode_ipv4(apdu, ip.address);
            break;
        case PROP_BACNET_IP_UDP_PORT:
            len = encode_application_unsigned(apdu, bip_get_port());
            break;
        case PROP_IP_SUBNET_MASK:
            /* Le masque de l'interface, lu par bip_init */
            prefixe = bip_get_subnet_prefix();
            bits = prefixe ? 0xFFFFFFFFUL << (32U - prefixe) : 0;
            masque[0] = (uint8_t)(bits >> 24);
            masque[1] = (uint8_t)(bits >> 16);
            masque[2] = (uint8_t)(bits >> 8);
            masque[3] = (uint8_t)bits;
            len = encode_ipv4(apdu, masque);
            break;
        case PROP_IP_DEFAULT_GATEWAY:
            /* La route par défaut de l'interface, lue par bip_init dans la
               table de routage du noyau (bip-init.c:822-868) ; 0.0.0.0 si
               l'interface n'en a pas */
            bip_get_gateway_addr(&ip);
            len = encode_ipv4(apdu, ip.address);
            break;
        case PROP_IP_DNS_SERVER:
            len = bacnet_array_encode(rpdata->object_instance,
                rpdata->array_index, dns_element, Dns_Nombre, apdu,
                rpdata->application_data_len);
            if (len == BACNET_STATUS_ABORT) {
                rpdata->error_code =
                    ERROR_CODE_ABORT_SEGMENTATION_NOT_SUPPORTED;
            } else if (len == BACNET_STATUS_ERROR) {
                rpdata->error_class = ERROR_CLASS_PROPERTY;
                rpdata->error_code = ERROR_CODE_INVALID_ARRAY_INDEX;
            }
            break;
        default:
            *trouvee = false;
            break;
    }
    return len;
}

/* Les propriétés propres au port BLLL, comme le port du nœud */
static int lire_blll(BACNET_READ_PROPERTY_DATA *rpdata, bool *trouvee)
{
    BACNET_ADDRESS adresse;
    BACNET_OCTET_STRING octets;
    uint8_t *apdu = rpdata->application_data;
    int len = 0;

    *trouvee = true;
    switch (rpdata->object_property) {
        case PROP_NETWORK_TYPE:
            len = encode_application_enumerated(apdu, NETWORK_TYPE_BLLL);
            break;
        case PROP_MAC_ADDRESS:
            /* La VMAC du hub, l'instance du Device */
            blll_hub_get_my_address(&adresse);
            octetstring_init(&octets, adresse.mac, adresse.mac_len);
            len = encode_application_octet_string(apdu, &octets);
            break;
        case PROP_APDU_LENGTH:
            len = encode_application_unsigned(apdu, APDU_LENGTH_BLLL);
            break;
        case PROP_VIRTUAL_MAC_ADDRESS_TABLE:
            len = encode_table_vmac(apdu, rpdata->application_data_len);
            if (len == BACNET_STATUS_ABORT) {
                rpdata->error_code =
                    ERROR_CODE_ABORT_SEGMENTATION_NOT_SUPPORTED;
            }
            break;
        default:
            *trouvee = false;
            break;
    }
    return len;
}

/**
 * @brief Lit une propriété d'un Network Port, pour Device_Read_Property
 * qui a déjà vérifié l'instance, comme le device.c de bacnet-stack
 * (device.c:3536-3541)
 * @return la longueur encodée, ou BACNET_STATUS_ERROR / ABORT avec la
 * raison dans rpdata (tableau des résultats négatifs, 15.5.1.3)
 */
int Network_Port_Read_Property(BACNET_READ_PROPERTY_DATA *rpdata)
{
    BACNET_BIT_STRING bits;
    BACNET_CHARACTER_STRING chaine;
    uint32_t instance;
    bool bip;
    bool trouvee;
    uint8_t *apdu;
    int len = 0;

    if (rpdata == NULL || rpdata->application_data == NULL ||
        rpdata->application_data_len == 0) {
        return 0;
    }
    instance = rpdata->object_instance;
    bip = instance == INSTANCE_BIP;
    len = bip ? lire_bip(rpdata, &trouvee) : lire_blll(rpdata, &trouvee);
    if (trouvee) {
        return len;
    }
    apdu = rpdata->application_data;
    switch (rpdata->object_property) {
        case PROP_OBJECT_IDENTIFIER:
            len = encode_application_object_id(
                apdu, OBJECT_NETWORK_PORT, instance);
            break;
        case PROP_OBJECT_NAME:
            Network_Port_Object_Name(instance, &chaine);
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
        case PROP_PROTOCOL_LEVEL:
            len = encode_application_enumerated(
                apdu, BACNET_PROTOCOL_LEVEL_BACNET_APPLICATION);
            break;
        case PROP_NETWORK_NUMBER:
            len = encode_application_unsigned(
                apdu, Network_Port_Network_Number(instance));
            break;
        case PROP_NETWORK_NUMBER_QUALITY:
            /* Donné par le routeur au démarrage, non appris (12.56) */
            len = encode_application_enumerated(apdu, PORT_QUALITY_CONFIGURED);
            break;
        case PROP_CHANGES_PENDING:
            len = encode_application_boolean(
                apdu, Network_Port_Changes_Pending(instance));
            break;
        case PROP_LINK_SPEED:
            /* 0 : débit inconnu (12.56, p. 556) */
            len = encode_application_real(apdu, 0.0f);
            break;
        case PROP_PROPERTY_LIST:
            len = property_list_encode(
                rpdata, bip ? Proprietes_Bip : Proprietes_Blll, NULL, NULL);
            break;
        default:
            rpdata->error_class = ERROR_CLASS_PROPERTY;
            rpdata->error_code = ERROR_CODE_UNKNOWN_PROPERTY;
            len = BACNET_STATUS_ERROR;
            break;
    }
    return len;
}
