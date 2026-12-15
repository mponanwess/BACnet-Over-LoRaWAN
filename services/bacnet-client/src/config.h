/*
 * config.h - Configuration of bacnet-client, read from environment variables.
 */
#ifndef BRIDGE_CONFIG_H
#define BRIDGE_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#define CONFIG_TEXT_MAX 128

struct config {
    uint32_t bridge_device_instance; /* the bridge's own BACnet device */
    char controller_ip[CONFIG_TEXT_MAX];
    uint16_t controller_port;
    uint32_t poll_period_s; /* time between the starts of two read cycles */
    uint32_t refresh_period_s; /* every value is published again */
    uint32_t cov_lifetime_s; /* COV subscription lifetime, 0: no COV */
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
