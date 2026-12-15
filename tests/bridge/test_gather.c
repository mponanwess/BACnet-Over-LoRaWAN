/*
 * test_gather.c - The values gather before each frame.
 *
 * A frame goes when it is full, when no new value arrived for 500 ms,
 * or 5 s after the first value waiting.
 */
#include "support.h"
#include "unity.h"

static struct bridge B;
static uint8_t Frame[256];
static uint8_t Fport;

void setUp(void)
{
    struct bridge_config cfg = { 86400000U, 2, 500, 5000, NULL, NULL };

    bridge_init(&B, &cfg, 0);
}

void tearDown(void) {}

static size_t next_frame(uint64_t now_ms, const struct bridge_radio *radio)
{
    return bridge_next_frame(&B, now_ms, radio, Frame, sizeof(Frame), &Fport);
}

static void test_change_alone_waits_for_the_silence(void)
{
    queue_real(&B, 1, 1.0f, 1000);
    TEST_ASSERT_EQUAL_size_t(0, next_frame(1000, &RADIO_SF7));
    TEST_ASSERT_EQUAL_size_t(0, next_frame(1499, &RADIO_SF7));
    TEST_ASSERT_EQUAL_size_t(12, next_frame(1500, &RADIO_SF7));
}

static void test_full_frame_goes_at_once(void)
{
    uint32_t i;

    for (i = 1; i <= 5; i++) {
        queue_real(&B, i, (float)i, 1000);
    }
    TEST_ASSERT_EQUAL_size_t(48, next_frame(1000, &RADIO_SF12));
    bridge_on_tx_result(&B, 1000, true);
    /* the fifth value is alone now: it waits for the silence */
    TEST_ASSERT_EQUAL_size_t(0, next_frame(1000, &RADIO_SF12));
    TEST_ASSERT_EQUAL_size_t(12, next_frame(1500, &RADIO_SF12));
}

static void test_close_changes_go_together(void)
{
    queue_real(&B, 1, 1.0f, 1000);
    queue_real(&B, 2, 2.0f, 1300);
    queue_real(&B, 3, 3.0f, 1600);
    TEST_ASSERT_EQUAL_size_t(0, next_frame(2000, &RADIO_SF7));
    TEST_ASSERT_EQUAL_size_t(36, next_frame(2100, &RADIO_SF7));
}

/* A value every 300 ms: never 500 ms of silence, nor a full frame. */
static void test_continuous_flow_goes_after_5_seconds(void)
{
    uint32_t i;

    for (i = 0; i < 16; i++) {
        queue_real(&B, i + 1, (float)i, 1000 + (300U * i));
        TEST_ASSERT_EQUAL_size_t(
            0, next_frame(1000 + (300U * i) + 200, &RADIO_SF7));
    }
    TEST_ASSERT_EQUAL_size_t(0, next_frame(5999, &RADIO_SF7));
    TEST_ASSERT_EQUAL_size_t(16 * 12, next_frame(6000, &RADIO_SF7));
}

static void test_failed_frame_does_not_wait_again(void)
{
    queue_real(&B, 1, 1.0f, 1000);
    TEST_ASSERT_EQUAL_size_t(12, next_frame(1500, &RADIO_SF7));
    bridge_on_tx_result(&B, 1600, false);
    TEST_ASSERT_EQUAL_size_t(12, next_frame(1600, &RADIO_SF7));
}

static void test_no_gathering_when_both_settings_are_zero(void)
{
    struct bridge_config cfg = { 86400000U, 2, 0, 0, NULL, NULL };

    bridge_init(&B, &cfg, 0);
    queue_real(&B, 1, 1.0f, 1000);
    TEST_ASSERT_EQUAL_size_t(12, next_frame(1000, &RADIO_SF7));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_change_alone_waits_for_the_silence);
    RUN_TEST(test_full_frame_goes_at_once);
    RUN_TEST(test_close_changes_go_together);
    RUN_TEST(test_continuous_flow_goes_after_5_seconds);
    RUN_TEST(test_failed_frame_does_not_wait_again);
    RUN_TEST(test_no_gathering_when_both_settings_are_zero);
    return UNITY_END();
}
