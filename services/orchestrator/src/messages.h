/*
 * messages.h - JSON messages of the MQTT bus, see docs/interfaces.md.
 */
#ifndef ORCHESTRATOR_MESSAGES_H
#define ORCHESTRATOR_MESSAGES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bridge.h"

/* State of the radio, from bridge/modem/status. */
struct modem_status {
    bool known;
    bool joined;
    bool busy;
    uint8_t sf;
    uint16_t bw_khz;
    size_t max_payload;
};

/*
 * A message of bridge/values, as a bridge value. Its bytes are written to
 * buf. On failure, error says why.
 */
bool messages_parse_value(
    const char *json,
    struct bridge_value *value,
    uint8_t *buf,
    size_t size,
    char *error,
    size_t error_size);

bool messages_parse_modem_status(const char *json, struct modem_status *status);

/* A message of bridge/modem/tx/result; error is empty when there is none. */
bool messages_parse_tx_result(
    const char *json,
    uint32_t *id,
    bool *sent,
    char *error,
    size_t error_size);

/* A message of bridge/modem/tx, to release with cJSON_free(), or NULL. */
char *messages_tx_json(
    uint32_t id, uint8_t fport, const uint8_t *payload, size_t len);

#endif /* ORCHESTRATOR_MESSAGES_H */
