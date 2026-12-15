/*
 * support.h - Helpers shared by the tests of the bridge library.
 */
#ifndef BRIDGE_TEST_SUPPORT_H
#define BRIDGE_TEST_SUPPORT_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "bridge.h"

#define OBJECT_ANALOG_VALUE 2U
#define PROP_PRESENT_VALUE 85U
#define PROP_STATUS_FLAGS 111U
#define MINUTE_MS 60000U

/* Radios of EU868: SF12 and SF9 at 125 kHz, SF7 at 125 kHz */
static const struct bridge_radio RADIO_SF12 = { 12, 125, 51 };
static const struct bridge_radio RADIO_SF9 = { 9, 125, 115 };
static const struct bridge_radio RADIO_SF7 = { 7, 125, 222 };

static inline uint32_t object_id(uint32_t type, uint32_t instance)
{
    return (type << 22) | instance;
}

/* BACnet REAL: application tag 4, length 4, IEEE 754, big endian. */
static inline size_t encode_real(uint8_t *buf, float value)
{
    uint32_t bits;

    memcpy(&bits, &value, sizeof(bits));
    buf[0] = 0x44;
    buf[1] = (uint8_t)(bits >> 24);
    buf[2] = (uint8_t)(bits >> 16);
    buf[3] = (uint8_t)(bits >> 8);
    buf[4] = (uint8_t)bits;
    return 5;
}

/* BACnet Status_Flags: bit string of 4 bits, in alarm first. */
static inline size_t encode_flags(uint8_t *buf, bool in_alarm, bool fault)
{
    buf[0] = 0x82;
    buf[1] = 0x04;
    buf[2] = (uint8_t)((in_alarm ? 0x80U : 0U) | (fault ? 0x40U : 0U));
    return 3;
}

static inline enum bridge_result queue_real(
    struct bridge *b, uint32_t instance, float value, uint64_t t_ms)
{
    uint8_t data[5];
    struct bridge_value v;

    v.object_id = object_id(OBJECT_ANALOG_VALUE, instance);
    v.property = PROP_PRESENT_VALUE;
    v.len = encode_real(data, value);
    v.data = data;
    v.t_ms = t_ms;
    return bridge_on_value(b, &v, t_ms);
}

static inline enum bridge_result queue_flags(
    struct bridge *b, uint32_t instance, bool in_alarm, uint64_t t_ms)
{
    uint8_t data[3];
    struct bridge_value v;

    v.object_id = object_id(OBJECT_ANALOG_VALUE, instance);
    v.property = PROP_STATUS_FLAGS;
    v.len = encode_flags(data, in_alarm, false);
    v.data = data;
    v.t_ms = t_ms;
    return bridge_on_value(b, &v, t_ms);
}

static inline enum bridge_result queue_bytes(
    struct bridge *b, uint32_t instance, size_t len, uint8_t fill,
    uint64_t t_ms)
{
    uint8_t data[BRIDGE_VALUE_MAX + 1];
    struct bridge_value v;

    memset(data, fill, sizeof(data));
    v.object_id = object_id(OBJECT_ANALOG_VALUE, instance);
    v.property = PROP_PRESENT_VALUE;
    v.len = len;
    v.data = data;
    v.t_ms = t_ms;
    return bridge_on_value(b, &v, t_ms);
}

/* Instance of the object of the record starting at buf. */
static inline uint32_t record_instance(const uint8_t *buf)
{
    return (((uint32_t)buf[1] << 24) | ((uint32_t)buf[2] << 16) |
            ((uint32_t)buf[3] << 8) | (uint32_t)buf[4]) & 0x3FFFFFU;
}

/* Number of records in a frame. */
static inline size_t count_records(const uint8_t *frame, size_t len)
{
    size_t count = 0;
    size_t used = 0;

    while (used + BRIDGE_RECORD_HEADER <= len) {
        used += BRIDGE_RECORD_HEADER + frame[used + 6];
        count++;
    }
    return count;
}

#endif /* BRIDGE_TEST_SUPPORT_H */
