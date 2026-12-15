/*
 * config.c - Configuration of bacnet-client, read from environment variables.
 */
#include "config.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bacnet/bactext.h"

#define DEFAULT_CONTROLLER_PORT 47808UL
#define DEFAULT_READ_PERIOD_S 10UL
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

/* Reads an object written as "type,instance", for example "analog-value,1". */
static bool read_object(
    const char *name, BACNET_OBJECT_TYPE *type, uint32_t *instance)
{
    char text[CONFIG_TEXT_MAX];
    char *comma;
    uint32_t found = 0;
    unsigned long number = 0;

    if (!read_text(name, text, sizeof(text))) {
        return false;
    }
    comma = strchr(text, ',');
    if (!comma) {
        fprintf(stderr, "config: %s must look like analog-value,1\n", name);
        return false;
    }
    *comma = '\0';
    if (!bactext_object_type_strtol(text, &found)) {
        fprintf(stderr, "config: %s: unknown object type '%s'\n", name, text);
        return false;
    }
    /* 4194303 is the wildcard instance, not a valid object instance */
    if (!parse_number(comma + 1, 0, BACNET_MAX_INSTANCE - 1, &number)) {
        fprintf(
            stderr, "config: %s: instance must be between 0 and %lu\n", name,
            (unsigned long)(BACNET_MAX_INSTANCE - 1));
        return false;
    }
    *type = (BACNET_OBJECT_TYPE)found;
    *instance = (uint32_t)number;
    return true;
}

/* Reads a property name, for example "present-value". */
static bool read_property(const char *name, BACNET_PROPERTY_ID *property)
{
    char text[CONFIG_TEXT_MAX];
    uint32_t found = 0;

    if (!read_text(name, text, sizeof(text))) {
        return false;
    }
    if (!bactext_property_strtol(text, &found)) {
        fprintf(stderr, "config: %s: unknown property '%s'\n", name, text);
        return false;
    }
    *property = (BACNET_PROPERTY_ID)found;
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
    if (!read_object(
            "READ_OBJECT", &cfg->read_object_type,
            &cfg->read_object_instance)) {
        ok = false;
    }
    if (!read_property("READ_PROPERTY", &cfg->read_property)) {
        ok = false;
    }
    if (read_number(
            "READ_PERIOD_S", 1, 86400, true, DEFAULT_READ_PERIOD_S, &number)) {
        cfg->read_period_s = (uint32_t)number;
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
