/**
 * @file
 * @brief L'horloge du Device sur la NUCLEO-F446RE, à la place de
 * ports/linux/datetime-init.c de bacnet-stack, qui lit l'horloge de Linux :
 * la dernière heure reçue, plus le temps écoulé depuis, compté par mstimer
 * (SysTick, 1 ms).
 *
 * - Au démarrage, sans heure connue : 1990-01-01 00:00:00.00, puis l'horloge
 *   avance (135-2020 12.11, Local_Time et Local_Date : « the clock shall be
 *   initialized to the time 00:00:00.00 », « to a date on or before
 *   January 1, 1990 and the device shall commence tracking »).
 * - datetime_timesync : l'heure reçue, celle du réseau LoRaWAN (UTC) ou
 *   celle d'une TimeSynchronization (heure locale), devient la référence
 *   telle quelle : la carte n'a pas de fuseau, UTC_Offset vaut 0.
 * - Le temps écoulé est compté sur 32 bits (mstimer_now) : une heure reçue
 *   tient 49 jours. Le nœud la redemande au réseau chaque jour
 *   (BLLL_HEURE_PERIODE, lib/blll/blll.c), et un client peut la redonner.
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include <stdbool.h>
#include <stdint.h>

#include "bacnet/datetime.h"
#include "bacnet/basic/sys/mstimer.h"

/* La référence : 1990-01-01 00:00:00.00 au démarrage (mstimer à 0) */
static BACNET_DATE_TIME Reference = {
    { 1990, 1, 1, BACNET_WEEKDAY_MONDAY }, { 0, 0, 0, 0 }
};
static unsigned long Reference_Ms;

void datetime_init(void)
{
}

/* L'heure reçue, sans tenir compte de utc : pas de fuseau sur la carte */
void datetime_timesync(BACNET_DATE *bdate, BACNET_TIME *btime, bool utc)
{
    BACNET_DATE date;
    BACNET_TIME heure;

    (void)utc;
    /* Ce qui n'est pas donné garde sa valeur courante */
    if (!datetime_local(&date, &heure, NULL, NULL)) {
        return;
    }
    if (bdate) {
        date = *bdate;
    }
    if (btime) {
        heure = *btime;
    }
    datetime_set(&Reference, &date, &heure);
    Reference_Ms = mstimer_now();
}

bool datetime_local(BACNET_DATE *bdate, BACNET_TIME *btime,
    int16_t *utc_offset_minutes, bool *dst_active)
{
    BACNET_DATE_TIME maintenant = Reference;
    /* Sur 32 bits, juste même après un tour de mstimer_now */
    unsigned long ecoule = mstimer_now() - Reference_Ms;

    datetime_add_seconds(&maintenant, (int32_t)(ecoule / 1000UL));
    datetime_add_milliseconds(&maintenant, (int32_t)(ecoule % 1000UL));
    if (bdate) {
        *bdate = maintenant.date;
    }
    if (btime) {
        *btime = maintenant.time;
    }
    if (utc_offset_minutes) {
        *utc_offset_minutes = 0;
    }
    if (dst_active) {
        *dst_active = false;
    }
    return true;
}

bool datetime_utc_offset_minutes_set(int16_t minutes)
{
    (void)minutes;
    return false;
}
