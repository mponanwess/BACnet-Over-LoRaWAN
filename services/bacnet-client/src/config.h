/*
 * config.h - Configuration of bacnet-client, read from environment variables.
 */
#ifndef BRIDGE_CONFIG_H
#define BRIDGE_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#include "bacnet/bacdef.h"
#include "bacnet/bacenum.h"

#define CONFIG_TEXT_MAX 128

struct config {
    uint32_t bridge_device_instance;     /* the bridge's own BACnet device */
    char controller_ip[CONFIG_TEXT_MAX];
    uint16_t controller_port;
    BACNET_OBJECT_TYPE read_object_type; /* first version: one property */
    uint32_t read_object_instance;
    BACNET_PROPERTY_ID read_property;
    uint32_t read_period_s;
    char mqtt_host[CONFIG_TEXT_MAX];
    uint16_t mqtt_port;
};

/*
 * Reads the configuration from the environment.
 * Prints every missing or invalid variable on stderr and returns false
 * if there is at least one.
 */
bool config_load(struct config *cfg);

#endif /* BRIDGE_CONFIG_H */
