/*
 * bacnet.c - BACnet side of bacnet-client, built on bacnet-stack.
 *
 * One confirmed request at a time, in phases:
 *   IDENTIFY        Object_Identifier of device 4194303 at the controller
 *                   address: this wildcard instance designates the device
 *                   that receives the request, so no broadcast is needed.
 *   REVISION        Database_Revision, which changes with the object list.
 *   LIST_COUNT      Object_List[0]: the number of objects.
 *   LIST_ITEMS      Object_List[1..N], one element per request: this works
 *                   even with controllers that do not segment their answers.
 *   SUBSCRIBE       SubscribeCOV for each object to subscribe or to renew.
 *                   A refused object is read in cycles instead.
 *   POLL            the watched properties that COV does not cover; during
 *                   a refresh cycle, the covered ones too.
 *   CHECK_REVISION  end of cycle: if the revision changed, discover again.
 * COV notifications arrive at any time and go through the same change filter
 * as the values read. bacnet-stack retries a request and declares it failed
 * after its timeouts. Without an answer, the bridge identifies the controller
 * again.
 */
#include "bacnet.h"

#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "bacnet/apdu.h"
#include "bacnet/bacaddr.h"
#include "bacnet/bacapp.h"
#include "bacnet/bactext.h"
#include "bacnet/cov.h"
#include "bacnet/npdu.h"
#include "bacnet/rp.h"
#include "bacnet/basic/object/device.h"
#include "bacnet/basic/services.h"
#include "bacnet/basic/tsm/tsm.h"
#include "bacnet/datalink/datalink.h"
#include "bacnet/datalink/dlenv.h"

#define RECEIVE_TIMEOUT_MS 100
#define TEXT_MAX 256
#define SUBSCRIBER_PROCESS_ID 1U
#define SHUTDOWN_BUDGET_MS 5000U /* docker stop waits 10 s before killing */

enum phase {
    PHASE_IDENTIFY,
    PHASE_REVISION,
    PHASE_LIST_COUNT,
    PHASE_LIST_ITEMS,
    PHASE_SUBSCRIBE,
    PHASE_POLL,
    PHASE_CHECK_REVISION
};

static const struct config *Config;
static bacnet_value_cb On_Value;
static bacnet_objects_cb On_Objects;
static bacnet_status_cb On_Status;

static BACNET_ADDRESS Controller_Address;
static bool Device_Known;
static uint32_t Controller_Device;
static bool Revision_Known;
static uint32_t Revision;

static enum phase Phase = PHASE_IDENTIFY;
static uint32_t List_Count;
static uint32_t List_Index; /* 1-based, like Object_List */
static size_t Sub_Object; /* cursor of the subscribe pass */
static unsigned Sub_Done;
static unsigned Sub_Refused;
static size_t Poll_Object; /* cursor of the poll cycle */
static uint8_t Poll_Property;
static bool Cycle_Starting = true;
static uint64_t Cycle_Start_ms;
static bool Refresh_Cycle; /* this cycle reads the covered properties too */
static bool Refresh_Requested; /* refresh at the end of the current cycle */
static uint64_t Next_Refresh_ms;

static bool Paused;
static bool Shutting_Down;
static unsigned Cancel_Acked;
static bool Request_Pending;
static uint8_t Request_Invoke_ID;
static bool Request_Answered; /* ack, error, abort or reject received */
static uint64_t Next_Request_ms;
static uint64_t Last_Task_ms;
static uint64_t Now_ms;

static bool Status_Reported;
static enum client_state Last_State;
static char Last_Error[TEXT_MAX];

static uint8_t Rx_Buf[MAX_MPDU];
static uint8_t Value_Buf[MAX_APDU]; /* a notified value, encoded again */
static BACNET_COV_NOTIFICATION Confirmed_Cov_Callback;
static BACNET_COV_NOTIFICATION Unconfirmed_Cov_Callback;

static uint64_t period_ms(uint32_t seconds)
{
    return (uint64_t)seconds * 1000U;
}

/* Monotonic clock, for the shutdown, which runs outside bacnet_task(). */
static uint64_t clock_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ((uint64_t)ts.tv_sec * 1000U) + ((uint64_t)ts.tv_nsec / 1000000U);
}

static bool cov_enabled(void)
{
    return Config->cov_lifetime_s > 0;
}

/* Reports the state, only when it or its error message changes. */
static void report_status(enum client_state state, const char *error)
{
    struct client_status status;
    const char *text = error ? error : "";

    if (Status_Reported && (state == Last_State) &&
        (strcmp(text, Last_Error) == 0)) {
        return;
    }
    Status_Reported = true;
    Last_State = state;
    snprintf(Last_Error, sizeof(Last_Error), "%s", text);

    status.state = state;
    status.device_known = Device_Known;
    status.device = Controller_Device;
    status.error = error ? Last_Error : NULL;
    On_Status(&status);
}

/* BACnet/IP address: 4 bytes of IPv4 address, then the UDP port. */
static bool controller_address_init(const struct config *cfg)
{
    struct in_addr ip;

    if (inet_pton(AF_INET, cfg->controller_ip, &ip) != 1) {
        return false;
    }
    memset(&Controller_Address, 0, sizeof(Controller_Address));
    memcpy(&Controller_Address.mac[0], &ip.s_addr, 4); /* network order */
    Controller_Address.mac[4] = (uint8_t)(cfg->controller_port >> 8);
    Controller_Address.mac[5] = (uint8_t)(cfg->controller_port & 0xFF);
    Controller_Address.mac_len = 6;
    Controller_Address.net = 0; /* local network, no router */
    Controller_Address.len = 0;
    return true;
}

/* True if the answer belongs to the request in progress. */
static bool is_current_request(BACNET_ADDRESS *src, uint8_t invoke_id)
{
    return Request_Pending && (invoke_id == Request_Invoke_ID) &&
        bacnet_address_same(&Controller_Address, src);
}

static bool answer_value(
    const BACNET_READ_PROPERTY_DATA *data, BACNET_APPLICATION_DATA_VALUE *value)
{
    return bacapp_decode_application_data(
               data->application_data, (uint32_t)data->application_data_len,
               value) > 0;
}

static bool answer_unsigned(
    const BACNET_READ_PROPERTY_DATA *data, uint32_t *number)
{
    BACNET_APPLICATION_DATA_VALUE value;

    if (!answer_value(data, &value) ||
        (value.tag != BACNET_APPLICATION_TAG_UNSIGNED_INT)) {
        return false;
    }
    *number = (uint32_t)value.type.Unsigned_Int;
    return true;
}

static bool answer_object_id(
    const BACNET_READ_PROPERTY_DATA *data,
    BACNET_OBJECT_TYPE *type,
    uint32_t *instance)
{
    BACNET_APPLICATION_DATA_VALUE value;

    if (!answer_value(data, &value) ||
        (value.tag != BACNET_APPLICATION_TAG_OBJECT_ID)) {
        return false;
    }
    *type = value.type.Object_Id.type;
    *instance = value.type.Object_Id.instance;
    return true;
}

/* Human-readable value, from bacnet-stack; empty if it cannot print it. */
static void value_to_text(
    BACNET_OBJECT_TYPE type,
    uint32_t instance,
    BACNET_PROPERTY_ID property,
    BACNET_ARRAY_INDEX array_index,
    BACNET_APPLICATION_DATA_VALUE *value,
    char *text,
    size_t size)
{
    BACNET_OBJECT_PROPERTY_VALUE object_value;

    text[0] = '\0';
    object_value.object_type = type;
    object_value.object_instance = instance;
    object_value.object_property = property;
    object_value.array_index = array_index;
    object_value.value = value;
    bacapp_snprintf_value(text, size, &object_value);
}

/* Publishes a value if it changed since the previous read or notification. */
static void report_value(
    const struct watched_object *object,
    struct watched_property *property,
    BACNET_ARRAY_INDEX array_index,
    const uint8_t *data,
    size_t len,
    BACNET_APPLICATION_DATA_VALUE *decoded)
{
    struct bacnet_value value;
    char text[TEXT_MAX];

    if (!objects_value_changed(property, data, len)) {
        return;
    }
    text[0] = '\0';
    if (decoded) {
        value_to_text(
            object->type, object->instance, property->id, array_index, decoded,
            text, sizeof(text));
    }
    value.device = Controller_Device;
    value.object_type = object->type;
    value.object_instance = object->instance;
    value.property = property->id;
    value.array_index = array_index;
    value.data = data;
    value.data_len = len;
    value.text = text[0] ? text : NULL;
    value.t_ms = Now_ms;
    On_Value(&value);
}

/* --- Phases ------------------------------------------------------------ */

/* Without an answer, or after a failed discovery: start again later. */
static void restart_later(void)
{
    Device_Known = false;
    Phase = PHASE_IDENTIFY;
    Next_Request_ms = Now_ms + period_ms(Config->poll_period_s);
}

static void start_list(void)
{
    objects_clear();
    Phase = PHASE_LIST_COUNT;
}

/* A subscription to make, or to renew before the next cycle ends. */
static bool subscription_due(const struct watched_object *object)
{
    if (object->cov == COV_PENDING) {
        return true;
    }
    return (object->cov == COV_ACTIVE) &&
        (object->cov_renew_ms <= Now_ms + period_ms(Config->poll_period_s));
}

/* Moves the subscribe cursor to the next object due; false at the end. */
static bool subscribe_seek(void)
{
    const struct watched_object *table = objects_table();
    size_t count = objects_count();

    while (Sub_Object < count) {
        if (subscription_due(&table[Sub_Object])) {
            return true;
        }
        Sub_Object++;
    }
    return false;
}

/* Moves the poll cursor to the next property to read; false at the end. */
static bool cursor_seek(void)
{
    const struct watched_object *table = objects_table();
    size_t count = objects_count();
    const struct watched_property *property;

    while (Poll_Object < count) {
        while (Poll_Property < table[Poll_Object].property_count) {
            property = &table[Poll_Object].properties[Poll_Property];
            if (property->enabled && (!property->covered || Refresh_Cycle)) {
                return true;
            }
            Poll_Property++;
        }
        Poll_Object++;
        Poll_Property = 0;
    }
    return false;
}

static void start_cycle(void)
{
    Phase = PHASE_POLL;
    Poll_Object = 0;
    Poll_Property = 0;
    Cycle_Starting = true;
}

/* Before a cycle: subscribe or renew if needed, else read at once. */
static void start_subscriptions_or_cycle(void)
{
    Sub_Object = 0;
    if (cov_enabled() && subscribe_seek()) {
        Phase = PHASE_SUBSCRIBE;
        Sub_Object = 0;
        Sub_Done = 0;
        Sub_Refused = 0;
    } else {
        start_cycle();
    }
}

static void end_subscriptions(void)
{
    printf(
        "bacnet: COV: %u subscribed, %u refused, %lu properties read in "
        "each cycle\n",
        Sub_Done, Sub_Refused, (unsigned long)objects_polled_count());
    start_cycle();
    Next_Request_ms = Now_ms;
}

static void next_subscription(void)
{
    Sub_Object++;
    if (!subscribe_seek()) {
        end_subscriptions();
    }
}

static void end_cycle(void)
{
    uint64_t next = Cycle_Start_ms + period_ms(Config->poll_period_s);

    Refresh_Cycle = false;
    if (Refresh_Requested || (Now_ms >= Next_Refresh_ms)) {
        /* the next cycle reads every property and publishes every value */
        objects_forget_values();
        Refresh_Cycle = true;
        Refresh_Requested = false;
        Next_Refresh_ms = Now_ms + period_ms(Config->refresh_period_s);
        printf("bacnet: refresh, every value is read and published again\n");
    }
    Next_Request_ms = (next > Now_ms) ? next : Now_ms;
    start_subscriptions_or_cycle();
}

/* After the last property: check the revision, or end the cycle at once. */
static void end_of_properties(void)
{
    if (Revision_Known) {
        Phase = PHASE_CHECK_REVISION;
    } else {
        end_cycle();
    }
}

static void next_property(void)
{
    Poll_Property++;
    if (!cursor_seek()) {
        end_of_properties();
    }
}

static void finish_discovery(void)
{
    struct bacnet_object_list list;

    list.device = Controller_Device;
    list.revision_known = Revision_Known;
    list.revision = Revision;
    list.count = objects_count();
    list.objects = objects_table();
    printf(
        "bacnet: %lu objects, %lu properties watched\n",
        (unsigned long)list.count, (unsigned long)objects_watched_count());
    On_Objects(&list);
    /* the first cycle reads everything, whatever COV notifies */
    Refresh_Cycle = true;
    Next_Refresh_ms = Now_ms + period_ms(Config->refresh_period_s);
    Next_Request_ms = Now_ms;
    start_subscriptions_or_cycle();
}

/* --- Answers ----------------------------------------------------------- */

static void handle_answer(const BACNET_READ_PROPERTY_DATA *data)
{
    struct watched_object *object;
    BACNET_APPLICATION_DATA_VALUE decoded;
    BACNET_OBJECT_TYPE type = OBJECT_DEVICE;
    uint32_t instance = 0;
    uint32_t number = 0;

    switch (Phase) {
        case PHASE_IDENTIFY:
            if (!answer_object_id(data, &type, &instance) ||
                (type != OBJECT_DEVICE)) {
                report_status(CLIENT_ERROR, "invalid device identifier");
                restart_later();
                return;
            }
            Device_Known = true;
            Controller_Device = instance;
            printf(
                "bacnet: controller %s is device %lu\n", Config->controller_ip,
                (unsigned long)Controller_Device);
            Phase = PHASE_REVISION;
            break;

        case PHASE_REVISION:
            Revision_Known = answer_unsigned(data, &Revision);
            if (Revision_Known) {
                printf(
                    "bacnet: database revision %lu\n", (unsigned long)Revision);
            }
            start_list();
            break;

        case PHASE_LIST_COUNT:
            if (!answer_unsigned(data, &number)) {
                report_status(CLIENT_ERROR, "invalid object list size");
                restart_later();
                return;
            }
            if (number > OBJECTS_MAX) {
                printf(
                    "bacnet: %lu objects, only the first %u are kept\n",
                    (unsigned long)number, (unsigned)OBJECTS_MAX);
                number = OBJECTS_MAX;
            }
            List_Count = number;
            List_Index = 1;
            Phase = PHASE_LIST_ITEMS;
            if (List_Count == 0) {
                finish_discovery();
            }
            break;

        case PHASE_LIST_ITEMS:
            if (answer_object_id(data, &type, &instance)) {
                objects_add(type, instance, cov_enabled());
            }
            List_Index++;
            if (List_Index > List_Count) {
                finish_discovery();
            }
            break;

        case PHASE_POLL:
            object = &objects_table()[Poll_Object];
            report_value(
                object, &object->properties[Poll_Property], data->array_index,
                data->application_data, (size_t)data->application_data_len,
                answer_value(data, &decoded) ? &decoded : NULL);
            next_property();
            break;

        case PHASE_CHECK_REVISION:
            if (answer_unsigned(data, &number) && (number != Revision)) {
                printf(
                    "bacnet: database revision %lu -> %lu, discovering again\n",
                    (unsigned long)Revision, (unsigned long)number);
                Revision = number;
                start_list();
            } else {
                end_cycle();
            }
            break;

        default:
            break;
    }
    report_status(CLIENT_ONLINE, NULL);
}

/* The controller answered with an error, an abort or a reject. */
static void handle_failure(const char *reason)
{
    struct watched_object *object;
    struct watched_property *property;
    char text[TEXT_MAX];

    if (Shutting_Down) {
        return;
    }
    switch (Phase) {
        case PHASE_IDENTIFY:
        case PHASE_LIST_COUNT:
        case PHASE_LIST_ITEMS:
            snprintf(text, sizeof(text), "discovery: %s", reason);
            report_status(CLIENT_ERROR, text);
            restart_later();
            break;

        case PHASE_REVISION:
            /* older controllers have no Database_Revision: go on without */
            printf("bacnet: no database revision (%s)\n", reason);
            Revision_Known = false;
            start_list();
            break;

        case PHASE_SUBSCRIBE:
            object = &objects_table()[Sub_Object];
            object->cov = COV_REFUSED;
            objects_set_covered(object, false);
            Sub_Refused++;
            printf(
                "bacnet: %s %lu: COV refused (%s), read in cycles\n",
                bactext_object_type_name((uint32_t)object->type),
                (unsigned long)object->instance, reason);
            next_subscription();
            break;

        case PHASE_POLL:
            object = &objects_table()[Poll_Object];
            property = &object->properties[Poll_Property];
            property->enabled = false;
            printf(
                "bacnet: %s %lu %s: %s, ignored until the next discovery\n",
                bactext_object_type_name((uint32_t)object->type),
                (unsigned long)object->instance,
                bactext_property_name((uint32_t)property->id), reason);
            next_property();
            break;

        case PHASE_CHECK_REVISION:
            end_cycle();
            break;

        default:
            break;
    }
}

static void read_property_ack(
    uint8_t *service_request,
    uint16_t service_len,
    BACNET_ADDRESS *src,
    BACNET_CONFIRMED_SERVICE_ACK_DATA *service_data)
{
    BACNET_READ_PROPERTY_DATA data;

    if (!is_current_request(src, service_data->invoke_id)) {
        return;
    }
    Request_Answered = true;
    if (Shutting_Down) {
        return;
    }
    if (rp_ack_decode_service_request(
            service_request, (int)service_len, &data) < 0) {
        handle_failure("invalid ReadProperty answer");
        return;
    }
    handle_answer(&data);
}

/* SimpleACK of SubscribeCOV, for a subscription or a cancellation. */
static void subscribe_ack(BACNET_ADDRESS *src, uint8_t invoke_id)
{
    struct watched_object *object;

    if (!is_current_request(src, invoke_id)) {
        return;
    }
    Request_Answered = true;
    if (Shutting_Down) {
        Cancel_Acked++;
        return;
    }
    if (Phase != PHASE_SUBSCRIBE) {
        return;
    }
    object = &objects_table()[Sub_Object];
    object->cov = COV_ACTIVE;
    /* renew at 80 % of the lifetime */
    object->cov_renew_ms =
        Now_ms + ((period_ms(Config->cov_lifetime_s) * 4U) / 5U);
    objects_set_covered(object, true);
    Sub_Done++;
    report_status(CLIENT_ONLINE, NULL);
    next_subscription();
}

static void request_error(
    BACNET_ADDRESS *src,
    uint8_t invoke_id,
    BACNET_ERROR_CLASS error_class,
    BACNET_ERROR_CODE error_code)
{
    char text[TEXT_MAX];

    if (!is_current_request(src, invoke_id)) {
        return;
    }
    Request_Answered = true;
    snprintf(
        text, sizeof(text), "%s: %s",
        bactext_error_class_name((uint32_t)error_class),
        bactext_error_code_name((uint32_t)error_code));
    handle_failure(text);
}

static void request_abort(
    BACNET_ADDRESS *src, uint8_t invoke_id, uint8_t abort_reason, bool server)
{
    char text[TEXT_MAX];

    (void)server;
    if (!is_current_request(src, invoke_id)) {
        return;
    }
    Request_Answered = true;
    snprintf(
        text, sizeof(text), "abort: %s",
        bactext_abort_reason_name((uint32_t)abort_reason));
    handle_failure(text);
}

static void request_reject(
    BACNET_ADDRESS *src, uint8_t invoke_id, uint8_t reject_reason)
{
    char text[TEXT_MAX];

    if (!is_current_request(src, invoke_id)) {
        return;
    }
    Request_Answered = true;
    snprintf(
        text, sizeof(text), "reject: %s",
        bactext_reject_reason_name((uint32_t)reject_reason));
    handle_failure(text);
}

/*
 * COV notification, confirmed or not. bacnet-stack decodes it and, for a
 * confirmed one, acknowledges it. The values are encoded again to get the
 * same bytes as a ReadProperty answer, so that the change filter compares
 * like with like.
 */
static void cov_notification(BACNET_COV_DATA *cov_data)
{
    struct watched_object *object;
    struct watched_property *property;
    BACNET_PROPERTY_VALUE *notified;
    int len;

    if (!Device_Known ||
        (cov_data->initiatingDeviceIdentifier != Controller_Device) ||
        (cov_data->subscriberProcessIdentifier != SUBSCRIBER_PROCESS_ID)) {
        return;
    }
    object = objects_find(
        cov_data->monitoredObjectIdentifier.type,
        cov_data->monitoredObjectIdentifier.instance);
    if (!object || (object->cov == COV_NONE) || (object->cov == COV_REFUSED)) {
        return;
    }
    for (notified = cov_data->listOfValues; notified;
         notified = notified->next) {
        property = objects_find_property(object, notified->propertyIdentifier);
        if (!property || !property->enabled) {
            continue;
        }
        len = bacapp_encode_application_data(Value_Buf, &notified->value);
        if (len <= 0) {
            continue;
        }
        report_value(
            object, property, BACNET_ARRAY_ALL, Value_Buf, (size_t)len,
            &notified->value);
    }
}

/* --- Requests ---------------------------------------------------------- */

/* Starts waiting for the answer; reports an error if nothing was sent. */
static void start_request(uint8_t invoke_id)
{
    if (invoke_id == 0) {
        report_status(CLIENT_ERROR, "could not send the request");
        Next_Request_ms = Now_ms + period_ms(Config->poll_period_s);
        return;
    }
    Request_Pending = true;
    Request_Invoke_ID = invoke_id;
    Request_Answered = false;
}

static void send_read(
    BACNET_OBJECT_TYPE type,
    uint32_t instance,
    BACNET_PROPERTY_ID property,
    uint32_t array_index)
{
    start_request(Send_Read_Property_Request_Address(
        &Controller_Address, MAX_APDU, type, instance, property, array_index));
}

static uint8_t send_subscribe(const struct watched_object *object, bool cancel)
{
    BACNET_SUBSCRIBE_COV_DATA data;

    memset(&data, 0, sizeof(data));
    data.subscriberProcessIdentifier = SUBSCRIBER_PROCESS_ID;
    data.monitoredObjectIdentifier.type = object->type;
    data.monitoredObjectIdentifier.instance = object->instance;
    data.cancellationRequest = cancel;
    data.issueConfirmedNotifications = true;
    data.lifetime = Config->cov_lifetime_s;
    return Send_COV_Subscribe_Address(&Controller_Address, MAX_APDU, &data);
}

static void send_next_request(void)
{
    const struct watched_object *object;

    switch (Phase) {
        case PHASE_IDENTIFY:
            send_read(
                OBJECT_DEVICE, BACNET_MAX_INSTANCE, PROP_OBJECT_IDENTIFIER,
                BACNET_ARRAY_ALL);
            break;
        case PHASE_REVISION:
        case PHASE_CHECK_REVISION:
            send_read(
                OBJECT_DEVICE, Controller_Device, PROP_DATABASE_REVISION,
                BACNET_ARRAY_ALL);
            break;
        case PHASE_LIST_COUNT:
            send_read(OBJECT_DEVICE, Controller_Device, PROP_OBJECT_LIST, 0);
            break;
        case PHASE_LIST_ITEMS:
            send_read(
                OBJECT_DEVICE, Controller_Device, PROP_OBJECT_LIST, List_Index);
            break;
        case PHASE_SUBSCRIBE:
            if (!subscribe_seek()) {
                end_subscriptions();
                return;
            }
            start_request(send_subscribe(&objects_table()[Sub_Object], false));
            break;
        case PHASE_POLL:
            if (Cycle_Starting) {
                Cycle_Starting = false;
                Cycle_Start_ms = Now_ms;
                if (!cursor_seek()) {
                    /* nothing to read: only check the revision */
                    end_of_properties();
                    return;
                }
            }
            object = &objects_table()[Poll_Object];
            send_read(
                object->type, object->instance,
                object->properties[Poll_Property].id, BACNET_ARRAY_ALL);
            break;
        default:
            break;
    }
}

/* bacnet-stack times its retries with this clock. */
static void advance_tsm_clock(uint64_t now_ms)
{
    uint64_t elapsed;

    if (Last_Task_ms == 0) {
        Last_Task_ms = now_ms;
    }
    elapsed = now_ms - Last_Task_ms;
    if (elapsed > 0) {
        tsm_timer_milliseconds(
            (uint16_t)((elapsed > UINT16_MAX) ? UINT16_MAX : elapsed));
        Last_Task_ms = now_ms;
    }
}

/* Closes the request in progress once bacnet-stack has ended it. */
static bool close_request(void)
{
    if (!Request_Pending) {
        return true;
    }
    if (tsm_invoke_id_free(Request_Invoke_ID)) {
        Request_Pending = false;
        return Request_Answered;
    }
    if (tsm_invoke_id_failed(Request_Invoke_ID)) {
        tsm_free_invoke_id(Request_Invoke_ID);
        Request_Pending = false;
        return false;
    }
    return true;
}

static void check_request(void)
{
    if (Request_Pending && !close_request()) {
        report_status(CLIENT_UNREACHABLE, "no answer from the controller");
        restart_later();
    }
}

static void receive(unsigned timeout_ms)
{
    BACNET_ADDRESS src = { 0 };
    uint16_t pdu_len;

    pdu_len = datalink_receive(&src, &Rx_Buf[0], MAX_MPDU, timeout_ms);
    if (pdu_len > 0) {
        npdu_handler(&src, &Rx_Buf[0], pdu_len);
    }
}

/* At shutdown: waits for the request in progress, until the deadline. */
static bool wait_request(uint64_t deadline_ms)
{
    uint64_t now;

    while (Request_Pending) {
        now = clock_ms();
        if (now >= deadline_ms) {
            return false;
        }
        Now_ms = now;
        advance_tsm_clock(now);
        close_request();
        if (Request_Pending) {
            receive(50);
        }
    }
    return true;
}

/* Cancels the active subscriptions, so the controller frees them. */
static void cancel_subscriptions(void)
{
    struct watched_object *table = objects_table();
    size_t count = objects_count();
    uint64_t deadline = clock_ms() + SHUTDOWN_BUDGET_MS;
    unsigned sent = 0;
    size_t i;

    if (!cov_enabled() || !Device_Known) {
        return;
    }
    Shutting_Down = true;
    for (i = 0; i < count; i++) {
        if (table[i].cov != COV_ACTIVE) {
            continue;
        }
        if (!wait_request(deadline)) {
            break;
        }
        Request_Invoke_ID = send_subscribe(&table[i], true);
        if (Request_Invoke_ID == 0) {
            break;
        }
        Request_Pending = true;
        Request_Answered = false;
        sent++;
    }
    wait_request(deadline);
    printf(
        "bacnet: COV: %u of %u subscriptions cancelled\n", Cancel_Acked, sent);
}

/* --- Public functions -------------------------------------------------- */

bool bacnet_init(
    const struct config *cfg,
    bacnet_value_cb on_value,
    bacnet_objects_cb on_objects,
    bacnet_status_cb on_status)
{
    Config = cfg;
    On_Value = on_value;
    On_Objects = on_objects;
    On_Status = on_status;
    if (!controller_address_init(cfg)) {
        fprintf(stderr, "bacnet: invalid controller address\n");
        return false;
    }

    /* the bridge's own device object */
    Device_Init(NULL);
    Device_Set_Object_Instance_Number(cfg->bridge_device_instance);

    /* services a BACnet device must answer */
    apdu_set_unconfirmed_handler(SERVICE_UNCONFIRMED_WHO_IS, handler_who_is);
    apdu_set_unrecognized_service_handler_handler(handler_unrecognized_service);
    apdu_set_confirmed_handler(
        SERVICE_CONFIRMED_READ_PROPERTY, handler_read_property);

    /* answers to our own requests */
    apdu_set_confirmed_ack_handler(
        SERVICE_CONFIRMED_READ_PROPERTY, read_property_ack);
    apdu_set_error_handler(SERVICE_CONFIRMED_READ_PROPERTY, request_error);
    apdu_set_confirmed_simple_ack_handler(
        SERVICE_CONFIRMED_SUBSCRIBE_COV, subscribe_ack);
    apdu_set_error_handler(SERVICE_CONFIRMED_SUBSCRIBE_COV, request_error);
    apdu_set_abort_handler(request_abort);
    apdu_set_reject_handler(request_reject);

    /* COV notifications, confirmed or not */
    apdu_set_confirmed_handler(
        SERVICE_CONFIRMED_COV_NOTIFICATION, handler_ccov_notification);
    apdu_set_unconfirmed_handler(
        SERVICE_UNCONFIRMED_COV_NOTIFICATION, handler_ucov_notification);
    Confirmed_Cov_Callback.callback = cov_notification;
    handler_ccov_notification_add(&Confirmed_Cov_Callback);
    Unconfirmed_Cov_Callback.callback = cov_notification;
    handler_ucov_notification_add(&Unconfirmed_Cov_Callback);

    /* BACnet/IP on the interface named by BACNET_IFACE */
    dlenv_init();
    printf(
        "bacnet: bridge is device %lu, controller at %s:%u, COV %s\n",
        (unsigned long)cfg->bridge_device_instance, cfg->controller_ip,
        (unsigned)cfg->controller_port, cov_enabled() ? "on" : "off");
    return true;
}

void bacnet_task(uint64_t now_ms)
{
    Now_ms = now_ms;
    advance_tsm_clock(now_ms);
    check_request();

    /* send first, then wait: each request costs one round trip, not 100 ms */
    if (!Paused && !Request_Pending && (now_ms >= Next_Request_ms)) {
        send_next_request();
    }
    /* returns as soon as a packet arrives, or after 100 ms */
    receive(RECEIVE_TIMEOUT_MS);
}

void bacnet_pause(bool paused)
{
    Paused = paused;
}

void bacnet_refresh(void)
{
    /* at the end of the current cycle, to keep the cycles consistent */
    Refresh_Requested = true;
}

void bacnet_shutdown(void)
{
    cancel_subscriptions();
    datalink_cleanup();
}
