/*
 * airtime.c - Time on air of a LoRaWAN uplink and the daily budget.
 *
 * Time on air after Semtech AN1200.13, for an uplink: explicit header,
 * CRC on, coding rate 4/5, 8 preamble symbols. The PHY payload adds 13
 * bytes of LoRaWAN to the application payload: MHDR 1, FHDR 7, FPort 1
 * and MIC 4.
 *
 * The budget is counted in units of 1/86400 microsecond: a budget of B ms
 * per day then refills by exactly B units per millisecond.
 */
#include "internal.h"

#define LORAWAN_OVERHEAD 13U
#define PREAMBLE_SYMBOLS_X4 49U /* 8 + 4.25 symbols, times 4 */
#define MS_PER_DAY 86400000U
#define UNITS_PER_US 86400U

uint32_t bridge_airtime_us(uint8_t sf, uint16_t bw_khz, size_t payload_len)
{
    uint32_t phy_len = (uint32_t)payload_len + LORAWAN_OVERHEAD;
    uint32_t symbol_us;
    uint32_t low_rate; /* low data rate optimization */
    int32_t numerator;
    int32_t denominator;
    uint32_t payload_symbols = 8;

    if ((sf < 7) || (sf > 12) || (bw_khz == 0)) {
        return 0;
    }
    symbol_us = ((uint32_t)1U << sf) * 1000U / bw_khz;
    low_rate = ((sf >= 11) && (bw_khz == 125)) ? 1U : 0U;
    numerator = (int32_t)(8U * phy_len) - (int32_t)(4U * sf) + 28 + 16;
    denominator = 4 * ((int32_t)sf - (int32_t)(2U * low_rate));
    if (numerator > 0) {
        payload_symbols +=
            (uint32_t)((numerator + denominator - 1) / denominator) * 5U;
    }
    return ((PREAMBLE_SYMBOLS_X4 * symbol_us) / 4U) +
        (payload_symbols * symbol_us);
}

uint64_t airtime_cost(uint32_t airtime_us)
{
    return (uint64_t)airtime_us * UNITS_PER_US;
}

uint64_t airtime_budget_capacity(const struct bridge *b)
{
    return (uint64_t)b->cfg.budget_ms_per_day * 1000U * UNITS_PER_US;
}

/* The budget at now_ms, refilled since the last update, without storing it. */
uint64_t airtime_budget_at(const struct bridge *b, uint64_t now_ms)
{
    uint64_t capacity = airtime_budget_capacity(b);
    uint64_t elapsed = 0;
    uint64_t budget;

    if (now_ms > b->budget_updated_ms) {
        elapsed = now_ms - b->budget_updated_ms;
    }
    if (elapsed > MS_PER_DAY) {
        elapsed = MS_PER_DAY;
    }
    budget = b->budget + (elapsed * b->cfg.budget_ms_per_day);
    return (budget > capacity) ? capacity : budget;
}

void airtime_budget_refill(struct bridge *b, uint64_t now_ms)
{
    b->budget = airtime_budget_at(b, now_ms);
    if (now_ms > b->budget_updated_ms) {
        b->budget_updated_ms = now_ms;
    }
}
