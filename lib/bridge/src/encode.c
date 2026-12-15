/*
 * encode.c - One value of a frame, format version 1.
 *
 *   1 byte   age: minutes since the value changed, 255 = 255 or more
 *   4 bytes  BACnet object identifier, most significant byte first
 *   1 byte   BACnet property identifier
 *   1 byte   length L of the value
 *   L bytes  value, BACnet encoding
 */
#include "internal.h"

#include <string.h>

#define MS_PER_MINUTE 60000U

uint8_t encode_age(uint64_t now_ms, uint64_t change_ms)
{
    uint64_t minutes;

    if (now_ms <= change_ms) {
        return 0;
    }
    minutes = (now_ms - change_ms) / MS_PER_MINUTE;
    return (minutes >= BRIDGE_AGE_MAX) ? BRIDGE_AGE_MAX : (uint8_t)minutes;
}

/* Writes one value; returns its length, or 0 if it does not fit. */
size_t encode_record(
    uint8_t *buf,
    size_t size,
    uint8_t age,
    uint32_t object_id,
    uint8_t property,
    const uint8_t *data,
    uint8_t len)
{
    size_t total = BRIDGE_RECORD_HEADER + (size_t)len;

    if (total > size) {
        return 0;
    }
    buf[0] = age;
    buf[1] = (uint8_t)(object_id >> 24);
    buf[2] = (uint8_t)(object_id >> 16);
    buf[3] = (uint8_t)(object_id >> 8);
    buf[4] = (uint8_t)object_id;
    buf[5] = property;
    buf[6] = len;
    memcpy(&buf[BRIDGE_RECORD_HEADER], data, len);
    return total;
}
