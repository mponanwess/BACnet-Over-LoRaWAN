/*
 * test_persistence.c - The state kept across a restart.
 */
#include "support.h"
#include "unity.h"

static struct bridge Before;
static struct bridge After;
static uint8_t Saved[BRIDGE_SAVE_MAX];
static uint8_t Frame[256];
static uint8_t Fport;
static const struct bridge_config Config = { 3000U, 2, 0, 0, NULL, NULL };

void setUp(void)
{
    bridge_init(&Before, &Config, 0);
    bridge_init(&After, &Config, 0);
}

void tearDown(void) {}

static size_t send_and_save(void)
{
    queue_real(&Before, 1, 1.0f, 0);
    bridge_next_frame(&Before, 0, &RADIO_SF12, Frame, sizeof(Frame), &Fport);
    bridge_on_tx_result(&Before, 0, true);
    return bridge_save(&Before, Saved, sizeof(Saved));
}

static void test_value_sent_before_a_restart_is_not_sent_again(void)
{
    size_t len = send_and_save();

    TEST_ASSERT_TRUE(bridge_load(&After, Saved, len, 0));
    TEST_ASSERT_EQUAL(BRIDGE_UNCHANGED, queue_real(&After, 1, 1.0f, 0));
    TEST_ASSERT_EQUAL(BRIDGE_QUEUED, queue_real(&After, 1, 2.0f, 0));
}

/* One SF12 frame of 12 bytes costs 1483 ms: 1517 ms are left of 3000. */
static void test_budget_survives_a_restart(void)
{
    struct bridge_stats before;
    struct bridge_stats after;
    size_t len = send_and_save();

    bridge_get_stats(&Before, 0, &before);
    TEST_ASSERT_EQUAL_UINT32(1517, before.budget_ms);
    TEST_ASSERT_TRUE(bridge_load(&After, Saved, len, 5000));
    bridge_get_stats(&After, 5000, &after);
    TEST_ASSERT_EQUAL_UINT32(before.budget_ms, after.budget_ms);
}

static void test_corrupted_state_is_refused(void)
{
    size_t len = send_and_save();

    Saved[0] = 'X';
    TEST_ASSERT_FALSE(bridge_load(&After, Saved, len, 0));
}

static void test_truncated_state_is_refused(void)
{
    size_t len = send_and_save();

    TEST_ASSERT_FALSE(bridge_load(&After, Saved, len - 1, 0));
}

static void test_save_needs_a_large_enough_buffer(void)
{
    queue_real(&Before, 1, 1.0f, 0);
    bridge_next_frame(&Before, 0, &RADIO_SF12, Frame, sizeof(Frame), &Fport);
    bridge_on_tx_result(&Before, 0, true);
    TEST_ASSERT_EQUAL_size_t(0, bridge_save(&Before, Saved, 25));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_value_sent_before_a_restart_is_not_sent_again);
    RUN_TEST(test_budget_survives_a_restart);
    RUN_TEST(test_corrupted_state_is_refused);
    RUN_TEST(test_truncated_state_is_refused);
    RUN_TEST(test_save_needs_a_large_enough_buffer);
    return UNITY_END();
}
