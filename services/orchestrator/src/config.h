/*
 * config.h - Configuration of the orchestrator, read from environment
 * variables. Every setting has a default.
 */
#ifndef ORCHESTRATOR_CONFIG_H
#define ORCHESTRATOR_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#define CONFIG_TEXT_MAX 256

struct config {
    char mqtt_host[CONFIG_TEXT_MAX];
    uint16_t mqtt_port;
    uint32_t budget_ms_per_day; /* airtime budget, 30000 on TTN */
    uint32_t aging_frames; /* priority +1 every N frames sent without it */
    uint32_t gather_quiet_ms; /* a frame goes after this silence */
    uint32_t gather_max_s; /* or at the latest after this delay */
    uint32_t tx_timeout_s; /* no report from the radio: the frame failed */
    char state_file[CONFIG_TEXT_MAX]; /* state kept across a restart */
};

/* Reads the configuration; prints every invalid variable on stderr. */
bool config_load(struct config *cfg);

#endif /* ORCHESTRATOR_CONFIG_H */
