/*
 * mqtt.c - MQTT side of bacnet-client, built on libmosquitto and cJSON.
 *
 * The broker has no persistence: after each reconnection, the last object
 * list and the last state are published again. If bacnet-client dies, the broker publishes the last will,
 * which is the offline state.
 */
#include "mqtt.h"

#include <stdio.h>
#include <string.h>

#include <cjson/cJSON.h>
#include <mosquitto.h>

#define TOPIC_VALUES "bridge/values"
#define TOPIC_OBJECTS "bridge/bacnet/objects"
#define TOPIC_STATUS "bridge/bacnet/status"
#define CLIENT_ID "bridge-bacnet-client"
#define KEEPALIVE_S 30
#define RECONNECT_DELAY_MS 2000U
#define QOS 1
#define SHUTDOWN_LOOPS 10 /* about 500 ms to send the offline state */

static const struct config *Config;
static struct mosquitto *Client;
static bool Connected;
static bool Connection_Event; /* set by each connection, cleared when read */
static bool Down_Logged;
static uint64_t Next_Reconnect_ms;
/* JSON messages published again after a reconnection */
static char *Last_Objects;
static char *Last_Status;

/* Value bytes in hexadecimal: two characters per byte. */
static char Hex_Buf[(2 * MAX_APDU) + 1];

static const char *state_name(enum client_state state)
{
    switch (state) {
        case CLIENT_ONLINE:
            return "online";
        case CLIENT_UNREACHABLE:
            return "unreachable";
        case CLIENT_ERROR:
            return "error";
        case CLIENT_OFFLINE:
        default:
            return "offline";
    }
}

/* Returns the status as JSON, to release with cJSON_free(), or NULL. */
static char *status_json(const struct client_status *status)
{
    cJSON *root = cJSON_CreateObject();
    char *json = NULL;

    if (!root) {
        return NULL;
    }
    cJSON_AddStringToObject(root, "state", state_name(status->state));
    cJSON_AddStringToObject(root, "controller", Config->controller_ip);
    if (status->device_known) {
        cJSON_AddNumberToObject(root, "device", (double)status->device);
    } else {
        cJSON_AddNullToObject(root, "device");
    }
    if (status->error) {
        cJSON_AddStringToObject(root, "error", status->error);
    } else {
        cJSON_AddNullToObject(root, "error");
    }
    json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return json;
}

static void publish(const char *topic, const char *payload, bool retain)
{
    int rc;

    if (!Connected) {
        fprintf(stderr, "mqtt: not connected, %s message dropped\n", topic);
        return;
    }
    rc = mosquitto_publish(
        Client, NULL, topic, (int)strlen(payload), payload, QOS, retain);
    if (rc != MOSQ_ERR_SUCCESS) {
        fprintf(
            stderr, "mqtt: publish on %s failed: %s\n", topic,
            mosquitto_strerror(rc));
    }
}

static void on_connect(struct mosquitto *client, void *userdata, int rc)
{
    (void)client;
    (void)userdata;
    if (rc != 0) {
        fprintf(
            stderr, "mqtt: connection refused: %s\n",
            mosquitto_connack_string(rc));
        return;
    }
    Connected = true;
    Connection_Event = true;
    Down_Logged = false;
    printf(
        "mqtt: connected to %s:%u\n", Config->mqtt_host,
        (unsigned)Config->mqtt_port);
    if (Last_Objects) {
        publish(TOPIC_OBJECTS, Last_Objects, true);
    }
    if (Last_Status) {
        publish(TOPIC_STATUS, Last_Status, true);
    }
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

bool mqtt_init(const struct config *cfg)
{
    struct client_status offline = { CLIENT_OFFLINE, false, 0, NULL };
    char *will;
    int rc;

    Config = cfg;
    mosquitto_lib_init();
    Client = mosquitto_new(CLIENT_ID, true, NULL);
    if (!Client) {
        fprintf(stderr, "mqtt: cannot create the client\n");
        return false;
    }
    mosquitto_connect_callback_set(Client, on_connect);
    mosquitto_disconnect_callback_set(Client, on_disconnect);

    /* if bacnet-client dies, the broker publishes the offline state */
    will = status_json(&offline);
    if (!will) {
        fprintf(stderr, "mqtt: cannot build the last will\n");
        return false;
    }
    rc = mosquitto_will_set(
        Client, TOPIC_STATUS, (int)strlen(will), will, QOS, true);
    cJSON_free(will);
    if (rc != MOSQ_ERR_SUCCESS) {
        fprintf(stderr, "mqtt: cannot set the last will: %s\n",
                mosquitto_strerror(rc));
        return false;
    }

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
    int rc = mosquitto_loop(Client, 0, 1);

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

bool mqtt_take_connection_event(void)
{
    bool event = Connection_Event;

    Connection_Event = false;
    return event;
}

void mqtt_publish_value(const struct bacnet_value *value)
{
    static const char digits[] = "0123456789ABCDEF";
    cJSON *root;
    cJSON *object;
    char *json;
    size_t i;

    if (value->data_len > MAX_APDU) {
        fprintf(stderr, "mqtt: value too long, dropped\n");
        return;
    }
    for (i = 0; i < value->data_len; i++) {
        Hex_Buf[2 * i] = digits[value->data[i] >> 4];
        Hex_Buf[(2 * i) + 1] = digits[value->data[i] & 0x0F];
    }
    Hex_Buf[2 * value->data_len] = '\0';

    root = cJSON_CreateObject();
    object = cJSON_CreateArray();
    if (!root || !object) {
        cJSON_Delete(root);
        cJSON_Delete(object);
        return;
    }
    cJSON_AddItemToArray(
        object, cJSON_CreateNumber((double)value->object_type));
    cJSON_AddItemToArray(
        object, cJSON_CreateNumber((double)value->object_instance));

    cJSON_AddNumberToObject(root, "device", (double)value->device);
    cJSON_AddItemToObject(root, "object", object);
    cJSON_AddNumberToObject(root, "property", (double)value->property);
    if (value->array_index == BACNET_ARRAY_ALL) {
        cJSON_AddNullToObject(root, "index");
    } else {
        cJSON_AddNumberToObject(root, "index", (double)value->array_index);
    }
    cJSON_AddStringToObject(root, "value", Hex_Buf);
    if (value->text) {
        cJSON_AddStringToObject(root, "text", value->text);
    } else {
        cJSON_AddNullToObject(root, "text");
    }
    cJSON_AddNumberToObject(root, "t_ms", (double)value->t_ms);

    json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (json) {
        printf("value: %s\n", json);
        publish(TOPIC_VALUES, json, false);
        cJSON_free(json);
    }
}

void mqtt_publish_objects(const struct bacnet_object_list *list)
{
    cJSON *root = cJSON_CreateObject();
    cJSON *objects = cJSON_CreateArray();
    cJSON *pair;
    char *json;
    size_t i;

    if (!root || !objects) {
        cJSON_Delete(root);
        cJSON_Delete(objects);
        return;
    }
    for (i = 0; i < list->count; i++) {
        pair = cJSON_CreateArray();
        if (!pair) {
            break;
        }
        cJSON_AddItemToArray(
            pair, cJSON_CreateNumber((double)list->objects[i].type));
        cJSON_AddItemToArray(
            pair, cJSON_CreateNumber((double)list->objects[i].instance));
        cJSON_AddItemToArray(objects, pair);
    }
    cJSON_AddNumberToObject(root, "device", (double)list->device);
    if (list->revision_known) {
        cJSON_AddNumberToObject(root, "revision", (double)list->revision);
    } else {
        cJSON_AddNullToObject(root, "revision");
    }
    cJSON_AddNumberToObject(root, "count", (double)list->count);
    cJSON_AddItemToObject(root, "objects", objects);

    json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) {
        return;
    }
    cJSON_free(Last_Objects);
    Last_Objects = json;
    printf(
        "objects: device %lu, %lu objects\n", (unsigned long)list->device,
        (unsigned long)list->count);
    publish(TOPIC_OBJECTS, json, true);
}

void mqtt_publish_status(const struct client_status *status)
{
    char *json = status_json(status);

    if (!json) {
        return;
    }
    cJSON_free(Last_Status);
    Last_Status = json;
    printf("status: %s\n", json);
    publish(TOPIC_STATUS, json, true);
}

void mqtt_shutdown(void)
{
    struct client_status offline = { CLIENT_OFFLINE, false, 0, NULL };
    char *json = status_json(&offline);
    int i;

    if (json && Connected) {
        publish(TOPIC_STATUS, json, true);
        /* give libmosquitto time to send it before disconnecting */
        for (i = 0; i < SHUTDOWN_LOOPS; i++) {
            mosquitto_loop(Client, 50, 1);
        }
    }
    cJSON_free(json);
    mosquitto_disconnect(Client);
    mosquitto_destroy(Client);
    mosquitto_lib_cleanup();
    cJSON_free(Last_Status);
    Last_Status = NULL;
    cJSON_free(Last_Objects);
    Last_Objects = NULL;
}
