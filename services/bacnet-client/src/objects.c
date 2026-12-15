/*
 * objects.c - Objects of the controller and the properties the bridge watches.
 */
#include "objects.h"

#include <string.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* Properties that BACnet reports by COV for these object types */
static const BACNET_PROPERTY_ID Value_Properties[] = {
    PROP_PRESENT_VALUE,
    PROP_STATUS_FLAGS,
};

static const BACNET_PROPERTY_ID Schedule_Properties[] = {
    PROP_PRESENT_VALUE,
    PROP_STATUS_FLAGS,
    PROP_WEEKLY_SCHEDULE,
    PROP_EXCEPTION_SCHEDULE,
};

static struct watched_object Objects[OBJECTS_MAX];
static size_t Object_Count;

/* Watched properties of an object type; none for the other types. */
static size_t properties_of(
    BACNET_OBJECT_TYPE type, const BACNET_PROPERTY_ID **properties)
{
    switch (type) {
        case OBJECT_ANALOG_INPUT:
        case OBJECT_ANALOG_OUTPUT:
        case OBJECT_ANALOG_VALUE:
        case OBJECT_BINARY_INPUT:
        case OBJECT_BINARY_OUTPUT:
        case OBJECT_BINARY_VALUE:
        case OBJECT_MULTI_STATE_INPUT:
        case OBJECT_MULTI_STATE_OUTPUT:
        case OBJECT_MULTI_STATE_VALUE:
        case OBJECT_INTEGER_VALUE:
        case OBJECT_POSITIVE_INTEGER_VALUE:
        case OBJECT_LARGE_ANALOG_VALUE:
        case OBJECT_CHARACTERSTRING_VALUE:
        case OBJECT_BITSTRING_VALUE:
        case OBJECT_OCTETSTRING_VALUE:
        case OBJECT_DATE_VALUE:
        case OBJECT_TIME_VALUE:
        case OBJECT_DATETIME_VALUE:
        case OBJECT_DATE_PATTERN_VALUE:
        case OBJECT_TIME_PATTERN_VALUE:
        case OBJECT_DATETIME_PATTERN_VALUE:
        case OBJECT_LOOP:
            *properties = Value_Properties;
            return ARRAY_LEN(Value_Properties);
        case OBJECT_SCHEDULE:
            *properties = Schedule_Properties;
            return ARRAY_LEN(Schedule_Properties);
        default:
            *properties = NULL;
            return 0;
    }
}

/* CRC-32, the polynomial of Ethernet and zlib. */
static uint32_t crc32(const uint8_t *data, size_t len)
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

void objects_clear(void)
{
    memset(Objects, 0, sizeof(Objects));
    Object_Count = 0;
}

bool objects_add(BACNET_OBJECT_TYPE type, uint32_t instance)
{
    struct watched_object *object;
    const BACNET_PROPERTY_ID *properties = NULL;
    size_t count;
    size_t i;

    if (Object_Count >= OBJECTS_MAX) {
        return false;
    }
    object = &Objects[Object_Count++];
    memset(object, 0, sizeof(*object));
    object->type = type;
    object->instance = instance;
    count = properties_of(type, &properties);
    for (i = 0; (i < count) && (i < OBJECT_PROPERTIES_MAX); i++) {
        object->properties[i].id = properties[i];
        object->properties[i].enabled = true;
    }
    object->property_count = (uint8_t)i;
    return true;
}

size_t objects_count(void)
{
    return Object_Count;
}

size_t objects_watched_count(void)
{
    size_t count = 0;
    size_t i;
    uint8_t p;

    for (i = 0; i < Object_Count; i++) {
        for (p = 0; p < Objects[i].property_count; p++) {
            if (Objects[i].properties[p].enabled) {
                count++;
            }
        }
    }
    return count;
}

struct watched_object *objects_table(void)
{
    return Objects;
}

bool objects_value_changed(
    struct watched_property *property, const uint8_t *data, size_t len)
{
    uint32_t crc = crc32(data, len);
    bool changed = !property->has_crc || (crc != property->crc);

    property->crc = crc;
    property->has_crc = true;
    return changed;
}

void objects_forget_values(void)
{
    size_t i;
    uint8_t p;

    for (i = 0; i < Object_Count; i++) {
        for (p = 0; p < Objects[i].property_count; p++) {
            Objects[i].properties[p].has_crc = false;
        }
    }
}
