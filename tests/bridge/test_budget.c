/*
 * test_budget.c - The airtime budget per day.
 *
 * With 3000 ms per day, one SF12 frame of 2793 ms leaves 206 ms. The
 * budget refills by 3000/86400 microseconds per millisecond: the next
 * frame waits about 20.7 hours.
 */
#include "support.h"
#include "unity.h"

#define HOUR_MS 3600000ULL

static struct bridge B;
static uint8_t Frame[256];
static uint8_t Fport;

void setUp(void)
{
    struct bridge_config cfg = { 3000U, 2, 0, 0, NULL, NULL };

    bridge_init(&B, &cfg, 0);
}

void tearDown(void) {}

static void queue_four(uint32_t first)
{
    uint32_t i;

    for (i = 0; i < 4; i++) {
        queue_real(&B, first + i, (float)(first + i), 0);
    }
}

static void test_budget_left_after_one_frame(void)
{
    struct bridge_stats stats;

    queue_four(1);
    TEST_ASSERT_EQUAL_size_t(
        48, bridge_next_frame(&B, 0, &RADIO_SF12, Frame, sizeof(Frame), &Fport));
    bridge_on_tx_result(&B, 0, true);
    bridge_get_stats(&B, 0, &stats);
    TEST_ASSERT_EQUAL_UINT32(206, stats.budget_ms);
}

static void test_frame_waits_until_the_budget_covers_it(void)
{
    struct bridge_stats stats;

    queue_four(1);
    bridge_next_frame(&B, 0, &RADIO_SF12, Frame, sizeof(Frame), &Fport);
    bridge_on_tx_result(&B, 0, true);
    queue_four(10);
    TEST_ASSERT_EQUAL_size_t(0, bridge_next_frame(
        &B, 20 * HOUR_MS, &RADIO_SF12, Frame, sizeof(Frame), &Fport));
    bridge_get_stats(&B, 20 * HOUR_MS, &stats);
    TEST_ASSERT_EQUAL_size_t(4, stats.pending);
    TEST_ASSERT_EQUAL_size_t(48, bridge_next_frame(
        &B, 21 * HOUR_MS, &RADIO_SF12, Frame, sizeof(Frame), &Fport));
}

static void test_failed_frame_costs_no_budget(void)
{
    struct bridge_stats stats;

    queue_four(1);
    bridge_next_frame(&B, 0, &RADIO_SF12, Frame, sizeof(Frame), &Fport);
    bridge_on_tx_result(&B, 0, false);
    bridge_get_stats(&B, 0, &stats);
    TEST_ASSERT_EQUAL_UINT32(3000, stats.budget_ms);
}

static void test_budget_never_exceeds_one_day(void)
{
    struct bridge_stats stats;

    bridge_get_stats(&B, 10 * 24 * HOUR_MS, &stats);
    TEST_ASSERT_EQUAL_UINT32(3000, stats.budget_ms);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_budget_left_after_one_frame);
    RUN_TEST(test_frame_waits_until_the_budget_covers_it);
    RUN_TEST(test_failed_frame_costs_no_budget);
    RUN_TEST(test_budget_never_exceeds_one_day);
    return UNITY_END();
}
