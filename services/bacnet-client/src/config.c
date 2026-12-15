/*
 * config.c - Configuration of bacnet-client, read from environment variables.
 */
#include "config.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bacnet/bacdef.h"

#define DEFAULT_CONTROLLER_PORT 47808UL
#define DEFAULT_POLL_PERIOD_S 10UL
#define DEFAULT_REFRESH_PERIOD_S 900UL
#define DEFAULT_COV_LIFETIME_S 600UL
#define DEFAULT_MQTT_PORT 1883UL

/* Copies a required text variable into dst. */
static bool read_text(const char *name, char *dst, size_t size)
{
    const char *value = getenv(name);
    size_t len;

    if (!value || (value[0] == '\0')) {
        fprintf(stderr, "config: %s is not set\n", name);
        return false;
    }
    len = strlen(value);
    if (len >= size) {
        fprintf(stderr, "config: %s is too long\n", name);
        return false;
    }
    memcpy(dst, value, len + 1);
    return true;
}

/* Parses an unsigned decimal number in [min, max]. */
static bool parse_number(
    const char *text, unsigned long min, unsigned long max, unsigned long *out)
{
    char *end = NULL;
    unsigned long number;

    if ((text[0] < '0') || (text[0] > '9')) {
        return false;
    }
    errno = 0;
    number = strtoul(text, &end, 10);
    if ((errno != 0) || (*end != '\0') || (number < min) || (number > max)) {
        return false;
    }
    *out = number;
    return true;
}

/*
 * Reads a number variable in [min, max].
 * When the variable is not set, uses default_value if has_default is true.
 */
static bool read_number(
    const char *name,
    unsigned long min,
    unsigned long max,
    bool has_default,
    unsigned long default_value,
    unsigned long *out)
{
    const char *value = getenv(name);

    if (!value || (value[0] == '\0')) {
        if (has_default) {
            *out = default_value;
            return true;
        }
        fprintf(stderr, "config: %s is not set\n", name);
        return false;
    }
    if (!parse_number(value, min, max, out)) {
        fprintf(
            stderr, "config: %s must be a number between %lu and %lu\n", name,
            min, max);
        return false;
    }
    return true;
}

bool config_load(struct config *cfg)
{
    char iface[CONFIG_TEXT_MAX];
    struct in_addr address;
    unsigned long number = 0;
    bool ok = true;

    memset(cfg, 0, sizeof(*cfg));

    /* bacnet-stack reads BACNET_IFACE itself: it is only checked here */
    if (!read_text("BACNET_IFACE", iface, sizeof(iface))) {
        ok = false;
    }
    if (read_number(
            "BRIDGE_DEVICE_INSTANCE", 0, BACNET_MAX_INSTANCE - 1, false, 0,
            &number)) {
        cfg->bridge_device_instance = (uint32_t)number;
    } else {
        ok = false;
    }
    if (read_text(
            "CONTROLLER_IP", cfg->controller_ip, sizeof(cfg->controller_ip))) {
        if (inet_pton(AF_INET, cfg->controller_ip, &address) != 1) {
            fprintf(
                stderr, "config: CONTROLLER_IP '%s' is not an IPv4 address\n",
                cfg->controller_ip);
            ok = false;
        }
    } else {
        ok = false;
    }
    if (read_number(
            "CONTROLLER_PORT", 1, 65535, true, DEFAULT_CONTROLLER_PORT,
            &number)) {
        cfg->controller_port = (uint16_t)number;
    } else {
        ok = false;
    }
    if (read_number(
            "POLL_PERIOD_S", 1, 86400, true, DEFAULT_POLL_PERIOD_S, &number)) {
        cfg->poll_period_s = (uint32_t)number;
    } else {
        ok = false;
    }
    if (read_number(
            "REFRESH_PERIOD_S", 1, 604800, true, DEFAULT_REFRESH_PERIOD_S,
            &number)) {
        cfg->refresh_period_s = (uint32_t)number;
    } else {
        ok = false;
    }
    if (read_number(
            "COV_LIFETIME_S", 0, 86400, true, DEFAULT_COV_LIFETIME_S,
            &number)) {
        cfg->cov_lifetime_s = (uint32_t)number;
    } else {
        ok = false;
    }
    if (!read_text("MQTT_HOST", cfg->mqtt_host, sizeof(cfg->mqtt_host))) {
        ok = false;
    }
    if (read_number("MQTT_PORT", 1, 65535, true, DEFAULT_MQTT_PORT, &number)) {
        cfg->mqtt_port = (uint16_t)number;
    } else {
        ok = false;
    }
    return ok;
}
