/*
 * test_priority.c - Alarms first, and no value waits forever.
 */
#include "support.h"
#include "unity.h"

static struct bridge B;
static uint8_t Frame[256];
static uint8_t Fport;

/* Room for one record only: a REAL takes 12 bytes, Status_Flags 10 */
static const struct bridge_radio RADIO_ONE_RECORD = { 7, 125, 12 };

void setUp(void)
{
    struct bridge_config cfg = { 86400000U, 2, 0, 0, NULL, NULL };

    bridge_init(&B, &cfg, 0);
}

void tearDown(void) {}

static void test_alarm_goes_before_an_older_value(void)
{
    queue_real(&B, 1, 1.0f, 0);
    queue_flags(&B, 2, true, 0);
    bridge_next_frame(&B, 0, &RADIO_ONE_RECORD, Frame, sizeof(Frame), &Fport);
    TEST_ASSERT_EQUAL_HEX8(PROP_STATUS_FLAGS, Frame[5]);
    TEST_ASSERT_EQUAL_UINT32(2, record_instance(Frame));
}

static void test_oldest_goes_first_at_equal_priority(void)
{
    queue_real(&B, 1, 1.0f, 0);
    queue_real(&B, 2, 2.0f, 0);
    bridge_next_frame(&B, 0, &RADIO_ONE_RECORD, Frame, sizeof(Frame), &Fport);
    TEST_ASSERT_EQUAL_UINT32(1, record_instance(Frame));
}

/*
 * A new alarm arrives before every frame. With aging_frames = 2, the
 * value gains one level every 2 frames: after 4 frames it has the level of
 * an alarm, and being older, it goes out in frame 5.
 */
static void test_value_passes_a_stream_of_alarms_in_frame_5(void)
{
    unsigned frame;
    unsigned sent_in = 0;

    queue_real(&B, 100, 1.0f, 0);
    for (frame = 1; (frame <= 10) && (sent_in == 0); frame++) {
        queue_flags(&B, 200 + frame, true, 0);
        TEST_ASSERT_TRUE(bridge_next_frame(
            &B, 0, &RADIO_ONE_RECORD, Frame, sizeof(Frame), &Fport) > 0);
        if (record_instance(Frame) == 100) {
            sent_in = frame;
        }
        bridge_on_tx_result(&B, 0, true);
    }
    TEST_ASSERT_EQUAL_UINT(5, sent_in);
}

/*
 * Five alarms of 10 bytes fill each SF12 frame of 51 bytes. A value of
 * 40 bytes waits, gains priority, then takes the first place in frame 5.
 */
static void test_large_value_passes_the_small_ones_in_frame_5(void)
{
    unsigned frame;
    unsigned sent_in = 0;
    uint32_t next_alarm = 1000;
    unsigned i;

    queue_bytes(&B, 50, 40, 0x55, 0);
    for (frame = 1; (frame <= 10) && (sent_in == 0); frame++) {
        for (i = 0; i < 5; i++) {
            queue_flags(&B, next_alarm++, true, 0);
        }
        TEST_ASSERT_TRUE(bridge_next_frame(
            &B, 0, &RADIO_SF12, Frame, sizeof(Frame), &Fport) > 0);
        if (record_instance(Frame) == 50) {
            sent_in = frame;
        }
        bridge_on_tx_result(&B, 0, true);
    }
    TEST_ASSERT_EQUAL_UINT(5, sent_in);
}

static void test_failed_frame_does_not_age_the_values(void)
{
    unsigned frame;

    queue_real(&B, 100, 1.0f, 0);
    for (frame = 1; frame <= 6; frame++) {
        queue_flags(&B, 200 + frame, true, 0);
        bridge_next_frame(
            &B, 0, &RADIO_ONE_RECORD, Frame, sizeof(Frame), &Fport);
        TEST_ASSERT_NOT_EQUAL_UINT32(100, record_instance(Frame));
        bridge_on_tx_result(&B, 0, false);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_alarm_goes_before_an_older_value);
    RUN_TEST(test_oldest_goes_first_at_equal_priority);
    RUN_TEST(test_value_passes_a_stream_of_alarms_in_frame_5);
    RUN_TEST(test_large_value_passes_the_small_ones_in_frame_5);
    RUN_TEST(test_failed_frame_does_not_age_the_values);
    return UNITY_END();
}
