/*
 * internal.h - Functions shared by the modules of the bridge library.
 */
#ifndef BRIDGE_INTERNAL_H
#define BRIDGE_INTERNAL_H

#include "bridge.h"

/* history.c: entries and the last values sent */
uint32_t history_crc32(const uint8_t *data, size_t len);
struct bridge_entry *history_entry(
    struct bridge *b, uint32_t object_id, uint8_t property, bool create);

/* policy.c: order of the values waiting, by priority then by age */
size_t policy_order(struct bridge *b);

/* policy.c: true when the values have gathered enough to send a frame */
bool policy_ready(const struct bridge *b, uint64_t now_ms, size_t limit);

/* encode.c: one value of a frame */
uint8_t encode_age(uint64_t now_ms, uint64_t change_ms);
size_t encode_record(
    uint8_t *buf,
    size_t size,
    uint8_t age,
    uint32_t object_id,
    uint8_t property,
    const uint8_t *data,
    uint8_t len);

/* fragment.c: fills a frame with whole values */
size_t fragment_fill(
    struct bridge *b,
    uint64_t now_ms,
    size_t max_payload,
    uint8_t *buf,
    size_t size);

/* airtime.c: the airtime budget */
uint64_t airtime_budget_capacity(const struct bridge *b);
uint64_t airtime_budget_at(const struct bridge *b, uint64_t now_ms);
void airtime_budget_refill(struct bridge *b, uint64_t now_ms);
uint64_t airtime_cost(uint32_t airtime_us);

#endif /* BRIDGE_INTERNAL_H */
