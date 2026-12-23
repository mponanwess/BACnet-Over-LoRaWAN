/**
 * @file
 * @brief Les datalink_* de bacnet-stack côté client (bacwi, bacrp), vers la
 * fonction de hub. À part de hub.c pour qu'un programme qui a ses propres
 * datalink_*, comme le routeur, puisse lier blll-hub sans ce fichier.
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <stdbool.h>
#include <stdint.h>

#include "bacnet/bacdef.h"
#include "bacnet/datalink/datalink.h"
#include "bacnet/npdu.h"

#include "hub.h"

/* bacnet-stack, compilé avec BACDL_CUSTOM, appelle ces fonctions depuis
   les clients (bacwi, bacrp) */
bool datalink_init(const char *ifname)
{
    return blll_hub_init(ifname);
}

int datalink_send_pdu(BACNET_ADDRESS *dest, BACNET_NPDU_DATA *npdu_data,
    uint8_t *pdu, unsigned pdu_len)
{
    return blll_hub_send_pdu(dest, npdu_data, pdu, pdu_len);
}

uint16_t datalink_receive(BACNET_ADDRESS *src, uint8_t *pdu, uint16_t max_pdu,
    unsigned timeout)
{
    return blll_hub_receive(src, pdu, max_pdu, timeout);
}

void datalink_get_broadcast_address(BACNET_ADDRESS *dest)
{
    blll_hub_get_broadcast_address(dest);
}

void datalink_get_my_address(BACNET_ADDRESS *my_address)
{
    blll_hub_get_my_address(my_address);
}

void datalink_maintenance_timer(uint16_t seconds)
{
    blll_hub_maintenance_timer(seconds);
}

void datalink_cleanup(void)
{
    /* Rien à libérer : la table et la place de réception sont statiques */
}
