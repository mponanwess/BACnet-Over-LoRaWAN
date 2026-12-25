/*
 * serial.h - Serial port of the LoRa-E5: 9600 bauds, 8N1, read line by line
 * without ever blocking.
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#ifndef LORA_MODEM_SERIAL_H
#define LORA_MODEM_SERIAL_H

#include <stdbool.h>
#include <stddef.h>

/*
 * As long as the bytes kept while waiting for an end of line (PENDING_MAX
 * in serial.c), so that a line is never cut: a downlink of 242 bytes in
 * hexadecimal takes about 510 characters.
 */
#define SERIAL_LINE_MAX 1024

enum serial_read {
    SERIAL_NONE, /* no complete line yet */
    SERIAL_LINE, /* a line, without its CR LF */
    SERIAL_ERROR, /* the port failed, for instance the adapter was unplugged */
};

/* Opens and sets up the port; on failure, error says why. */
bool serial_open(const char *path, char *error, size_t error_size);

void serial_close(void);

/* Writes text followed by CR LF. */
bool serial_write_line(const char *text);

/* Gives the next complete line; empty lines are skipped. */
enum serial_read serial_read_line(char *line, size_t size);

#endif /* LORA_MODEM_SERIAL_H */
