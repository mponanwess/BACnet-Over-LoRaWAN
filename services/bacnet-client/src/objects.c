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

/* The Schedule object is not in the COV table of the standard */
static const BACNET_PROPERTY_ID Schedule_Properties[] = {
    PROP_PRESENT_VALUE,
    PROP_STATUS_FLAGS,
    PROP_WEEKLY_SCHEDULE,
    PROP_EXCEPTION_SCHEDULE,
};

static struct watched_object Objects[OBJECTS_MAX];
static size_t Object_Count;

/*
 * Watched properties of an object type, none for the other types.
 * cov_capable tells whether the type reports these properties by COV.
 */
static size_t properties_of(
    BACNET_OBJECT_TYPE type,
    const BACNET_PROPERTY_ID **properties,
    bool *cov_capable)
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
            *cov_capable = true;
            return ARRAY_LEN(Value_Properties);
        case OBJECT_SCHEDULE:
            *properties = Schedule_Properties;
            *cov_capable = false;
            return ARRAY_LEN(Schedule_Properties);
        default:
            *properties = NULL;
            *cov_capable = false;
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

bool objects_add(BACNET_OBJECT_TYPE type, uint32_t instance, bool use_cov)
{
    struct watched_object *object;
    const BACNET_PROPERTY_ID *properties = NULL;
    bool cov_capable = false;
    size_t count;
    size_t i;

    if (Object_Count >= OBJECTS_MAX) {
        return false;
    }
    object = &Objects[Object_Count++];
    memset(object, 0, sizeof(*object));
    object->type = type;
    object->instance = instance;
    count = properties_of(type, &properties, &cov_capable);
    for (i = 0; (i < count) && (i < OBJECT_PROPERTIES_MAX); i++) {
        object->properties[i].id = properties[i];
        object->properties[i].enabled = true;
    }
    object->property_count = (uint8_t)i;
    object->cov = (use_cov && cov_capable) ? COV_PENDING : COV_NONE;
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

size_t objects_polled_count(void)
{
    size_t count = 0;
    size_t i;
    uint8_t p;

    for (i = 0; i < Object_Count; i++) {
        for (p = 0; p < Objects[i].property_count; p++) {
            if (Objects[i].properties[p].enabled &&
                !Objects[i].properties[p].covered) {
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

struct watched_object *objects_find(BACNET_OBJECT_TYPE type, uint32_t instance)
{
    size_t i;

    for (i = 0; i < Object_Count; i++) {
        if ((Objects[i].type == type) && (Objects[i].instance == instance)) {
            return &Objects[i];
        }
    }
    return NULL;
}

struct watched_property *objects_find_property(
    struct watched_object *object, BACNET_PROPERTY_ID id)
{
    uint8_t p;

    for (p = 0; p < object->property_count; p++) {
        if (object->properties[p].id == id) {
            return &object->properties[p];
        }
    }
    return NULL;
}

void objects_set_covered(struct watched_object *object, bool covered)
{
    uint8_t p;

    for (p = 0; p < object->property_count; p++) {
        if ((object->properties[p].id == PROP_PRESENT_VALUE) ||
            (object->properties[p].id == PROP_STATUS_FLAGS)) {
            object->properties[p].covered = covered;
        }
    }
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
