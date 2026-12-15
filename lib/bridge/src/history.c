/*
 * history.c - One entry per object and property, with the last value sent.
 */
#include "internal.h"

#include <string.h>

/* CRC-32, the polynomial of Ethernet and zlib. */
uint32_t history_crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFU;
    size_t i;
    unsigned bit;

    for (i = 0; i < len; i++) {
        crc ^= data[i];
        for (bit = 0; bit < 8; bit++) {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
    }
    return ~crc;
}

/* The entry of an object and property; created if asked and if possible. */
struct bridge_entry *history_entry(
    struct bridge *b, uint32_t object_id, uint8_t property, bool create)
{
    struct bridge_entry *entry;
    size_t i;

    for (i = 0; i < b->entry_count; i++) {
        entry = &b->entries[i];
        if ((entry->object_id == object_id) && (entry->property == property)) {
            return entry;
        }
    }
    if (!create || (b->entry_count >= BRIDGE_KEYS_MAX)) {
        return NULL;
    }
    entry = &b->entries[b->entry_count++];
    memset(entry, 0, sizeof(*entry));
    entry->object_id = object_id;
    entry->property = property;
    return entry;
}
