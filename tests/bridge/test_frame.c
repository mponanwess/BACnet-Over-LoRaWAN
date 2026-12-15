/*
 * test_frame.c - Frame format version 1: records, capacity, age, limits.
 */
#include "support.h"
#include "unity.h"

static struct bridge B;
static uint8_t Frame[256];
static uint8_t Fport;
static unsigned Drops;
static size_t Dropped_Len;

static void on_drop(uint32_t object, uint8_t property, size_t len, void *ctx)
{
    (void)object;
    (void)property;
    (void)ctx;
    Drops++;
    Dropped_Len = len;
}

void setUp(void)
{
    struct bridge_config cfg = { 86400000U, 2, 0, 0, on_drop, NULL };

    bridge_init(&B, &cfg, 0);
    Drops = 0;
    Dropped_Len = 0;
}

void tearDown(void) {}

/* The example of docs/interfaces.md: the alarm goes first. */
static void test_example_frame_of_the_documentation(void)
{
    static const uint8_t expected[] = {
        0x01, 0x00, 0x80, 0x00, 0x01, 0x6F, 0x03, 0x82, 0x04, 0x00,
        0x03, 0x00, 0x80, 0x00, 0x01, 0x55, 0x05, 0x44, 0x41, 0xBC, 0x00, 0x00,
    };
    uint64_t now = 10U * MINUTE_MS;
    size_t len;

    queue_real(&B, 1, 23.5f, now - (3U * MINUTE_MS));
    queue_flags(&B, 1, false, now - (1U * MINUTE_MS));
    len = bridge_next_frame(&B, now, &RADIO_SF7, Frame, sizeof(Frame), &Fport);
    TEST_ASSERT_EQUAL_size_t(sizeof(expected), len);
    TEST_ASSERT_EQUAL_UINT8(BRIDGE_FPORT_V1, Fport);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, Frame, sizeof(expected));
}

static void check_capacity(const struct bridge_radio *radio, size_t values)
{
    uint32_t i;
    size_t len;

    for (i = 1; i <= 30; i++) {
        queue_real(&B, i, (float)i, 0);
    }
    len = bridge_next_frame(&B, 0, radio, Frame, sizeof(Frame), &Fport);
    TEST_ASSERT_EQUAL_size_t(values * 12U, len);
    TEST_ASSERT_EQUAL_size_t(values, count_records(Frame, len));
}

static void test_capacity_at_sf12_is_4_values(void)
{
    check_capacity(&RADIO_SF12, 4);
}

static void test_capacity_at_sf9_is_9_values(void)
{
    check_capacity(&RADIO_SF9, 9);
}

static void test_capacity_at_sf7_is_18_values(void)
{
    check_capacity(&RADIO_SF7, 18);
}

static void test_age_is_capped_at_255_minutes(void)
{
    uint64_t now = 1000U * MINUTE_MS;

    queue_real(&B, 1, 1.0f, now - (300U * MINUTE_MS));
    bridge_next_frame(&B, now, &RADIO_SF7, Frame, sizeof(Frame), &Fport);
    TEST_ASSERT_EQUAL_UINT8(255, Frame[0]);
}

static void test_age_of_a_change_in_the_future_is_zero(void)
{
    queue_real(&B, 1, 1.0f, 5000);
    bridge_next_frame(&B, 1000, &RADIO_SF7, Frame, sizeof(Frame), &Fport);
    TEST_ASSERT_EQUAL_UINT8(0, Frame[0]);
}

static void test_value_too_long_for_the_rate_is_dropped(void)
{
    struct bridge_stats stats;

    queue_bytes(&B, 1, 60, 0xAA, 0);
    TEST_ASSERT_EQUAL_size_t(
        0, bridge_next_frame(&B, 0, &RADIO_SF12, Frame, sizeof(Frame), &Fport));
    TEST_ASSERT_EQUAL_UINT(1, Drops);
    TEST_ASSERT_EQUAL_size_t(60, Dropped_Len);
    bridge_get_stats(&B, 0, &stats);
    TEST_ASSERT_EQUAL_UINT32(1, stats.values_dropped);
    TEST_ASSERT_EQUAL_size_t(0, stats.pending);
}

static void test_property_above_255_is_rejected(void)
{
    uint8_t data[5];
    struct bridge_value v = { 1, 300, data, 5, 0 };

    encode_real(data, 1.0f);
    TEST_ASSERT_EQUAL(BRIDGE_BAD_PROPERTY, bridge_on_value(&B, &v, 0));
}

static void test_value_longer_than_255_bytes_is_rejected(void)
{
    TEST_ASSERT_EQUAL(BRIDGE_TOO_LONG, queue_bytes(&B, 1, 256, 0, 0));
}

static void test_table_full_rejects_a_new_object(void)
{
    uint32_t i;

    for (i = 0; i < BRIDGE_KEYS_MAX; i++) {
        TEST_ASSERT_EQUAL(BRIDGE_QUEUED, queue_real(&B, i, 1.0f, 0));
    }
    TEST_ASSERT_EQUAL(
        BRIDGE_TABLE_FULL, queue_real(&B, BRIDGE_KEYS_MAX, 1.0f, 0));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_example_frame_of_the_documentation);
    RUN_TEST(test_capacity_at_sf12_is_4_values);
    RUN_TEST(test_capacity_at_sf9_is_9_values);
    RUN_TEST(test_capacity_at_sf7_is_18_values);
    RUN_TEST(test_age_is_capped_at_255_minutes);
    RUN_TEST(test_age_of_a_change_in_the_future_is_zero);
    RUN_TEST(test_value_too_long_for_the_rate_is_dropped);
    RUN_TEST(test_property_above_255_is_rejected);
    RUN_TEST(test_value_longer_than_255_bytes_is_rejected);
    RUN_TEST(test_table_full_rejects_a_new_object);
    return UNITY_END();
}
