/*
 * state.h - The state of the bridge library, kept in a file across a
 * restart: the last values sent and the airtime budget.
 */
#ifndef ORCHESTRATOR_STATE_H
#define ORCHESTRATOR_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "bridge.h"

/* Reads the state file; false if it is missing or invalid. */
bool state_load(struct bridge *b, const char *path, uint64_t now_ms);

/* Writes the state file, through a temporary file and a rename. */
bool state_save(const struct bridge *b, const char *path);

#endif /* ORCHESTRATOR_STATE_H */
