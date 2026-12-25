/* Copie de apps/noeud/main.c : sur la carte, main est celui de Src/main.c,
   qui appelle celui du nœud sous le nom noeud_main */
#define main noeud_main

/**
 * @file
 * @brief noeud : un Device BACnet sur la couche de liaison BLLL.
 *
 * Adapté de apps/server-mini de bacnet-stack 1.8.0, réduit à ce que le nœud
 * utilise : le I-Am de démarrage, Who-Is, Who-Has, ReadProperty,
 * ReadPropertyMultiple (h_rpm.c, copie corrigée), WriteProperty (la
 * sortie, sortie.c, et son planning), le Reject des autres services
 * confirmés, et l'annonce régulière de la BLLL. Avec NOEUD_HEURE,
 * TimeSynchronization (16.7) règle l'horloge du Device (DM-TS-B, K.5.12) :
 * sous Linux, un décalage sur l'horloge du système (datetime-init.c de
 * bacnet-stack), sans la changer ; sur le STM32, apps/noeud-stm32/horloge.c.
 * Avant, au réveil, l'heure du réseau LoRaWAN la règle en UTC : la
 * bibliothèque la fait demander par l'accès (DeviceTimeReq, TS001-1.0.4
 * §5.9, p. 41), sans routeur. Le Schedule de la sortie (planning.c) suit
 * cette horloge, avec ses jours particuliers et le Calendar 1
 * (calendrier.c).
 *
 * Usage : noeud <instance> [nom]   (par défaut : 1, noeud-<instance>)
 * Variable d'environnement : NOEUD_ANNONCE_TTL, durée de vie de l'annonce en
 * secondes, de 2 à 65535 (par défaut BLLL_ANNONCE_TTL), comme
 * BACNET_BBMD_TIMETOLIVE pour dlenv
 *
 * Fichier d'origine :
 * @author Ben Bartling ben.bartling@gmail.com
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2025
 * @copyright SPDX-License-Identifier: MIT
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "bacnet/bacdef.h"
#include "bacnet/datetime.h"
#include "bacnet/basic/npdu/h_npdu.h"
#include "bacnet/basic/object/device.h"
#include "bacnet/basic/services.h"
#include "bacnet/basic/sys/debug.h"
#include "bacnet/basic/sys/mstimer.h"
#include "bacnet/datalink/datalink.h"

#include "blll.h"
#include "sortie.h"
#if defined(NOEUD_HEURE)
#include "calendrier.h"
#include "planning.h"
#endif

/* Un seul tampon, comme dans server-mini */
static uint8_t Rx_Buf[MAX_MPDU];

#if defined(NOEUD_HEURE)
/* Rappel de handler_timesync (h_ts.c), après le décodage et la
   vérification de la date et de l'heure reçues : Local_Time et Local_Date
   suivent désormais l'heure reçue (12.11, p. 225) */
static void heure_recue(BACNET_DATE *date, BACNET_TIME *heure, bool utc)
{
    datetime_timesync(date, heure, utc);
    debug_printf("noeud: heure reçue %04u-%02u-%02u %02u:%02u:%02u.%02u%s\n",
        (unsigned)date->year, (unsigned)date->month, (unsigned)date->day,
        (unsigned)heure->hour, (unsigned)heure->min, (unsigned)heure->sec,
        (unsigned)heure->hundredths, utc ? " UTC" : "");
}

/* Rappel de la bibliothèque : l'heure du réseau LoRaWAN, en UTC, chargée
   telle quelle ; une TimeSynchronization la remplace ensuite */
static void heure_reseau(BACNET_DATE *date, BACNET_TIME *heure)
{
    debug_printf("noeud: heure du réseau LoRaWAN\n");
    heure_recue(date, heure, true);
}
#endif

int main(int argc, char *argv[])
{
    BACNET_ADDRESS src = { 0 };
    unsigned long instance = 1;
    char nom_par_defaut[MAX_DEV_NAME_LEN + 1];
    const char *nom = nom_par_defaut;
    const char *texte;
    char *fin;
    unsigned long ttl;
    struct mstimer tache_seconde;
    uint16_t pdu_len;

    if (argc > 1) {
        instance = strtoul(argv[1], &fin, 10);
        /* Un nombre décimal entier, de 0 à 4194302 (12.1.1) ; un nombre
           trop grand donne ULONG_MAX, refusé lui aussi */
        if (fin == argv[1] || *fin != '\0' ||
            instance >= BACNET_MAX_INSTANCE) {
            debug_printf("noeud: instance %s invalide (12.1.1)\n", argv[1]);
            return EXIT_FAILURE;
        }
    }
    mstimer_init();
    /* Avant le nom du Device, qui doit différer du sien (12.1.1.2) */
    if (!sortie_init()) {
        debug_printf("noeud: Binary Output %u impossible à créer\n",
            SORTIE_INSTANCE);
        return EXIT_FAILURE;
    }
#if defined(NOEUD_HEURE)
    /* Le Calendar et le planning de la sortie, avant le nom du Device eux
       aussi */
    if (!calendrier_init()) {
        debug_printf("noeud: Calendar %u impossible à créer\n",
            CALENDRIER_INSTANCE);
        return EXIT_FAILURE;
    }
    if (!planning_init()) {
        debug_printf("noeud: Schedule %u impossible à créer\n",
            PLANNING_INSTANCE);
        return EXIT_FAILURE;
    }
#endif
    if (!Device_Set_Object_Instance_Number((uint32_t)instance)) {
        debug_printf("noeud: instance %lu invalide (12.1.1)\n", instance);
        return EXIT_FAILURE;
    }
    /* Le nom par défaut est unique dès que l'instance l'est (12.1.1.4) */
    snprintf(nom_par_defaut, sizeof(nom_par_defaut), "noeud-%lu", instance);
    if (argc > 2) {
        nom = argv[2];
    }
    if (!Device_Object_Name_ANSI_Init(nom)) {
        debug_printf("noeud: nom invalide : 1 à %u caractères imprimables "
                     "(12.1.1.2), différent de celui du Network Port "
                     "(12.56)\n",
            (unsigned)MAX_DEV_NAME_LEN);
        return EXIT_FAILURE;
    }
    debug_printf("noeud: Device %lu, nom %s\n", instance, nom);
    /* Lue avant datalink_init, comme dlenv lit BACNET_BBMD_TIMETOLIVE
       (dlenv.c:160) ; absente : la valeur par défaut de la BLLL */
    texte = getenv("NOEUD_ANNONCE_TTL");
    if (texte != NULL) {
        ttl = strtoul(texte, &fin, 10);
        if (*texte == '\0' || *fin != '\0' || ttl > UINT16_MAX ||
            !blll_annonce_ttl_set((uint16_t)ttl)) {
            debug_printf("noeud: NOEUD_ANNONCE_TTL invalide, 2 à 65535 "
                         "secondes attendues\n");
            return EXIT_FAILURE;
        }
    }
    /* Les gestionnaires de bacnet-stack, comme server-mini (main.c:282-287),
       mais le I-Am répond au seul demandeur (16.10.4, point 4) */
    apdu_set_unconfirmed_handler(
        SERVICE_UNCONFIRMED_WHO_IS, handler_who_is_unicast);
    apdu_set_unconfirmed_handler(SERVICE_UNCONFIRMED_WHO_HAS, handler_who_has);
    apdu_set_confirmed_handler(
        SERVICE_CONFIRMED_READ_PROPERTY, handler_read_property);
    /* Un objet entier en une seule requête, donc en un seul downlink,
       au lieu d'une requête par propriété */
    apdu_set_confirmed_handler(SERVICE_CONFIRMED_READ_PROP_MULTIPLE,
        handler_read_property_multiple);
    apdu_set_confirmed_handler(
        SERVICE_CONFIRMED_WRITE_PROPERTY, handler_write_property);
#if defined(NOEUD_HEURE)
    /* L'heure locale d'un client, ou du routeur s'il la donne (DM-TS-B :
       TimeSynchronization seulement, K.5.12, p. 1107) */
    apdu_set_unconfirmed_handler(
        SERVICE_UNCONFIRMED_TIME_SYNCHRONIZATION, handler_timesync);
    handler_timesync_set_callback_set(heure_recue);
    /* Demandée au réseau avec chaque trame, jusqu'à la réponse */
    blll_heure_set_callback(heure_reseau);
#endif
    apdu_set_unrecognized_service_handler_handler(handler_unrecognized_service);
    if (!datalink_init(NULL)) {
        return EXIT_FAILURE;
    }
    /* La bibliothèque le garde jusqu'au join */
    Send_I_Am(&Rx_Buf[0]);
    mstimer_set(&tache_seconde, 1000);
    for (;;) {
        pdu_len = datalink_receive(&src, &Rx_Buf[0], MAX_MPDU, 1000);
        if (pdu_len > 0) {
            npdu_handler(&src, &Rx_Buf[0], pdu_len);
        }
        /* Tâche d'une seconde, comme bacnet_basic.c:315-323 ; mstimer_reset
           avance d'un intervalle, sans dérive (mstimer.c:108) */
        if (mstimer_expired(&tache_seconde)) {
            mstimer_reset(&tache_seconde);
            datalink_maintenance_timer(1);
#if defined(NOEUD_HEURE)
            planning_tache();
#endif
        }
        /* Juste après une écriture éventuelle, du réseau ou du planning */
        sortie_tache();
    }
}
