/*
 * bridge.c - Entry points of the bridge library.
 */
#include "internal.h"

#include <string.h>

#define SAVE_MAGIC "BRG1"
#define SAVE_VERSION 1U
#define SAVE_HEADER 20U
#define SAVE_ENTRY 10U

void bridge_init(
    struct bridge *b, const struct bridge_config *cfg, uint64_t now_ms)
{
    memset(b, 0, sizeof(*b));
    b->cfg = *cfg;
    if (b->cfg.aging_frames == 0) {
        b->cfg.aging_frames = 1;
    }
    b->budget = airtime_budget_capacity(b);
    b->budget_updated_ms = now_ms;
}

enum bridge_result bridge_on_value(
    struct bridge *b, const struct bridge_value *value, uint64_t now_ms)
{
    struct bridge_entry *entry;
    uint32_t crc;
    bool expected_known;
    uint32_t expected_crc;

    if (value->property > BRIDGE_PROPERTY_MAX) {
        return BRIDGE_BAD_PROPERTY;
    }
    if (value->len > BRIDGE_VALUE_MAX) {
        return BRIDGE_TOO_LONG;
    }
    entry = history_entry(b, value->object_id, (uint8_t)value->property, true);
    if (!entry) {
        return BRIDGE_TABLE_FULL;
    }
    crc = history_crc32(value->data, value->len);

    /* the value the server will have: the one in flight, else the last sent */
    expected_known = entry->in_flight || entry->sent_known;
    expected_crc = entry->in_flight ? entry->in_flight_crc : entry->sent_crc;

    memcpy(entry->data, value->data, value->len);
    entry->len = (uint8_t)value->len;
    entry->pending_crc = crc;
    entry->t_ms = value->t_ms;
    if (expected_known && (crc == expected_crc)) {
        /* back to the value the server has: nothing more to send. A value
         * in flight stays queued, in case its frame fails. */
        if (!entry->in_flight) {
            entry->pending = false;
        }
        return BRIDGE_UNCHANGED;
    }
    if (!entry->pending) {
        entry->pending = true;
        entry->pending_seq = b->next_seq++;
        entry->queued_ms = now_ms;
    }
    b->last_value_ms = now_ms;
    return BRIDGE_QUEUED;
}

static void cancel_frame(struct bridge *b)
{
    size_t i;

    for (i = 0; i < b->entry_count; i++) {
        b->entries[i].in_flight = false;
    }
}

size_t bridge_next_frame(
    struct bridge *b,
    uint64_t now_ms,
    const struct bridge_radio *radio,
    uint8_t *buf,
    size_t size,
    uint8_t *fport)
{
    size_t limit;
    size_t used;
    uint32_t airtime;

    if (b->frame_in_flight || !radio || (radio->max_payload == 0)) {
        return 0;
    }
    limit = (radio->max_payload < size) ? radio->max_payload : size;
    if (!policy_ready(b, now_ms, limit)) {
        return 0; /* the values are still gathering */
    }
    airtime_budget_refill(b, now_ms);
    used = fragment_fill(b, now_ms, radio->max_payload, buf, size);
    if (used == 0) {
        return 0;
    }
    airtime = bridge_airtime_us(radio->sf, radio->bw_khz, used);
    if ((airtime == 0) || (b->budget < airtime_cost(airtime))) {
        /* not enough budget: wait, the values stay in the queue */
        cancel_frame(b);
        return 0;
    }
    b->frame_in_flight = true;
    b->frame_seq = b->next_seq;
    b->frame_airtime_us = airtime;
    *fport = BRIDGE_FPORT_V1;
    return used;
}

void bridge_on_tx_result(struct bridge *b, uint64_t now_ms, bool sent)
{
    struct bridge_entry *entry;
    uint64_t cost;
    size_t i;

    if (!b->frame_in_flight) {
        return;
    }
    b->frame_in_flight = false;
    for (i = 0; i < b->entry_count; i++) {
        entry = &b->entries[i];
        if (entry->in_flight) {
            entry->in_flight = false;
            if (!sent) {
                continue; /* still pending, goes out in a next frame */
            }
            entry->sent_known = true;
            entry->sent_crc = entry->in_flight_crc;
            entry->skipped = 0;
            if (entry->pending_crc == entry->in_flight_crc) {
                entry->pending = false;
            } else {
                /* a newer value arrived meanwhile: it waits from now on */
                entry->pending_seq = b->next_seq++;
                entry->queued_ms = now_ms;
            }
        } else if (sent && entry->pending &&
                   (entry->pending_seq < b->frame_seq)) {
            entry->skipped++;
        }
    }
    if (sent) {
        airtime_budget_refill(b, now_ms);
        cost = airtime_cost(b->frame_airtime_us);
        b->budget = (b->budget > cost) ? (b->budget - cost) : 0;
        b->frames_sent++;
    }
}

void bridge_get_stats(
    const struct bridge *b, uint64_t now_ms, struct bridge_stats *stats)
{
    size_t i;

    memset(stats, 0, sizeof(*stats));
    stats->keys = b->entry_count;
    for (i = 0; i < b->entry_count; i++) {
        if (b->entries[i].pending) {
            stats->pending++;
        }
    }
    stats->frames_sent = b->frames_sent;
    stats->values_dropped = b->values_dropped;
    stats->budget_ms =
        (uint32_t)(airtime_budget_at(b, now_ms) / airtime_cost(1000U));
}

/* --- Saving across a restart: little endian, fixed layout ------------- */

static void put_u32(uint8_t *buf, uint32_t value)
{
    buf[0] = (uint8_t)value;
    buf[1] = (uint8_t)(value >> 8);
    buf[2] = (uint8_t)(value >> 16);
    buf[3] = (uint8_t)(value >> 24);
}

static uint32_t get_u32(const uint8_t *buf)
{
    return (uint32_t)buf[0] | ((uint32_t)buf[1] << 8) |
        ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 24);
}

/*
 * magic "BRG1", version, 3 reserved bytes, budget on 8 bytes, count on 4,
 * then per entry: object 4, property 1, flags 1, CRC of the value sent 4.
 */
size_t bridge_save(const struct bridge *b, uint8_t *buf, size_t size)
{
    uint32_t count = 0;
    size_t used = SAVE_HEADER;
    const struct bridge_entry *entry;
    size_t i;

    for (i = 0; i < b->entry_count; i++) {
        if (b->entries[i].sent_known) {
            count++;
        }
    }
    if (size < SAVE_HEADER + ((size_t)count * SAVE_ENTRY)) {
        return 0;
    }
    memset(buf, 0, SAVE_HEADER);
    memcpy(buf, SAVE_MAGIC, 4);
    buf[4] = SAVE_VERSION;
    put_u32(&buf[8], (uint32_t)b->budget);
    put_u32(&buf[12], (uint32_t)(b->budget >> 32));
    put_u32(&buf[16], count);
    for (i = 0; i < b->entry_count; i++) {
        entry = &b->entries[i];
        if (!entry->sent_known) {
            continue;
        }
        put_u32(&buf[used], entry->object_id);
        buf[used + 4] = entry->property;
        buf[used + 5] = 1; /* flags: a value was sent */
        put_u32(&buf[used + 6], entry->sent_crc);
        used += SAVE_ENTRY;
    }
    return used;
}

bool bridge_load(
    struct bridge *b, const uint8_t *buf, size_t size, uint64_t now_ms)
{
    struct bridge_entry *entry;
    uint64_t budget;
    uint32_t count;
    size_t used = SAVE_HEADER;
    uint32_t i;

    if ((size < SAVE_HEADER) || (memcmp(buf, SAVE_MAGIC, 4) != 0) ||
        (buf[4] != SAVE_VERSION)) {
        return false;
    }
    count = get_u32(&buf[16]);
    if ((count > BRIDGE_KEYS_MAX) ||
        (size != SAVE_HEADER + ((size_t)count * SAVE_ENTRY))) {
        return false;
    }
    budget = (uint64_t)get_u32(&buf[8]) | ((uint64_t)get_u32(&buf[12]) << 32);
    for (i = 0; i < count; i++) {
        entry = history_entry(b, get_u32(&buf[used]), buf[used + 4], true);
        if (!entry) {
            return false;
        }
        entry->sent_known = (buf[used + 5] & 1U) != 0;
        entry->sent_crc = get_u32(&buf[used + 6]);
        used += SAVE_ENTRY;
    }
    /* the monotonic clock may have restarted: refill from now on */
    b->budget = (budget < airtime_budget_capacity(b)) ?
        budget :
        airtime_budget_capacity(b);
    b->budget_updated_ms = now_ms;
    return true;
}
