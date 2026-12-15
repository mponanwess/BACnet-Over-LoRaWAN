/*
 * mqtt.c - MQTT client of the orchestrator, built on libmosquitto.
 */
#include "mqtt.h"

#include <stdio.h>
#include <string.h>

#include <mosquitto.h>

#define CLIENT_ID "bridge-orchestrator"
#define KEEPALIVE_S 30
#define QOS 1
#define LOOP_TIMEOUT_MS 100
#define RECONNECT_DELAY_MS 2000U
#define MESSAGE_MAX 8192 /* a schedule in hexadecimal fits easily */

static const struct config *Config;
static struct mosquitto *Client;
static mqtt_message_cb On_Message;
static bool Connected;
static bool Down_Logged;
static uint64_t Next_Reconnect_ms;
static char Message[MESSAGE_MAX];

static void on_connect(struct mosquitto *client, void *userdata, int rc)
{
    (void)userdata;
    if (rc != 0) {
        fprintf(
            stderr, "mqtt: connection refused: %s\n",
            mosquitto_connack_string(rc));
        return;
    }
    Connected = true;
    Down_Logged = false;
    printf(
        "mqtt: connected to %s:%u\n", Config->mqtt_host,
        (unsigned)Config->mqtt_port);
    mosquitto_subscribe(client, NULL, TOPIC_VALUES, QOS);
    mosquitto_subscribe(client, NULL, TOPIC_MODEM_STATUS, QOS);
    mosquitto_subscribe(client, NULL, TOPIC_MODEM_RESULT, QOS);
}

static void on_disconnect(struct mosquitto *client, void *userdata, int rc)
{
    (void)client;
    (void)userdata;
    Connected = false;
    if (rc != 0) {
        fprintf(stderr, "mqtt: connection lost\n");
    }
}

static void on_message(
    struct mosquitto *client,
    void *userdata,
    const struct mosquitto_message *message)
{
    size_t len = (size_t)message->payloadlen;

    (void)client;
    (void)userdata;
    if (len >= sizeof(Message)) {
        fprintf(stderr, "mqtt: message on %s too long, ignored\n",
                message->topic);
        return;
    }
    memcpy(Message, message->payload, len);
    Message[len] = '\0';
    On_Message(message->topic, Message);
}

bool mqtt_init(const struct config *cfg, mqtt_message_cb handler)
{
    int rc;

    Config = cfg;
    On_Message = handler;
    mosquitto_lib_init();
    /* clean_session false: the broker keeps the session across restarts */
    Client = mosquitto_new(CLIENT_ID, false, NULL);
    if (!Client) {
        fprintf(stderr, "mqtt: cannot create the client\n");
        return false;
    }
    mosquitto_connect_callback_set(Client, on_connect);
    mosquitto_disconnect_callback_set(Client, on_disconnect);
    mosquitto_message_callback_set(Client, on_message);
    rc = mosquitto_connect(Client, cfg->mqtt_host, cfg->mqtt_port, KEEPALIVE_S);
    if (rc != MOSQ_ERR_SUCCESS) {
        fprintf(
            stderr, "mqtt: cannot connect to %s:%u (%s), will retry\n",
            cfg->mqtt_host, (unsigned)cfg->mqtt_port, mosquitto_strerror(rc));
        Down_Logged = true;
    }
    return true;
}

void mqtt_task(uint64_t now_ms)
{
    int rc = mosquitto_loop(Client, LOOP_TIMEOUT_MS, 1);

    if (rc == MOSQ_ERR_SUCCESS) {
        return;
    }
    Connected = false;
    if (now_ms < Next_Reconnect_ms) {
        return;
    }
    Next_Reconnect_ms = now_ms + RECONNECT_DELAY_MS;
    rc = mosquitto_reconnect(Client);
    if ((rc != MOSQ_ERR_SUCCESS) && !Down_Logged) {
        fprintf(
            stderr, "mqtt: broker unreachable (%s), retrying every %u ms\n",
            mosquitto_strerror(rc), RECONNECT_DELAY_MS);
        Down_Logged = true;
    }
}

bool mqtt_connected(void)
{
    return Connected;
}

bool mqtt_publish(const char *topic, const char *payload)
{
    int rc;

    if (!Connected) {
        return false;
    }
    rc = mosquitto_publish(
        Client, NULL, topic, (int)strlen(payload), payload, QOS, false);
    if (rc != MOSQ_ERR_SUCCESS) {
        fprintf(
            stderr, "mqtt: publish on %s failed: %s\n", topic,
            mosquitto_strerror(rc));
        return false;
    }
    return true;
}

void mqtt_shutdown(void)
{
    mosquitto_disconnect(Client);
    mosquitto_loop(Client, 50, 1);
    mosquitto_destroy(Client);
    mosquitto_lib_cleanup();
}
