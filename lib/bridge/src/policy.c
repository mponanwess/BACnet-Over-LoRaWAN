/*
 * policy.c - Order in which the values waiting go out.
 *
 * priority = base + frames skipped / aging_frames
 * The base is 2 for alarms and faults, 0 for the rest. A value gains one
 * level every aging_frames frames sent without it: counting frames, not
 * minutes, makes the rule behave the same at every spreading factor.
 * At equal priority, the value waiting the longest goes first.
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
