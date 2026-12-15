/*
 * config.c - Configuration of the orchestrator, read from environment
 * variables.
 */
#include "config.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void read_text(
    const char *name, const char *default_value, char *dst, size_t size)
{
    const char *value = getenv(name);

    snprintf(dst, size, "%s", (value && value[0]) ? value : default_value);
}

static bool read_number(
    const char *name,
    unsigned long min,
    unsigned long max,
    unsigned long default_value,
    unsigned long *out)
{
    const char *value = getenv(name);
    char *end = NULL;
    unsigned long number;

    if (!value || (value[0] == '\0')) {
        *out = default_value;
        return true;
    }
    errno = 0;
    number = strtoul(value, &end, 10);
    if ((value[0] < '0') || (value[0] > '9') || (errno != 0) ||
        (*end != '\0') || (number < min) || (number > max)) {
        fprintf(
            stderr, "config: %s must be a number between %lu and %lu\n", name,
            min, max);
        return false;
    }
    *out = number;
    return true;
}

bool config_load(struct config *cfg)
{
    unsigned long number = 0;
    bool ok = true;

    memset(cfg, 0, sizeof(*cfg));
    read_text("MQTT_HOST", "mqtt", cfg->mqtt_host, sizeof(cfg->mqtt_host));
    read_text(
        "STATE_FILE", "/var/lib/bridge/state.bin", cfg->state_file,
        sizeof(cfg->state_file));
    if (read_number("MQTT_PORT", 1, 65535, 1883, &number)) {
        cfg->mqtt_port = (uint16_t)number;
    } else {
        ok = false;
    }
    if (read_number("BUDGET_MS_PER_DAY", 1, 86400000, 30000, &number)) {
        cfg->budget_ms_per_day = (uint32_t)number;
    } else {
        ok = false;
    }
    if (read_number("AGING_FRAMES", 1, 1000, 2, &number)) {
        cfg->aging_frames = (uint32_t)number;
    } else {
        ok = false;
    }
    if (read_number("GATHER_QUIET_MS", 0, 60000, 500, &number)) {
        cfg->gather_quiet_ms = (uint32_t)number;
    } else {
        ok = false;
    }
    if (read_number("GATHER_MAX_S", 0, 3600, 5, &number)) {
        cfg->gather_max_s = (uint32_t)number;
    } else {
        ok = false;
    }
    if (read_number("TX_TIMEOUT_S", 1, 3600, 30, &number)) {
        cfg->tx_timeout_s = (uint32_t)number;
    } else {
        ok = false;
    }
    return ok;
}
