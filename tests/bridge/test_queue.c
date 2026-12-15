/*
 * test_queue.c - One place per object and property, and the values sent.
 */
#include "support.h"
#include "unity.h"

static struct bridge B;
static uint8_t Frame[256];
static uint8_t Fport;

void setUp(void)
{
    struct bridge_config cfg = { 86400000U, 2, 0, 0, NULL, NULL };

    bridge_init(&B, &cfg, 0);
}

void tearDown(void) {}

static size_t next_frame(void)
{
    return bridge_next_frame(&B, 0, &RADIO_SF7, Frame, sizeof(Frame), &Fport);
}

/* The value of the single record of the frame, as a BACnet REAL. */
static float frame_real(void)
{
    uint32_t bits = ((uint32_t)Frame[8] << 24) | ((uint32_t)Frame[9] << 16) |
        ((uint32_t)Frame[10] << 8) | (uint32_t)Frame[11];
    float value;

    memcpy(&value, &bits, sizeof(value));
    return value;
}

static void send_value(uint32_t instance, float value)
{
    queue_real(&B, instance, value, 0);
    TEST_ASSERT_TRUE(next_frame() > 0);
    bridge_on_tx_result(&B, 0, true);
}

static void test_newer_value_replaces_the_one_waiting(void)
{
    queue_real(&B, 1, 1.0f, 0);
    queue_real(&B, 1, 2.0f, 0);
    TEST_ASSERT_EQUAL_size_t(12, next_frame());
    TEST_ASSERT_EQUAL_FLOAT(2.0f, frame_real());
}

static void test_value_already_sent_is_not_sent_again(void)
{
    send_value(1, 1.0f);
    TEST_ASSERT_EQUAL(BRIDGE_UNCHANGED, queue_real(&B, 1, 1.0f, 0));
    TEST_ASSERT_EQUAL_size_t(0, next_frame());
}

static void test_back_to_the_value_sent_cancels_the_change(void)
{
    send_value(1, 1.0f);
    TEST_ASSERT_EQUAL(BRIDGE_QUEUED, queue_real(&B, 1, 2.0f, 0));
    TEST_ASSERT_EQUAL(BRIDGE_UNCHANGED, queue_real(&B, 1, 1.0f, 0));
    TEST_ASSERT_EQUAL_size_t(0, next_frame());
}

static void test_failed_frame_keeps_its_values(void)
{
    queue_real(&B, 1, 1.0f, 0);
    TEST_ASSERT_EQUAL_size_t(12, next_frame());
    bridge_on_tx_result(&B, 0, false);
    TEST_ASSERT_EQUAL_size_t(12, next_frame());
    TEST_ASSERT_EQUAL_FLOAT(1.0f, frame_real());
}

static void test_newer_value_during_the_flight_goes_next(void)
{
    queue_real(&B, 1, 1.0f, 0);
    TEST_ASSERT_EQUAL_size_t(12, next_frame());
    TEST_ASSERT_EQUAL(BRIDGE_QUEUED, queue_real(&B, 1, 2.0f, 0));
    bridge_on_tx_result(&B, 0, true);
    TEST_ASSERT_EQUAL_size_t(12, next_frame());
    TEST_ASSERT_EQUAL_FLOAT(2.0f, frame_real());
}

static void test_same_value_during_the_flight_is_not_sent_twice(void)
{
    queue_real(&B, 1, 1.0f, 0);
    TEST_ASSERT_EQUAL_size_t(12, next_frame());
    TEST_ASSERT_EQUAL(BRIDGE_UNCHANGED, queue_real(&B, 1, 1.0f, 0));
    bridge_on_tx_result(&B, 0, true);
    TEST_ASSERT_EQUAL_size_t(0, next_frame());
}

static void test_one_frame_at_a_time(void)
{
    queue_real(&B, 1, 1.0f, 0);
    TEST_ASSERT_EQUAL_size_t(12, next_frame());
    queue_real(&B, 2, 2.0f, 0);
    TEST_ASSERT_EQUAL_size_t(0, next_frame());
    bridge_on_tx_result(&B, 0, true);
    TEST_ASSERT_EQUAL_size_t(12, next_frame());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_newer_value_replaces_the_one_waiting);
    RUN_TEST(test_value_already_sent_is_not_sent_again);
    RUN_TEST(test_back_to_the_value_sent_cancels_the_change);
    RUN_TEST(test_failed_frame_keeps_its_values);
    RUN_TEST(test_newer_value_during_the_flight_goes_next);
    RUN_TEST(test_same_value_during_the_flight_is_not_sent_twice);
    RUN_TEST(test_one_frame_at_a_time);
    return UNITY_END();
}
