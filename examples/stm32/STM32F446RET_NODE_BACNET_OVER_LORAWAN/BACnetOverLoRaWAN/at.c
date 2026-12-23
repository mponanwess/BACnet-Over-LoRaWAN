/*
 * at.c - AT commands of the LoRa-E5 firmware, one at a time, without
 * blocking.
 * @author mponanwess <mponanwess@icloud.com>
 * @date 2026
 * @copyright SPDX-License-Identifier: GPL-2.0-or-later WITH GCC-exception-2.0
 */
#include "at.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "serial.h"

#define QUIET_MS 300U /* a short answer has ended after this silence */
#define PREFIX_MAX 24
#define DOWNLINK_HEX_MAX 512 /* a downlink of 242 bytes in hexadecimal */

/*
 * Refusals of the AT specification. After them, a long command may end
 * without its "Done" line.
 */
static const char *const Refusals[] = {
    "ERROR(", "busy", "join network first", "No band", "No free channel",
    "DR error", "Length error", "Join failed",
};

#define REFUSAL_COUNT (sizeof(Refusals) / sizeof(Refusals[0]))

static bool Waiting;
static enum at_kind Kind;
static bool Secret;
static char Prefix[PREFIX_MAX]; /* "+DR:" for AT+DR=EU868, "+AT:" for AT */
static size_t Prefix_Len;
static uint64_t Deadline_ms;
static uint64_t Last_Line_ms;
static bool Done_Seen;
static bool Final_Seen; /* a line after which "Done" may never come */
static size_t Count;
static char Lines[AT_LINES_MAX][AT_LINE_MAX];

/* The downlink being received: its lines come before its "Done" */
static at_downlink_cb On_Downlink;
static bool In_Downlink;
static unsigned Downlink_Port;
static char Downlink_Hex[DOWNLINK_HEX_MAX + 1];
static bool Downlink_Link_Known;
static bool Downlink_Multicast;
static int Downlink_Rssi;
static double Downlink_Snr;

static bool is_refusal(const char *text)
{
    size_t i;

    for (i = 0; i < REFUSAL_COUNT; i++) {
        if (strstr(text, Refusals[i])) {
            return true;
        }
    }
    return false;
}

static void set_prefix(const char *command)
{
    const char *name = command;
    size_t len;

    if (strncmp(command, "AT+", 3) == 0) {
        name = command + 3;
    }
    len = strcspn(name, "=");
    if (len > PREFIX_MAX - 3) {
        len = PREFIX_MAX - 3;
    }
    Prefix[0] = '+';
    memcpy(&Prefix[1], name, len);
    Prefix[len + 1] = ':';
    Prefix[len + 2] = '\0';
    Prefix_Len = len + 2;
}

bool at_send(
    const char *command,
    enum at_kind kind,
    bool secret,
    uint32_t timeout_ms,
    uint64_t now_ms)
{
    set_prefix(command);
    Kind = kind;
    Secret = secret;
    Count = 0;
    Done_Seen = false;
    Final_Seen = false;
    Deadline_ms = now_ms + timeout_ms;
    Last_Line_ms = now_ms;
    Waiting = serial_write_line(command);
    return Waiting;
}

bool at_waiting(void)
{
    return Waiting;
}

uint64_t at_answer_ms(void)
{
    return Last_Line_ms;
}

void at_set_downlink_handler(at_downlink_cb handler)
{
    On_Downlink = handler;
}

bool at_downlink_multicast(void)
{
    return Downlink_Multicast;
}

/*
 * Starts a downlink from its line "PORT: 1; RX: "0800…"". The payload is
 * kept in uppercase, without the spaces some firmware puts in it.
 */
static bool start_downlink(const char *line)
{
    const char *port = strstr(line, "PORT: ");
    const char *rx = strstr(line, "RX: \"");
    size_t len = 0;
    unsigned fport;

    if (!port || !rx || (sscanf(port, "PORT: %u", &fport) != 1)) {
        return false;
    }
    for (rx += 5; (*rx != '\0') && (*rx != '"'); rx++) {
        if (isxdigit((unsigned char)*rx) && (len < DOWNLINK_HEX_MAX)) {
            Downlink_Hex[len++] = (char)toupper((unsigned char)*rx);
        }
    }
    Downlink_Hex[len] = '\0';
    Downlink_Port = fport;
    Downlink_Link_Known = false;
    In_Downlink = true;
    return true;
}

/*
 * Follows the lines of a downlink, whatever command is running: in class C
 * they come on their own. Returns true for a line that belongs to one.
 */
static bool watch_downlink(const char *line)
{
    const char *quality;

    if (strstr(line, "+MSG: MULTICAST")) {
        /* The first line of a downlink to the group */
        Downlink_Multicast = true;
        return true;
    }
    if (start_downlink(line)) {
        return true;
    }
    if (!In_Downlink) {
        return false;
    }
    quality = strstr(line, "RSSI");
    if (quality &&
        (sscanf(quality, "RSSI %d, SNR %lf", &Downlink_Rssi, &Downlink_Snr) ==
         2)) {
        Downlink_Link_Known = true;
    } else if (strstr(line, "Done")) {
        In_Downlink = false;
        if (On_Downlink) {
            On_Downlink(
                Downlink_Port, Downlink_Hex, Downlink_Link_Known,
                Downlink_Rssi, Downlink_Snr);
        }
        Downlink_Multicast = false;
    }
    return true;
}

static void on_line(const char *line, uint64_t now_ms)
{
    bool downlink = watch_downlink(line);
    const char *text;

    if (!Waiting || (strncmp(line, Prefix, Prefix_Len) != 0)) {
        if (!Secret && !downlink) {
            printf("lora-modem: unexpected line from the module: %s\n", line);
        }
        return;
    }
    text = line + Prefix_Len;
    while (*text == ' ') {
        text++;
    }
    if (Count < AT_LINES_MAX) {
        snprintf(Lines[Count], AT_LINE_MAX, "%s", text);
        Count++;
    }
    Last_Line_ms = now_ms;
    if (strcmp(text, "Done") == 0) {
        Done_Seen = true;
    } else if (is_refusal(text) || strstr(text, "Joined already")) {
        Final_Seen = true;
    }
}

enum at_event at_task(uint64_t now_ms)
{
    char line[SERIAL_LINE_MAX];
    enum serial_read result;
    bool quiet;

    while ((result = serial_read_line(line, sizeof(line))) == SERIAL_LINE) {
        on_line(line, now_ms);
    }
    if (result == SERIAL_ERROR) {
        Waiting = false;
        return AT_PORT_LOST;
    }
    if (!Waiting) {
        return AT_NONE;
    }
    quiet = (Count > 0) && (now_ms >= Last_Line_ms + QUIET_MS);
    if (Done_Seen || (quiet && ((Kind == AT_SHORT) || Final_Seen))) {
        Waiting = false;
        return AT_ANSWERED;
    }
    if (now_ms >= Deadline_ms) {
        Waiting = false;
        return AT_TIMEOUT;
    }
    return AT_NONE;
}

size_t at_line_count(void)
{
    return Count;
}

const char *at_line(size_t index)
{
    return (index < Count) ? Lines[index] : NULL;
}

const char *at_find(const char *text)
{
    size_t i;

    for (i = 0; i < Count; i++) {
        if (strstr(Lines[i], text)) {
            return Lines[i];
        }
    }
    return NULL;
}

const char *at_refusal(void)
{
    size_t i;

    for (i = 0; i < Count; i++) {
        if (is_refusal(Lines[i])) {
            return Lines[i];
        }
    }
    return NULL;
}

/*
 * AT+DR answers "DR0", or "DR0 (ADR DR2)" once ADR has changed the rate,
 * then one line per rate: "EU868 DR2  SF10 BW125K".
 */
bool at_parse_rate(unsigned *dr, unsigned *sf, unsigned *bw_khz)
{
    const char *adr;
    const char *rate;
    unsigned number;
    unsigned spreading;
    unsigned bandwidth;
    size_t i;

    if ((Count == 0) || (sscanf(Lines[0], "DR%u", dr) != 1)) {
        return false;
    }
    adr = strstr(Lines[0], "ADR DR");
    if (adr && (sscanf(adr, "ADR DR%u", &number) == 1)) {
        *dr = number;
    }
    for (i = 1; i < Count; i++) {
        rate = strstr(Lines[i], " DR");
        if (rate &&
            (sscanf(rate, " DR%u SF%u BW%uK", &number, &spreading,
                    &bandwidth) == 3) &&
            (number == *dr)) {
            *sf = spreading;
            *bw_khz = bandwidth;
            return true;
        }
    }
    return false;
}

/* AT+LW=LEN answers "LEN, 46". */
bool at_parse_length(size_t *len)
{
    const char *text = at_find("LEN");
    unsigned number;

    if (!text || (sscanf(text, "LEN, %u", &number) != 1)) {
        return false;
    }
    *len = number;
    return true;
}

/* A downlink after a frame: "RXWIN1, RSSI -107, SNR -13.0". */
bool at_parse_link(int *rssi, double *snr)
{
    const char *text = at_find("RSSI");

    text = text ? strstr(text, "RSSI") : NULL;
    return text && (sscanf(text, "RSSI %d, SNR %lf", rssi, snr) == 2);
}
