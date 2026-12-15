/*
 * policy.c - Order in which the values waiting go out.
 *
 * priority = base + frames skipped / aging_frames
 * The base is 2 for alarms and faults, 0 for the rest. A value gains one
 * level every aging_frames frames sent without it: counting frames, not
 * minutes, makes the rule behave the same at every spreading factor.
 * At equal priority, the value waiting the longest goes first.
 *
 * Before a frame, the values gather: the frame goes when it is full, when
 * no new value arrived for gather_quiet_ms, or gather_max_ms after the
 * first value waiting. A burst of values thus fills its frames, and a
 * change alone waits only for the silence.
 */
#include "internal.h"

#define PROP_EVENT_STATE 36U
#define PROP_STATUS_FLAGS 111U
#define BASE_ALARM 2U
#define BASE_NORMAL 0U

static uint32_t base_priority(uint8_t property)
{
    if ((property == PROP_STATUS_FLAGS) || (property == PROP_EVENT_STATE)) {
        return BASE_ALARM;
    }
    return BASE_NORMAL;
}

/* True if candidate a goes out before candidate b. */
static bool goes_before(
    const struct bridge_candidate *a, const struct bridge_candidate *b)
{
    if (a->priority != b->priority) {
        return a->priority > b->priority;
    }
    return a->seq < b->seq;
}

static uint64_t elapsed(uint64_t now_ms, uint64_t since_ms)
{
    return (now_ms > since_ms) ? (now_ms - since_ms) : 0;
}

bool policy_ready(const struct bridge *b, uint64_t now_ms, size_t limit)
{
    const struct bridge_entry *entry;
    uint64_t oldest_ms = UINT64_MAX;
    size_t bytes = 0;
    size_t record;
    size_t i;

    if ((b->cfg.gather_quiet_ms == 0) && (b->cfg.gather_max_ms == 0)) {
        return true;
    }
    for (i = 0; i < b->entry_count; i++) {
        entry = &b->entries[i];
        if (!entry->pending || entry->in_flight) {
            continue;
        }
        record = BRIDGE_RECORD_HEADER + (size_t)entry->len;
        if (record <= limit) {
            bytes += record;
        }
        if (entry->queued_ms < oldest_ms) {
            oldest_ms = entry->queued_ms;
        }
    }
    if (oldest_ms == UINT64_MAX) {
        return false; /* nothing waits */
    }
    if (bytes + BRIDGE_RECORD_HEADER > limit) {
        return true; /* full: no room left for one more value */
    }
    if ((b->cfg.gather_quiet_ms > 0) &&
        (elapsed(now_ms, b->last_value_ms) >= b->cfg.gather_quiet_ms)) {
        return true;
    }
    return (b->cfg.gather_max_ms > 0) &&
        (elapsed(now_ms, oldest_ms) >= b->cfg.gather_max_ms);
}

/* Fills b->order with the values waiting, first to go out first. */
size_t policy_order(struct bridge *b)
{
    struct bridge_candidate candidate;
    const struct bridge_entry *entry;
    size_t count = 0;
    size_t i;
    size_t j;

    for (i = 0; i < b->entry_count; i++) {
        entry = &b->entries[i];
        if (!entry->pending || entry->in_flight) {
            continue;
        }
        candidate.priority = base_priority(entry->property) +
            (entry->skipped / b->cfg.aging_frames);
        candidate.seq = entry->pending_seq;
        candidate.index = (uint16_t)i;
        /* insertion sort: the queue is short and the order must be exact */
        j = count;
        while ((j > 0) && goes_before(&candidate, &b->order[j - 1])) {
            b->order[j] = b->order[j - 1];
            j--;
        }
        b->order[j] = candidate;
        count++;
    }
    return count;
}
