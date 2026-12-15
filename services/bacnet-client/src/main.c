/*
 * main.c - bacnet-client: reads a BACnet controller and publishes its values
 * on MQTT.
 *
 * A single thread runs the whole service. Each turn of the loop waits up to
 * 100 ms for a BACnet packet, then lets libmosquitto handle its traffic.
 */
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bacnet.h"
#include "config.h"
#include "mqtt.h"

static volatile sig_atomic_t Stop_Requested;

static void on_signal(int signum)
{
    (void)signum;
    Stop_Requested = 1;
}

/* Milliseconds of the monotonic clock, shared by every container. */
static uint64_t monotonic_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ((uint64_t)ts.tv_sec * 1000U) + ((uint64_t)ts.tv_nsec / 1000000U);
}

static void on_value(const struct bacnet_value *value)
{
    mqtt_publish_value(value);
}

static void on_objects(const struct bacnet_object_list *list)
{
    mqtt_publish_objects(list);
}

static void on_status(const struct client_status *status)
{
    mqtt_publish_status(status);
}

int main(void)
{
    struct config cfg;
    struct sigaction action;
    bool connected_once = false;

    /* Docker reads the logs line by line */
    setvbuf(stdout, NULL, _IOLBF, 0);

    if (!config_load(&cfg)) {
        fprintf(stderr, "bacnet-client: invalid configuration, stopping\n");
        return EXIT_FAILURE;
    }

    /* docker stop sends SIGTERM: leave the loop and say goodbye */
    memset(&action, 0, sizeof(action));
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);

    if (!mqtt_init(&cfg)) {
        return EXIT_FAILURE;
    }
    if (!bacnet_init(&cfg, on_value, on_objects, on_status)) {
        mqtt_shutdown();
        return EXIT_FAILURE;
    }

    while (!Stop_Requested) {
        /* read the controller only while the values can be published */
        bacnet_pause(!mqtt_connected());
        if (mqtt_take_connection_event()) {
            /* after a reconnection only: values read during the outage
             * were lost, publish them all */
            if (connected_once) {
                bacnet_refresh();
            }
            connected_once = true;
        }
        bacnet_task(monotonic_ms());
        mqtt_task(monotonic_ms());
    }

    printf("bacnet-client: stopping\n");
    /* cancel the subscriptions first: their last notifications can still
     * be published */
    bacnet_shutdown();
    mqtt_shutdown();
    return EXIT_SUCCESS;
}
