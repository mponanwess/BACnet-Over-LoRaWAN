/*
 * bacnet.c - BACnet side of bacnet-client, built on bacnet-stack.
 *
 * One request at a time:
 *  1. identify: read Object_Identifier of device 4194303 at the controller
 *     address. This wildcard instance designates the device that receives
 *     the request, so no broadcast is needed.
 *  2. read: read the configured property, then wait for the next period.
 * bacnet-stack retries a request and declares it failed after its timeouts.
 */
#include "bacnet.h"

#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>

#include "bacnet/apdu.h"
#include "bacnet/bacaddr.h"
#include "bacnet/bacapp.h"
#include "bacnet/bactext.h"
#include "bacnet/npdu.h"
#include "bacnet/rp.h"
#include "bacnet/basic/object/device.h"
#include "bacnet/basic/services.h"
#include "bacnet/basic/tsm/tsm.h"
#include "bacnet/datalink/datalink.h"
#include "bacnet/datalink/dlenv.h"

#define RECEIVE_TIMEOUT_MS 100
#define TEXT_MAX 256

enum request_kind { REQUEST_NONE, REQUEST_IDENTIFY, REQUEST_READ };

static const struct config *Config;
static bacnet_value_cb On_Value;
static bacnet_status_cb On_Status;

static BACNET_ADDRESS Controller_Address;
static bool Device_Known;
static uint32_t Controller_Device;

static enum request_kind Request_Kind = REQUEST_NONE;
static uint8_t Request_Invoke_ID;
static bool Request_Answered; /* ack, error, abort or reject received */
static uint64_t Next_Request_ms;
static uint64_t Last_Task_ms;
static uint64_t Now_ms;

static bool Status_Reported;
static enum client_state Last_State;
static char Last_Error[TEXT_MAX];

static uint8_t Rx_Buf[MAX_MPDU];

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
    return (Request_Kind != REQUEST_NONE) &&
        (invoke_id == Request_Invoke_ID) &&
        bacnet_address_same(&Controller_Address, src);
}

/* Human-readable value, from bacnet-stack; empty if it cannot decode it. */
static void value_to_text(
    const BACNET_READ_PROPERTY_DATA *data, char *text, size_t size)
{
    BACNET_APPLICATION_DATA_VALUE value;
    BACNET_OBJECT_PROPERTY_VALUE object_value;

    text[0] = '\0';
    if (bacapp_decode_application_data(
            data->application_data, (uint32_t)data->application_data_len,
            &value) <= 0) {
        return;
    }
    object_value.object_type = data->object_type;
    object_value.object_instance = data->object_instance;
    object_value.object_property = data->object_property;
    object_value.array_index = data->array_index;
    object_value.value = &value;
    bacapp_snprintf_value(text, size, &object_value);
}

static void handle_identify(const BACNET_READ_PROPERTY_DATA *data)
{
    BACNET_APPLICATION_DATA_VALUE value;

    if ((bacapp_decode_application_data(
             data->application_data, (uint32_t)data->application_data_len,
             &value) > 0) &&
        (value.tag == BACNET_APPLICATION_TAG_OBJECT_ID)) {
        Device_Known = true;
        Controller_Device = value.type.Object_Id.instance;
        printf(
            "bacnet: controller %s is device %lu\n", Config->controller_ip,
            (unsigned long)Controller_Device);
        report_status(CLIENT_ONLINE, NULL);
        /* read right away, without waiting for a period */
        Next_Request_ms = Now_ms;
    } else {
        report_status(CLIENT_ERROR, "invalid device identifier");
    }
}

static void handle_read(const BACNET_READ_PROPERTY_DATA *data)
{
    struct bacnet_value value;
    char text[TEXT_MAX];

    value_to_text(data, text, sizeof(text));
    value.device = Controller_Device;
    value.object_type = data->object_type;
    value.object_instance = data->object_instance;
    value.property = data->object_property;
    value.array_index = data->array_index;
    value.data = data->application_data;
    value.data_len = (size_t)data->application_data_len;
    value.text = text[0] ? text : NULL;
    value.t_ms = Now_ms;
    report_status(CLIENT_ONLINE, NULL);
    On_Value(&value);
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
    if (rp_ack_decode_service_request(
            service_request, (int)service_len, &data) < 0) {
        report_status(CLIENT_ERROR, "invalid ReadProperty answer");
        return;
    }
    if (Request_Kind == REQUEST_IDENTIFY) {
        handle_identify(&data);
    } else {
        handle_read(&data);
    }
}

static void read_property_error(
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
    report_status(CLIENT_ERROR, text);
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
    report_status(CLIENT_ERROR, text);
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
    report_status(CLIENT_ERROR, text);
}

static void send_request(enum request_kind kind)
{
    uint8_t invoke_id;

    Next_Request_ms = Now_ms + ((uint64_t)Config->read_period_s * 1000U);
    if (kind == REQUEST_IDENTIFY) {
        invoke_id = Send_Read_Property_Request_Address(
            &Controller_Address, MAX_APDU, OBJECT_DEVICE, BACNET_MAX_INSTANCE,
            PROP_OBJECT_IDENTIFIER, BACNET_ARRAY_ALL);
    } else {
        invoke_id = Send_Read_Property_Request_Address(
            &Controller_Address, MAX_APDU, Config->read_object_type,
            Config->read_object_instance, Config->read_property,
            BACNET_ARRAY_ALL);
    }
    if (invoke_id == 0) {
        report_status(CLIENT_ERROR, "could not send the request");
        return;
    }
    Request_Kind = kind;
    Request_Invoke_ID = invoke_id;
    Request_Answered = false;
}

/* Called when bacnet-stack gave up on the request after its retries. */
static void request_timed_out(void)
{
    report_status(CLIENT_UNREACHABLE, "no answer from the controller");
    /* the controller may have been replaced: identify it again */
    Device_Known = false;
}

bool bacnet_init(
    const struct config *cfg,
    bacnet_value_cb on_value,
    bacnet_status_cb on_status)
{
    Config = cfg;
    On_Value = on_value;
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
    apdu_set_error_handler(SERVICE_CONFIRMED_READ_PROPERTY, read_property_error);
    apdu_set_abort_handler(request_abort);
    apdu_set_reject_handler(request_reject);

    /* BACnet/IP on the interface named by BACNET_IFACE */
    dlenv_init();
    printf(
        "bacnet: bridge is device %lu, controller at %s:%u\n",
        (unsigned long)cfg->bridge_device_instance, cfg->controller_ip,
        (unsigned)cfg->controller_port);
    return true;
}

void bacnet_task(uint64_t now_ms)
{
    BACNET_ADDRESS src = { 0 };
    uint16_t pdu_len;
    uint64_t elapsed;

    Now_ms = now_ms;
    pdu_len = datalink_receive(&src, &Rx_Buf[0], MAX_MPDU, RECEIVE_TIMEOUT_MS);
    if (pdu_len > 0) {
        npdu_handler(&src, &Rx_Buf[0], pdu_len);
    }

    /* bacnet-stack times its retries with this clock */
    if (Last_Task_ms == 0) {
        Last_Task_ms = now_ms;
    }
    elapsed = now_ms - Last_Task_ms;
    if (elapsed > 0) {
        tsm_timer_milliseconds(
            (uint16_t)((elapsed > UINT16_MAX) ? UINT16_MAX : elapsed));
        Last_Task_ms = now_ms;
    }

    if (Request_Kind != REQUEST_NONE) {
        if (tsm_invoke_id_free(Request_Invoke_ID)) {
            /* the transaction is over */
            if (!Request_Answered) {
                request_timed_out();
            }
            Request_Kind = REQUEST_NONE;
        } else if (tsm_invoke_id_failed(Request_Invoke_ID)) {
            tsm_free_invoke_id(Request_Invoke_ID);
            request_timed_out();
            Request_Kind = REQUEST_NONE;
        }
        return;
    }
    if (now_ms >= Next_Request_ms) {
        send_request(Device_Known ? REQUEST_READ : REQUEST_IDENTIFY);
    }
}

void bacnet_shutdown(void)
{
    datalink_cleanup();
}
