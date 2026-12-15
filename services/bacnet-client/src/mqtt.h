/*
 * mqtt.h - MQTT side of bacnet-client, built on libmosquitto and cJSON.
 *
 * Topics:
 *   bridge/values          each value that changed, QoS 1
 *   bridge/bacnet/objects  objects of the controller, QoS 1, retained
 *   bridge/bacnet/status   state of bacnet-client, QoS 1, retained
 */
#ifndef BRIDGE_MQTT_H
#define BRIDGE_MQTT_H

#include <stdbool.h>
#include <stdint.h>

#include "bacnet.h"
#include "config.h"

/* Creates the client, declares the last will and connects to the broker. */
bool mqtt_init(const struct config *cfg);

/* Handles network traffic without waiting; reconnects when needed. */
void mqtt_task(uint64_t now_ms);

/* True while the broker is reachable. */
bool mqtt_connected(void);

/* True once after each connection to the broker. */
bool mqtt_take_connection_event(void);

void mqtt_publish_value(const struct bacnet_value *value);

/* Publishes the object list; it is published again after a reconnection. */
void mqtt_publish_objects(const struct bacnet_object_list *list);

/* Publishes the state; it is published again after each reconnection. */
void mqtt_publish_status(const struct client_status *status);

/* Publishes the offline state and disconnects. */
void mqtt_shutdown(void);

#endif /* BRIDGE_MQTT_H */
