/*
 * main.c - orchestrator: builds the LoRaWAN frames from the values read by
 * bacnet-client, within the airtime budget.
 *
 * All the logic is in the bridge library; this service connects it to the
 * MQTT bus. It sends one frame at a time: a frame is built when the radio
 * is joined and free and the values have gathered, and the next one waits
 * for the report of the radio, or for TX_TIMEOUT_S seconds. The state of the library is saved after
 * each frame sent, and read again at startup.
 */
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <cjson/cJSON.h>

#include "bridge.h"
#include "config.h"
#include "messages.h"
#include "mqtt.h"
#include "state.h"

#define STATS_PERIOD_MS 60000U
#define ERROR_MAX 128
#define VALUE_BUFFER 1476 /* largest BACnet value: a full APDU */

static struct config Config;
static struct bridge Bridge;
static struct modem_status Modem;
static volatile sig_atomic_t Stop_Requested;

static bool Frame_In_Flight;
static uint32_t Frame_Id = 1;
static uint64_t Frame_Deadline_ms;
static uint8_t Frame[BRIDGE_VALUE_MAX + BRIDGE_RECORD_HEADER];

static void on_signal(int signum)
{
    (void)signum;
    Stop_Requested = 1;
}

static uint64_t monotonic_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ((uint64_t)ts.tv_sec * 1000U) + ((uint64_t)ts.tv_nsec / 1000000U);
}

static void log_stats(uint64_t now_ms)
{
    struct bridge_stats stats;

    bridge_get_stats(&Bridge, now_ms, &stats);
    printf(
        "orchestrator: %lu values waiting, %lu objects and properties, "
        "%lu frames sent, budget %lu ms\n",
        (unsigned long)stats.pending, (unsigned long)stats.keys,
        (unsigned long)stats.frames_sent, (unsigned long)stats.budget_ms);
}

/* A value too long to fit alone in a frame at the current rate. */
static void on_drop(uint32_t object_id, uint8_t property, size_t len, void *ctx)
{
    (void)ctx;
    printf(
        "orchestrator: object %lu,%lu property %u: %lu bytes do not fit in "
        "a frame at SF%u, dropped until its next change\n",
        (unsigned long)(object_id >> 22),
        (unsigned long)(object_id & 0x3FFFFFU), (unsigned)property,
        (unsigned long)len, (unsigned)Modem.sf);
}

static void on_value(const char *json)
{
    static const char *const reasons[] = {
        "queued", "unchanged", "property above 255", "value too long",
        "table full",
    };
    uint8_t data[VALUE_BUFFER];
    struct bridge_value value;
    enum bridge_result result;
    char error[ERROR_MAX];

    if (!messages_parse_value(json, &value, data, sizeof(data), error,
                              sizeof(error))) {
        printf("orchestrator: value ignored: %s\n", error);
        return;
    }
    result = bridge_on_value(&Bridge, &value, monotonic_ms());
    if ((result != BRIDGE_QUEUED) && (result != BRIDGE_UNCHANGED)) {
        printf(
            "orchestrator: object %lu,%lu property %lu ignored: %s\n",
            (unsigned long)(value.object_id >> 22),
            (unsigned long)(value.object_id & 0x3FFFFFU),
            (unsigned long)value.property, reasons[result]);
    }
}

static void on_modem_status(const char *json)
{
    struct modem_status status;

    if (!messages_parse_modem_status(json, &status)) {
        return;
    }
    if ((status.joined != Modem.joined) || (status.sf != Modem.sf) ||
        (status.max_payload != Modem.max_payload) || !Modem.known) {
        printf(
            "orchestrator: radio %s, SF%u, %lu bytes per frame\n",
            status.joined ? "joined" : "not joined", (unsigned)status.sf,
            (unsigned long)status.max_payload);
    }
    Modem = status;
}

static void on_tx_result(const char *json)
{
    char error[ERROR_MAX];
    uint32_t id;
    bool sent;

    if (!messages_parse_tx_result(json, &id, &sent, error, sizeof(error)) ||
        !Frame_In_Flight || (id != Frame_Id - 1)) {
        return;
    }
    Frame_In_Flight = false;
    bridge_on_tx_result(&Bridge, monotonic_ms(), sent);
    if (sent) {
        printf("orchestrator: frame %lu sent\n", (unsigned long)id);
        if (!state_save(&Bridge, Config.state_file)) {
            fprintf(stderr, "orchestrator: cannot save %s\n", Config.state_file);
        }
    } else {
        printf(
            "orchestrator: frame %lu refused by the radio: %s\n",
            (unsigned long)id, error);
    }
}

static void on_message(const char *topic, const char *payload)
{
    if (strcmp(topic, TOPIC_VALUES) == 0) {
        on_value(payload);
    } else if (strcmp(topic, TOPIC_MODEM_STATUS) == 0) {
        on_modem_status(payload);
    } else if (strcmp(topic, TOPIC_MODEM_RESULT) == 0) {
        on_tx_result(payload);
    }
}

static size_t count_records(const uint8_t *frame, size_t len)
{
    size_t count = 0;
    size_t used = 0;

    while (used + BRIDGE_RECORD_HEADER <= len) {
        used += BRIDGE_RECORD_HEADER + frame[used + 6];
        count++;
    }
    return count;
}

/* Builds and publishes the next frame, if the radio and the budget allow. */
static void send_next_frame(uint64_t now_ms)
{
    struct bridge_radio radio;
    struct bridge_stats stats;
    uint8_t fport = 0;
    size_t len;
    char *json;

    if (Frame_In_Flight || !mqtt_connected() || !Modem.joined || Modem.busy) {
        return;
    }
    radio.sf = Modem.sf;
    radio.bw_khz = Modem.bw_khz;
    radio.max_payload = Modem.max_payload;
    len = bridge_next_frame(&Bridge, now_ms, &radio, Frame, sizeof(Frame),
                            &fport);
    if (len == 0) {
        return;
    }
    json = messages_tx_json(Frame_Id, fport, Frame, len);
    if (!json || !mqtt_publish(TOPIC_MODEM_TX, json)) {
        bridge_on_tx_result(&Bridge, now_ms, false);
        cJSON_free(json);
        return;
    }
    cJSON_free(json);
    bridge_get_stats(&Bridge, now_ms, &stats);
    printf(
        "orchestrator: frame %lu: %lu values, %lu bytes, %lu ms on air at "
        "SF%u, budget left %lu ms\n",
        (unsigned long)Frame_Id, (unsigned long)count_records(Frame, len),
        (unsigned long)len,
        (unsigned long)(bridge_airtime_us(radio.sf, radio.bw_khz, len) / 1000U),
        (unsigned)radio.sf, (unsigned long)stats.budget_ms);
    Frame_In_Flight = true;
    Frame_Deadline_ms = now_ms + ((uint64_t)Config.tx_timeout_s * 1000U);
    Frame_Id++;
}

int main(void)
{
    struct bridge_config bridge_cfg;
    struct sigaction action;
    uint64_t next_stats_ms;
    uint64_t now;

    setvbuf(stdout, NULL, _IOLBF, 0);
    if (!config_load(&Config)) {
        fprintf(stderr, "orchestrator: invalid configuration, stopping\n");
        return EXIT_FAILURE;
    }
    memset(&action, 0, sizeof(action));
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);

    memset(&bridge_cfg, 0, sizeof(bridge_cfg));
    bridge_cfg.budget_ms_per_day = Config.budget_ms_per_day;
    bridge_cfg.aging_frames = Config.aging_frames;
    bridge_cfg.gather_quiet_ms = Config.gather_quiet_ms;
    bridge_cfg.gather_max_ms = Config.gather_max_s * 1000U;
    bridge_cfg.on_drop = on_drop;
    now = monotonic_ms();
    bridge_init(&Bridge, &bridge_cfg, now);
    if (state_load(&Bridge, Config.state_file, now)) {
        printf("orchestrator: state read from %s\n", Config.state_file);
    } else {
        printf("orchestrator: no saved state, starting afresh\n");
    }
    printf(
        "orchestrator: budget %lu ms per day, priority +1 every %lu frames, "
        "frames after %lu ms of silence or %lu s at most\n",
        (unsigned long)Config.budget_ms_per_day,
        (unsigned long)Config.aging_frames,
        (unsigned long)Config.gather_quiet_ms,
        (unsigned long)Config.gather_max_s);
    log_stats(now);
    if (!mqtt_init(&Config, on_message)) {
        return EXIT_FAILURE;
    }

    next_stats_ms = now + STATS_PERIOD_MS;
    while (!Stop_Requested) {
        mqtt_task(monotonic_ms());
        now = monotonic_ms();
        if (Frame_In_Flight && (now >= Frame_Deadline_ms)) {
            printf(
                "orchestrator: frame %lu: no report from the radio after %lu s\n",
                (unsigned long)(Frame_Id - 1),
                (unsigned long)Config.tx_timeout_s);
            Frame_In_Flight = false;
            bridge_on_tx_result(&Bridge, now, false);
        }
        send_next_frame(now);
        if (now >= next_stats_ms) {
            log_stats(now);
            next_stats_ms = now + STATS_PERIOD_MS;
        }
    }

    printf("orchestrator: stopping\n");
    if (!state_save(&Bridge, Config.state_file)) {
        fprintf(stderr, "orchestrator: cannot save %s\n", Config.state_file);
    }
    mqtt_shutdown();
    return EXIT_SUCCESS;
}
