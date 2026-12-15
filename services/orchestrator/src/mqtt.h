/*
 * mqtt.h - MQTT client of the orchestrator, built on libmosquitto.
 *
 * The session is persistent: while the orchestrator restarts, the broker
 * keeps the values published for it and hands them over on reconnection.
 */
#ifndef ORCHESTRATOR_MQTT_H
#define ORCHESTRATOR_MQTT_H

#include <stdbool.h>
#include <stdint.h>

#include "config.h"

#define TOPIC_VALUES "bridge/values"
#define TOPIC_MODEM_STATUS "bridge/modem/status"
#define TOPIC_MODEM_TX "bridge/modem/tx"
#define TOPIC_MODEM_RESULT "bridge/modem/tx/result"

typedef void (*mqtt_message_cb)(const char *topic, const char *payload);

/* Creates the client and connects to the broker. */
bool mqtt_init(const struct config *cfg, mqtt_message_cb handler);

/* Waits up to 100 ms for network traffic; reconnects when needed. */
void mqtt_task(uint64_t now_ms);

bool mqtt_connected(void);

bool mqtt_publish(const char *topic, const char *payload);

void mqtt_shutdown(void);

#endif /* ORCHESTRATOR_MQTT_H */
