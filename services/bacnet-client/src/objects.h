/*
 * objects.h - Objects of the controller and the properties the bridge watches.
 *
 * The table is filled from the controller's Object_List. Each object type has
 * a fixed set of watched properties. For each property, the table keeps the
 * CRC-32 of the last value read, to publish only the values that changed.
 * For each object, it also keeps the state of its COV subscription.
 */
#ifndef BRIDGE_OBJECTS_H
#define BRIDGE_OBJECTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bacnet/bacdef.h"
#include "bacnet/bacenum.h"

#define OBJECTS_MAX 1024
#define OBJECT_PROPERTIES_MAX 4

enum cov_state {
    COV_NONE, /* type without COV, or COV disabled */
    COV_PENDING, /* to subscribe */
    COV_ACTIVE, /* subscribed, renewed before it expires */
    COV_REFUSED /* refused by the controller: read in cycles */
};

struct watched_property {
    BACNET_PROPERTY_ID id;
    bool enabled; /* false after an error, until the next discovery */
    bool covered; /* reported by COV: read only during refresh cycles */
    bool has_crc; /* false until a value is read, or after a refresh */
    uint32_t crc; /* CRC-32 of the last value read */
};

struct watched_object {
    BACNET_OBJECT_TYPE type;
    uint32_t instance;
    enum cov_state cov;
    uint64_t cov_renew_ms; /* when the subscription must be renewed */
    uint8_t property_count; /* 0: the object is listed but not read */
    struct watched_property properties[OBJECT_PROPERTIES_MAX];
};

/* Empties the table, before a new discovery. */
void objects_clear(void);

/*
 * Adds an object of the Object_List; returns false when the table is full.
 * With use_cov, an object of a type that supports COV is to subscribe.
 */
bool objects_add(BACNET_OBJECT_TYPE type, uint32_t instance, bool use_cov);

size_t objects_count(void);

/* Number of watched properties still enabled, over all objects. */
size_t objects_watched_count(void);

/* Number of enabled properties read in every cycle, not covered by COV. */
size_t objects_polled_count(void);

/* The table itself, objects_count() entries. */
struct watched_object *objects_table(void);

/* The object, or NULL if it is not in the table. */
struct watched_object *objects_find(BACNET_OBJECT_TYPE type, uint32_t instance);

/* The watched property of an object, or NULL if it is not watched. */
struct watched_property *objects_find_property(
    struct watched_object *object, BACNET_PROPERTY_ID id);

/* Marks the properties that COV reports, Present_Value and Status_Flags. */
void objects_set_covered(struct watched_object *object, bool covered);

/*
 * Records a value just read and returns true if it differs from the previous
 * read of the same property, or if there was no previous read.
 */
bool objects_value_changed(
    struct watched_property *property, const uint8_t *data, size_t len);

/* Forgets every previous value, so that the next cycle publishes them all. */
void objects_forget_values(void);

#endif /* BRIDGE_OBJECTS_H */
