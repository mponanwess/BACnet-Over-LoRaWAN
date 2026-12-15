/*
 * bridge.h - Core of the BACnet to LoRaWAN bridge: the orchestrator logic.
 *
 * The library receives the values read from the controller and builds the
 * LoRaWAN frames. It keeps:
 *   - the last value sent by radio for each object and property, so that a
 *     value the server already has is never sent again;
 *   - a queue with one place per object and property: a newer value
 *     replaces the one waiting. Alarms go first, and a value gains priority
 *     with every frame sent without it, so that none waits forever;
 *   - an airtime budget per day, refilled continuously;
 *   - a short gathering before each frame: it goes when it is full, when
 *     no new value arrived for gather_quiet_ms, or gather_max_ms after the
 *     first value waiting.
 * It does no I/O, no dynamic allocation and no system calls, so that the
 * same code runs in the orchestrator service and on the target
 * microcontroller. Frame format, version 1 on FPort 1: docs/interfaces.md.
 */
#ifndef BRIDGE_H
#define BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BRIDGE_FPORT_V1 1
#define BRIDGE_KEYS_MAX 1024 /* objects and properties tracked */
#define BRIDGE_VALUE_MAX 255 /* longest value: its length takes 1 byte */
#define BRIDGE_PROPERTY_MAX 255 /* the property takes 1 byte in version 1 */
#define BRIDGE_RECORD_HEADER 7 /* age, object, property, length */
#define BRIDGE_AGE_MAX 255 /* minutes; 255 means 255 or more */

struct bridge_config {
    uint32_t budget_ms_per_day; /* airtime budget, 30000 on TTN */
    uint32_t aging_frames; /* priority +1 every N frames sent without it */
    uint32_t gather_quiet_ms; /* send after this silence; 0: no such rule */
    uint32_t gather_max_ms; /* send at the latest this long after the first
                               value waiting; 0: no such rule. Both 0: no
                               gathering at all */
    /* optional: a value too long for a frame at the current rate */
    void (*on_drop)(uint32_t object_id, uint8_t property, size_t len,
                    void *context);
    void *context;
};

/* A value read from the controller. */
struct bridge_value {
    uint32_t object_id; /* BACnet object identifier: type << 22 | instance */
    uint32_t property; /* BACnet property identifier */
    const uint8_t *data; /* value, BACnet encoding, tags included */
    size_t len;
    uint64_t t_ms; /* monotonic time of the change */
};

/* The radio at the time the frame is built. */
struct bridge_radio {
    uint8_t sf; /* spreading factor, 7 to 12 */
    uint16_t bw_khz; /* bandwidth: 125, 250 or 500 */
    size_t max_payload; /* largest frame at this data rate */
};

enum bridge_result {
    BRIDGE_QUEUED, /* the value waits for a frame */
    BRIDGE_UNCHANGED, /* the server has, or will have, this value */
    BRIDGE_BAD_PROPERTY, /* property above 255: not in format version 1 */
    BRIDGE_TOO_LONG, /* value longer than BRIDGE_VALUE_MAX */
    BRIDGE_TABLE_FULL /* no place left for a new object and property */
};

struct bridge_stats {
    size_t keys; /* objects and properties tracked */
    size_t pending; /* values waiting for a frame */
    uint32_t frames_sent;
    uint32_t values_dropped; /* too long for a frame at the current rate */
    uint32_t budget_ms; /* airtime budget left */
};

/* --- Internal state: allocate it, but do not touch its fields --------- */

struct bridge_entry {
    uint32_t object_id;
    uint8_t property;
    bool sent_known; /* a value of this key was sent */
    uint32_t sent_crc; /* CRC-32 of the last value sent */
    bool pending; /* a value waits for a frame */
    uint32_t pending_crc;
    uint32_t pending_seq; /* order of arrival in the queue: older first */
    uint32_t skipped; /* frames sent while it waited without it */
    uint64_t t_ms; /* change time of the waiting value */
    uint64_t queued_ms; /* arrival of the waiting value in the queue */
    bool in_flight; /* carried by the frame being sent */
    uint32_t in_flight_crc;
    uint8_t len;
    uint8_t data[BRIDGE_VALUE_MAX];
};

struct bridge_candidate {
    uint32_t priority;
    uint32_t seq;
    uint16_t index;
};

struct bridge {
    struct bridge_config cfg;
    struct bridge_entry entries[BRIDGE_KEYS_MAX];
    size_t entry_count;
    uint32_t next_seq;
    uint64_t budget; /* airtime left, in units of 1/86400 microsecond */
    uint64_t budget_updated_ms;
    uint64_t last_value_ms; /* arrival of the last new value */
    bool frame_in_flight;
    uint32_t frame_seq; /* next_seq when the frame was built */
    uint32_t frame_airtime_us;
    uint32_t frames_sent;
    uint32_t values_dropped;
    struct bridge_candidate order[BRIDGE_KEYS_MAX]; /* scratch space */
};

/* --- Functions --------------------------------------------------------- */

/* Starts with an empty queue and a full airtime budget. */
void bridge_init(
    struct bridge *b, const struct bridge_config *cfg, uint64_t now_ms);

/* A value read from the controller, arrived at now_ms. */
enum bridge_result bridge_on_value(
    struct bridge *b, const struct bridge_value *value, uint64_t now_ms);

/*
 * Builds the next frame for the current radio, when the radio is free.
 * Returns its length, or 0 if there is nothing to send, if a frame is
 * already being sent, if the values are still gathering or if the airtime
 * budget does not cover it.
 */
size_t bridge_next_frame(
    struct bridge *b,
    uint64_t now_ms,
    const struct bridge_radio *radio,
    uint8_t *buf,
    size_t size,
    uint8_t *fport);

/* The radio reports whether the last frame was actually sent. */
void bridge_on_tx_result(struct bridge *b, uint64_t now_ms, bool sent);

/* Time on air of an uplink with this payload, in microseconds. */
uint32_t bridge_airtime_us(uint8_t sf, uint16_t bw_khz, size_t payload_len);

void bridge_get_stats(
    const struct bridge *b, uint64_t now_ms, struct bridge_stats *stats);

/*
 * Exports the state to keep across a restart: the last values sent and the
 * airtime budget. Returns the length written, or 0 if size is too small.
 */
size_t bridge_save(const struct bridge *b, uint8_t *buf, size_t size);

/* Reads a state written by bridge_save(), after bridge_init(). */
bool bridge_load(
    struct bridge *b, const uint8_t *buf, size_t size, uint64_t now_ms);

/* Size of the buffer bridge_save() may need. */
#define BRIDGE_SAVE_MAX (20 + (10 * BRIDGE_KEYS_MAX))

#endif /* BRIDGE_H */
