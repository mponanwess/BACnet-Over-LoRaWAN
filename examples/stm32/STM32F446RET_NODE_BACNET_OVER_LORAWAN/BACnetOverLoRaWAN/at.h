/*
 * at.h - AT commands of the LoRa-E5 firmware, one at a time, without
 * blocking.
 *
 * at_send() writes a command; at_task() reads the serial port and collects
 * the lines of the answer as they arrive. The module answers with lines
 * "+NAME: text", NAME being the name of the command. A short command ends
 * when its answer pauses, since some answers take several lines (AT+DR,
 * AT+ID). A long command (JOIN, MSG, MSGHEX) lasts seconds and ends at its
 * "Done" line, or after a refusal.
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#ifndef LORA_MODEM_AT_H
#define LORA_MODEM_AT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AT_LINES_MAX 12
#define AT_LINE_MAX 192

enum at_kind {
    AT_SHORT,
    AT_LONG,
};

enum at_event {
    AT_NONE, /* nothing new */
    AT_ANSWERED, /* the command has ended: its lines are in at_line() */
    AT_TIMEOUT, /* no complete answer in time */
    AT_PORT_LOST, /* the serial port failed */
};

/*
 * Sends a command. A secret command, such as the one carrying the AppKey,
 * never reaches the log, nor its answer.
 */
bool at_send(
    const char *command,
    enum at_kind kind,
    bool secret,
    uint32_t timeout_ms,
    uint64_t now_ms);

/* Whether a command is waiting for its answer. */
bool at_waiting(void);

/* Reads the serial port; reports the end of the command in progress. */
enum at_event at_task(uint64_t now_ms);

/* The lines of the last answer, without their "+NAME: " prefix. */
size_t at_line_count(void);
const char *at_line(size_t index);

/* The first line of the answer that contains text, or NULL. */
const char *at_find(const char *text);

/*
 * When the last line of the answer arrived, on the clock of at_send(). A
 * short answer is reported QUIET_MS later: AT+RTC=UTCMS uses it to give the
 * time of the module as it is now.
 */
uint64_t at_answer_ms(void);

/* The first line of the answer that reports a refusal, or NULL. */
const char *at_refusal(void);

/* From AT+DR: the data rate in use, ADR's if any, its SF and bandwidth. */
bool at_parse_rate(unsigned *dr, unsigned *sf, unsigned *bw_khz);

/* From AT+LW=LEN: the maximum length of the next frame. */
bool at_parse_length(size_t *len);

/* From the RXWIN line of a sent frame: the quality of the downlink. */
bool at_parse_link(int *rssi, double *snr);

/*
 * A downlink received by the module, in the answer to a frame (class A) or
 * at any time (class C): "+MSG: PORT: 1; RX: "0800…"", then its RXWIN line
 * with RSSI and SNR, then "Done". hex is the payload, in uppercase. A
 * downlink to the multicast group of AT+LW=MC starts with one more line,
 * "+MSG: MULTICAST" (measured on 2026-12-22).
 */
typedef void (*at_downlink_cb)(
    unsigned fport, const char *hex, bool link_known, int rssi, double snr);

void at_set_downlink_handler(at_downlink_cb handler);

/* In the downlink handler: true if that downlink came to the group. */
bool at_downlink_multicast(void);

#endif /* LORA_MODEM_AT_H */
