/*
 * bacnet.h - BACnet side of bacnet-client, built on bacnet-stack.
 *
 * The bridge is a BACnet device of its own. It identifies the controller at
 * the configured address, discovers its objects, subscribes to them by COV
 * when they allow it, and reads the other watched properties in cycles.
 * Only the values that changed are reported.
 */
#ifndef BRIDGE_BACNET_H
#define BRIDGE_BACNET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bacnet/bacdef.h"
#include "bacnet/bacenum.h"

#include "config.h"
#include "objects.h"

/* A property value read from the controller. */
struct bacnet_value {
    uint32_t device; /* controller device instance */
    BACNET_OBJECT_TYPE object_type;
    uint32_t object_instance;
    BACNET_PROPERTY_ID property;
    BACNET_ARRAY_INDEX array_index; /* BACNET_ARRAY_ALL: not an element */
    const uint8_t *data; /* value as encoded by BACnet, tags included */
    size_t data_len;
    const char *text; /* human-readable value for debugging, or NULL */
    uint64_t t_ms; /* monotonic time of the answer */
};

/* Objects found in the controller's Object_List. */
struct bacnet_object_list {
    uint32_t device; /* controller device instance */
    bool revision_known; /* false if the controller has no Database_Revision */
    uint32_t revision;
    size_t count;
    const struct watched_object *objects;
};

/* State of bacnet-client, published on the status topic. */
enum client_state {
    CLIENT_ONLINE, /* the controller answers */
    CLIENT_UNREACHABLE, /* the controller does not answer */
    CLIENT_ERROR, /* the controller answers with an error */
    CLIENT_OFFLINE /* bacnet-client is stopped */
};

struct client_status {
    enum client_state state;
    bool device_known;
    uint32_t device; /* controller device instance, if known */
    const char *error; /* NULL when there is no error */
};

typedef void (*bacnet_value_cb)(const struct bacnet_value *value);
typedef void (*bacnet_objects_cb)(const struct bacnet_object_list *list);
typedef void (*bacnet_status_cb)(const struct client_status *status);

/* Sets up the device object, the service handlers and BACnet/IP. */
bool bacnet_init(
    const struct config *cfg,
    bacnet_value_cb on_value,
    bacnet_objects_cb on_objects,
    bacnet_status_cb on_status);

/* Waits up to 100 ms for a BACnet packet, then runs the requests. */
void bacnet_task(uint64_t now_ms);

/* While paused, no new request is sent; the bridge still answers Who-Is. */
void bacnet_pause(bool paused);

/* Publishes every value again during the next reads. */
void bacnet_refresh(void);

/* Cancels the COV subscriptions, then closes the BACnet/IP socket. */
void bacnet_shutdown(void);

#endif /* BRIDGE_BACNET_H */
