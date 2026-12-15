/*
 * messages.c - JSON messages of the MQTT bus, see docs/interfaces.md.
 */
#include "messages.h"

#include <stdio.h>
#include <string.h>

#include <cjson/cJSON.h>

#define OBJECT_TYPE_MAX 1023U /* 10 bits in a BACnet object identifier */
#define OBJECT_INSTANCE_MAX 0x3FFFFFU /* 22 bits */

static int hex_digit(char c)
{
    if ((c >= '0') && (c <= '9')) {
        return c - '0';
    }
    if ((c >= 'A') && (c <= 'F')) {
        return c - 'A' + 10;
    }
    if ((c >= 'a') && (c <= 'f')) {
        return c - 'a' + 10;
    }
    return -1;
}

/* Decodes hexadecimal text; returns the length, or -1 if invalid. */
static long decode_hex(const char *hex, uint8_t *buf, size_t size)
{
    size_t len = strlen(hex);
    size_t i;
    int high;
    int low;

    if (((len % 2) != 0) || ((len / 2) > size)) {
        return -1;
    }
    for (i = 0; i < len / 2; i++) {
        high = hex_digit(hex[2 * i]);
        low = hex_digit(hex[(2 * i) + 1]);
        if ((high < 0) || (low < 0)) {
            return -1;
        }
        buf[i] = (uint8_t)((high << 4) | low);
    }
    return (long)(len / 2);
}

static bool number_in(const cJSON *item, double min, double max)
{
    return cJSON_IsNumber(item) && (item->valuedouble >= min) &&
        (item->valuedouble <= max);
}

bool messages_parse_value(
    const char *json,
    struct bridge_value *value,
    uint8_t *buf,
    size_t size,
    char *error,
    size_t error_size)
{
    cJSON *root = cJSON_Parse(json);
    const cJSON *object;
    const cJSON *type;
    const cJSON *instance;
    const cJSON *property;
    const cJSON *index;
    const cJSON *data;
    const cJSON *t_ms;
    long len;
    bool ok = false;

    error[0] = '\0';
    if (!root) {
        snprintf(error, error_size, "invalid JSON");
        return false;
    }
    object = cJSON_GetObjectItemCaseSensitive(root, "object");
    type = cJSON_GetArrayItem(object, 0);
    instance = cJSON_GetArrayItem(object, 1);
    property = cJSON_GetObjectItemCaseSensitive(root, "property");
    index = cJSON_GetObjectItemCaseSensitive(root, "index");
    data = cJSON_GetObjectItemCaseSensitive(root, "value");
    t_ms = cJSON_GetObjectItemCaseSensitive(root, "t_ms");

    if (!cJSON_IsArray(object) || !number_in(type, 0, OBJECT_TYPE_MAX) ||
        !number_in(instance, 0, OBJECT_INSTANCE_MAX)) {
        snprintf(error, error_size, "invalid object");
    } else if (!number_in(property, 0, 4194303.0)) {
        snprintf(error, error_size, "invalid property");
    } else if (index && !cJSON_IsNull(index)) {
        snprintf(error, error_size, "array element: not in format version 1");
    } else if (!cJSON_IsString(data) ||
               ((len = decode_hex(data->valuestring, buf, size)) < 0)) {
        snprintf(error, error_size, "invalid value");
    } else if (!number_in(t_ms, 0, 9007199254740991.0)) {
        snprintf(error, error_size, "invalid t_ms");
    } else {
        value->object_id = ((uint32_t)type->valuedouble << 22) |
            (uint32_t)instance->valuedouble;
        value->property = (uint32_t)property->valuedouble;
        value->data = buf;
        value->len = (size_t)len;
        value->t_ms = (uint64_t)t_ms->valuedouble;
        ok = true;
    }
    cJSON_Delete(root);
    return ok;
}

bool messages_parse_modem_status(const char *json, struct modem_status *status)
{
    cJSON *root = cJSON_Parse(json);
    const cJSON *state;
    const cJSON *sf;
    const cJSON *bw;
    const cJSON *max_payload;
    const cJSON *busy;
    bool ok = false;

    if (!root) {
        return false;
    }
    state = cJSON_GetObjectItemCaseSensitive(root, "state");
    sf = cJSON_GetObjectItemCaseSensitive(root, "sf");
    bw = cJSON_GetObjectItemCaseSensitive(root, "bw_khz");
    max_payload = cJSON_GetObjectItemCaseSensitive(root, "max_payload");
    busy = cJSON_GetObjectItemCaseSensitive(root, "busy");
    if (cJSON_IsString(state)) {
        memset(status, 0, sizeof(*status));
        status->known = true;
        status->joined = (strcmp(state->valuestring, "joined") == 0);
        status->busy = cJSON_IsTrue(busy);
        if (number_in(sf, 7, 12) && number_in(bw, 1, 1000) &&
            number_in(max_payload, 0, 255)) {
            status->sf = (uint8_t)sf->valuedouble;
            status->bw_khz = (uint16_t)bw->valuedouble;
            status->max_payload = (size_t)max_payload->valuedouble;
        } else {
            /* without a data rate, no frame can be built */
            status->joined = false;
        }
        ok = true;
    }
    cJSON_Delete(root);
    return ok;
}

bool messages_parse_tx_result(
    const char *json,
    uint32_t *id,
    bool *sent,
    char *error,
    size_t error_size)
{
    cJSON *root = cJSON_Parse(json);
    const cJSON *item_id;
    const cJSON *item_sent;
    const cJSON *item_error;
    bool ok = false;

    error[0] = '\0';
    if (!root) {
        return false;
    }
    item_id = cJSON_GetObjectItemCaseSensitive(root, "id");
    item_sent = cJSON_GetObjectItemCaseSensitive(root, "sent");
    item_error = cJSON_GetObjectItemCaseSensitive(root, "error");
    if (number_in(item_id, 0, 4294967295.0) && cJSON_IsBool(item_sent)) {
        *id = (uint32_t)item_id->valuedouble;
        *sent = cJSON_IsTrue(item_sent);
        if (cJSON_IsString(item_error)) {
            snprintf(error, error_size, "%s", item_error->valuestring);
        }
        ok = true;
    }
    cJSON_Delete(root);
    return ok;
}

char *messages_tx_json(
    uint32_t id, uint8_t fport, const uint8_t *payload, size_t len)
{
    static const char digits[] = "0123456789ABCDEF";
    char hex[(2 * 255) + 1];
    cJSON *root;
    char *json;
    size_t i;

    if (len > 255) {
        return NULL;
    }
    for (i = 0; i < len; i++) {
        hex[2 * i] = digits[payload[i] >> 4];
        hex[(2 * i) + 1] = digits[payload[i] & 0x0F];
    }
    hex[2 * len] = '\0';
    root = cJSON_CreateObject();
    if (!root) {
        return NULL;
    }
    cJSON_AddNumberToObject(root, "id", (double)id);
    cJSON_AddNumberToObject(root, "fport", (double)fport);
    cJSON_AddStringToObject(root, "payload", hex);
    json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return json;
}
