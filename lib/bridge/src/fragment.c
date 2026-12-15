/*
 * fragment.c - Fills a frame with whole values.
 *
 * The values are taken in the order of policy.c, and each one that still
 * fits is added. A value that cannot fit even alone in a frame at the
 * current rate is dropped: it will go out at its next change, if the rate
 * allows it. Splitting a value across frames is left for a later version.
 */
#include "internal.h"

size_t fragment_fill(
    struct bridge *b,
    uint64_t now_ms,
    size_t max_payload,
    uint8_t *buf,
    size_t size)
{
    struct bridge_entry *entry;
    size_t limit = (max_payload < size) ? max_payload : size;
    size_t count = policy_order(b);
    size_t used = 0;
    size_t record;
    size_t i;

    for (i = 0; i < count; i++) {
        entry = &b->entries[b->order[i].index];
        record = BRIDGE_RECORD_HEADER + (size_t)entry->len;
        if (record > limit) {
            entry->pending = false;
            b->values_dropped++;
            if (b->cfg.on_drop) {
                b->cfg.on_drop(
                    entry->object_id, entry->property, entry->len,
                    b->cfg.context);
            }
            continue;
        }
        if (used + record > limit) {
            continue;
        }
        used += encode_record(
            &buf[used], limit - used, encode_age(now_ms, entry->t_ms),
            entry->object_id, entry->property, entry->data, entry->len);
        entry->in_flight = true;
        entry->in_flight_crc = entry->pending_crc;
    }
    return used;
}
