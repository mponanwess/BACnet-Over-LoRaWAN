/*
 * main.c - lora-sim: plays lora-modem over MQTT, for development without
 * a radio.
 *
 * It follows the contract of docs/interfaces.md. It publishes the state of
 * a simulated radio on bridge/modem/status, takes the frames published on
 * bridge/modem/tx, keeps the radio busy for the time on air plus the
 * receive windows, then reports on bridge/modem/tx/result. Each frame is
 * written to the log in hexadecimal, to check the TTN decoder.
 *
 * Settings, from the environment:
 *   LORA_SIM_DR            EU868 data rate: 0 (SF12, 51 bytes) to 5 (SF7)
 *   LORA_SIM_FAIL_EVERY    refuse one frame out of N for duty cycle, 0: never
 *   LORA_SIM_JOIN_DELAY_S  time before the "joined" state
 *   MQTT_HOST, MQTT_PORT   the broker
 */
#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <cjson/cJSON.h>
#include <mosquitto.h>

#include "bridge.h" /* time on air, the same as the orchestrator's */

#define TOPIC_STATUS "bridge/modem/status"
#define TOPIC_TX "bridge/modem/tx"
#define TOPIC_RESULT "bridge/modem/tx/result"
#define CLIENT_ID "bridge-lora-sim"
#define KEEPALIVE_S 30
#define QOS 1
#define LOOP_TIMEOUT_MS 100
#define RECONNECT_DELAY_MS 2000U
#define RECEIVE_WINDOWS_MS 2000U /* RX1 at 1 s, RX2 at 2 s after the uplink */
#define PAYLOAD_MAX 255

/* EU868 data rates of LoRaWAN, all at 125 kHz */
struct data_rate {
    uint8_t sf;
    uint16_t bw_khz;
    uint16_t max_payload;
};

static const struct data_rate EU868[] = {
    { 12, 125, 51 }, { 11, 125, 51 }, { 10, 125, 51 },
    { 9, 125, 115 }, { 8, 125, 222 }, { 7, 125, 222 },
};

#define DR_COUNT (sizeof(EU868) / sizeof(EU868[0]))

struct settings {
    unsigned dr;
    unsigned fail_every;
    unsigned join_delay_s;
    char mqtt_host[128];
    unsigned mqtt_port;
};

static struct settings Settings;
static struct mosquitto *Client;
static volatile sig_atomic_t Stop_Requested;
static bool Connected;
static bool Joined;
static uint64_t Join_At_ms;
static bool Busy;
static uint64_t Busy_Until_ms;
static double Busy_Id;
static unsigned Frame_Count;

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

/* --- Settings ---------------------------------------------------------- */

static bool read_number(
    const char *name, unsigned max, unsigned default_value, unsigned *out)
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
        (*end != '\0') || (number > max)) {
        fprintf(stderr, "lora-sim: %s must be a number up to %u\n", name, max);
        return false;
    }
    *out = (unsigned)number;
    return true;
}

static bool read_settings(struct settings *s)
{
    const char *host = getenv("MQTT_HOST");
    bool ok = true;

    ok = read_number("LORA_SIM_DR", DR_COUNT - 1, 0, &s->dr) && ok;
    ok = read_number("LORA_SIM_FAIL_EVERY", 1000000, 0, &s->fail_every) && ok;
    ok = read_number("LORA_SIM_JOIN_DELAY_S", 3600, 5, &s->join_delay_s) && ok;
    ok = read_number("MQTT_PORT", 65535, 1883, &s->mqtt_port) && ok;
    snprintf(
        s->mqtt_host, sizeof(s->mqtt_host), "%s",
        (host && host[0]) ? host : "mqtt");
    return ok;
}

/* --- Messages ---------------------------------------------------------- */

static void publish_json(const char *topic, cJSON *root, bool retain)
{
    char *json = cJSON_PrintUnformatted(root);
    int rc;

    if (!json) {
        return;
    }
    if (Connected) {
        rc = mosquitto_publish(
            Client, NULL, topic, (int)strlen(json), json, QOS, retain);
        if (rc != MOSQ_ERR_SUCCESS) {
            fprintf(
                stderr, "lora-sim: publish on %s failed: %s\n", topic,
                mosquitto_strerror(rc));
        }
    }
    cJSON_free(json);
}

static cJSON *status_json(const char *state)
{
    const struct data_rate *rate = &EU868[Settings.dr];
    cJSON *root = cJSON_CreateObject();

    if (!root) {
        return NULL;
    }
    cJSON_AddStringToObject(root, "state", state);
    cJSON_AddNumberToObject(root, "dr", (double)Settings.dr);
    cJSON_AddNumberToObject(root, "sf", (double)rate->sf);
    cJSON_AddNumberToObject(root, "bw_khz", (double)rate->bw_khz);
    cJSON_AddNumberToObject(root, "max_payload", (double)rate->max_payload);
    cJSON_AddBoolToObject(root, "busy", Busy);
    cJSON_AddNullToObject(root, "error");
    return root;
}

static void publish_status(void)
{
    cJSON *root = status_json(Joined ? "joined" : "joining");

    if (root) {
        publish_json(TOPIC_STATUS, root, true);
        cJSON_Delete(root);
    }
}

static void publish_result(double id, bool sent, const char *error)
{
    cJSON *root = cJSON_CreateObject();

    if (!root) {
        return;
    }
    cJSON_AddNumberToObject(root, "id", id);
    cJSON_AddBoolToObject(root, "sent", sent);
    cJSON_AddNumberToObject(root, "dr", (double)Settings.dr);
    if (error) {
        cJSON_AddStringToObject(root, "error", error);
    } else {
        cJSON_AddNullToObject(root, "error");
    }
    publish_json(TOPIC_RESULT, root, false);
    cJSON_Delete(root);
    if (!sent) {
        printf("frame %.0f refused: %s\n", id, error);
    }
}

/* Decodes a hexadecimal payload; returns its length, or -1 if invalid. */
static int decode_hex(const char *hex, uint8_t *out, size_t size)
{
    size_t len = strlen(hex);
    size_t i;
    unsigned byte;

    if ((len % 2) != 0 || (len / 2) > size) {
        return -1;
    }
    for (i = 0; i < len / 2; i++) {
        if (sscanf(&hex[2 * i], "%2x", &byte) != 1) {
            return -1;
        }
        out[i] = (uint8_t)byte;
    }
    return (int)(len / 2);
}

/* A frame from the orchestrator: accept it or refuse it, as a modem would. */
static void on_frame(const char *json)
{
    const struct data_rate *rate = &EU868[Settings.dr];
    cJSON *root = cJSON_Parse(json);
    const cJSON *id;
    const cJSON *fport;
    const cJSON *payload;
    uint8_t data[PAYLOAD_MAX];
    uint32_t airtime_us;
    int len;

    if (!root) {
        fprintf(stderr, "lora-sim: invalid JSON on %s\n", TOPIC_TX);
        return;
    }
    id = cJSON_GetObjectItemCaseSensitive(root, "id");
    fport = cJSON_GetObjectItemCaseSensitive(root, "fport");
    payload = cJSON_GetObjectItemCaseSensitive(root, "payload");
    if (!cJSON_IsNumber(id) || !cJSON_IsNumber(fport) ||
        !cJSON_IsString(payload)) {
        fprintf(stderr, "lora-sim: frame without id, fport or payload\n");
        cJSON_Delete(root);
        return;
    }
    len = decode_hex(payload->valuestring, data, sizeof(data));
    if (len < 0) {
        publish_result(id->valuedouble, false, "invalid payload");
    } else if (!Joined) {
        publish_result(id->valuedouble, false, "not joined");
    } else if (Busy) {
        publish_result(id->valuedouble, false, "busy");
    } else if ((unsigned)len > rate->max_payload) {
        publish_result(id->valuedouble, false, "payload too long");
    } else if ((Settings.fail_every > 0) &&
               ((++Frame_Count % Settings.fail_every) == 0)) {
        publish_result(id->valuedouble, false, "duty cycle");
    } else {
        airtime_us = bridge_airtime_us(rate->sf, rate->bw_khz, (size_t)len);
        printf(
            "frame %.0f: fport %d, %d bytes, %u ms on air at DR%u: %s\n",
            id->valuedouble, fport->valueint, len, airtime_us / 1000U,
            Settings.dr, payload->valuestring);
        Busy = true;
        Busy_Id = id->valuedouble;
        Busy_Until_ms = monotonic_ms() + (airtime_us / 1000U) +
            RECEIVE_WINDOWS_MS;
        publish_status();
    }
    cJSON_Delete(root);
}

/* --- MQTT -------------------------------------------------------------- */

static void on_connect(struct mosquitto *client, void *userdata, int rc)
{
    (void)userdata;
    if (rc != 0) {
        fprintf(
            stderr, "lora-sim: connection refused: %s\n",
            mosquitto_connack_string(rc));
        return;
    }
    Connected = true;
    printf(
        "lora-sim: connected to %s:%u\n", Settings.mqtt_host,
        Settings.mqtt_port);
    mosquitto_subscribe(client, NULL, TOPIC_TX, QOS);
    publish_status();
}

static void on_disconnect(struct mosquitto *client, void *userdata, int rc)
{
    (void)client;
    (void)userdata;
    Connected = false;
    if (rc != 0) {
        fprintf(stderr, "lora-sim: connection lost\n");
    }
}

static void on_message(
    struct mosquitto *client,
    void *userdata,
    const struct mosquitto_message *message)
{
    char json[1024];
    size_t len;

    (void)client;
    (void)userdata;
    if (strcmp(message->topic, TOPIC_TX) != 0) {
        return;
    }
    len = (size_t)message->payloadlen;
    if (len >= sizeof(json)) {
        fprintf(stderr, "lora-sim: message too long, ignored\n");
        return;
    }
    memcpy(json, message->payload, len);
    json[len] = '\0';
    on_frame(json);
}

static bool mqtt_start(void)
{
    cJSON *will_root;
    char *will;
    int rc;

    mosquitto_lib_init();
    Client = mosquitto_new(CLIENT_ID, true, NULL);
    if (!Client) {
        fprintf(stderr, "lora-sim: cannot create the MQTT client\n");
        return false;
    }
    mosquitto_connect_callback_set(Client, on_connect);
    mosquitto_disconnect_callback_set(Client, on_disconnect);
    mosquitto_message_callback_set(Client, on_message);

    /* if lora-sim dies, the broker publishes the offline state */
    will_root = status_json("offline");
    will = will_root ? cJSON_PrintUnformatted(will_root) : NULL;
    cJSON_Delete(will_root);
    if (!will) {
        return false;
    }
    mosquitto_will_set(Client, TOPIC_STATUS, (int)strlen(will), will, QOS, true);
    cJSON_free(will);

    rc = mosquitto_connect(
        Client, Settings.mqtt_host, (int)Settings.mqtt_port, KEEPALIVE_S);
    if (rc != MOSQ_ERR_SUCCESS) {
        fprintf(
            stderr, "lora-sim: cannot connect to %s:%u (%s), will retry\n",
            Settings.mqtt_host, Settings.mqtt_port, mosquitto_strerror(rc));
    }
    return true;
}

static void mqtt_stop(void)
{
    cJSON *root = status_json("offline");
    int i;

    if (root) {
        publish_json(TOPIC_STATUS, root, true);
        cJSON_Delete(root);
        for (i = 0; i < 5; i++) {
            mosquitto_loop(Client, 50, 1);
        }
    }
    mosquitto_disconnect(Client);
    mosquitto_destroy(Client);
    mosquitto_lib_cleanup();
}

/* --- Main loop --------------------------------------------------------- */

int main(void)
{
    struct sigaction action;
    uint64_t next_reconnect_ms = 0;
    uint64_t now;
    int rc;

    setvbuf(stdout, NULL, _IOLBF, 0);
    if (!read_settings(&Settings)) {
        return EXIT_FAILURE;
    }
    memset(&action, 0, sizeof(action));
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);

    printf(
        "lora-sim: DR%u (SF%u, %u bytes), join in %u s, refuse 1 frame "
        "out of %u\n",
        Settings.dr, EU868[Settings.dr].sf, EU868[Settings.dr].max_payload,
        Settings.join_delay_s, Settings.fail_every);
    Join_At_ms = monotonic_ms() + ((uint64_t)Settings.join_delay_s * 1000U);
    if (!mqtt_start()) {
        return EXIT_FAILURE;
    }

    while (!Stop_Requested) {
        rc = mosquitto_loop(Client, LOOP_TIMEOUT_MS, 1);
        now = monotonic_ms();
        if ((rc != MOSQ_ERR_SUCCESS) && (now >= next_reconnect_ms)) {
            Connected = false;
            next_reconnect_ms = now + RECONNECT_DELAY_MS;
            mosquitto_reconnect(Client);
        }
        if (!Joined && (now >= Join_At_ms)) {
            Joined = true;
            printf("lora-sim: joined\n");
            publish_status();
        }
        if (Busy && (now >= Busy_Until_ms)) {
            Busy = false;
            publish_result(Busy_Id, true, NULL);
            publish_status();
        }
    }
    printf("lora-sim: stopping\n");
    mqtt_stop();
    return EXIT_SUCCESS;
}
