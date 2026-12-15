/*
 * test_airtime.c - Time on air after Semtech AN1200.13.
 */
#include "support.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void test_sf12_full_frame_takes_2793_ms(void)
{
    TEST_ASSERT_EQUAL_UINT32(2793472U, bridge_airtime_us(12, 125, 51));
}

static void test_sf7_full_frame_takes_369_ms(void)
{
    TEST_ASSERT_EQUAL_UINT32(368896U, bridge_airtime_us(7, 125, 222));
}

static void test_sf7_51_bytes_takes_118_ms(void)
{
    TEST_ASSERT_EQUAL_UINT32(118016U, bridge_airtime_us(7, 125, 51));
}

static void test_invalid_spreading_factor_gives_zero(void)
{
    TEST_ASSERT_EQUAL_UINT32(0U, bridge_airtime_us(6, 125, 10));
    TEST_ASSERT_EQUAL_UINT32(0U, bridge_airtime_us(13, 125, 10));
    TEST_ASSERT_EQUAL_UINT32(0U, bridge_airtime_us(7, 0, 10));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sf12_full_frame_takes_2793_ms);
    RUN_TEST(test_sf7_full_frame_takes_369_ms);
    RUN_TEST(test_sf7_51_bytes_takes_118_ms);
    RUN_TEST(test_invalid_spreading_factor_gives_zero);
    return UNITY_END();
}
