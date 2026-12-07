/*
 * Transport tests: tempo, position, no drift, wrap, scheduling (time_of),
 * plus the app's next-deadline report.
 */
#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "test.h"
#include "transport.h"

#define PPQ TRANSPORT_PPQ

static void test_ticks_at_120_bpm(void)
{
    transport_t t;
    transport_init(&t, 0);
    CHECK_EQ(t.us_per_quarter, 500000);
    CHECK_EQ(transport_ticks(&t, 0), 0);
    CHECK_EQ(transport_ticks(&t, 250000), PPQ / 2);
    CHECK_EQ(transport_ticks(&t, 500000), PPQ);
    CHECK_EQ(transport_ticks(&t, 499999), PPQ - 1);
}

/* 10 minutes in 1 ms steps, at a tempo that doesn't divide evenly: the
 * position must equal the exact formula (the remainder is carried). */
static void test_no_drift_over_ten_minutes(void)
{
    const uint32_t tempos[] = {500000, 451128 /* ~133 BPM */, 60000, 6000000};
    for (unsigned k = 0; k < sizeof tempos / sizeof tempos[0]; k++) {
        transport_t t;
        transport_init(&t, 0);
        transport_set_tempo(&t, 0, tempos[k]);
        uint32_t now = 0;
        for (int ms = 0; ms < 600000; ms++) {
            now += 1000;
            transport_tick(&t, now);
        }
        uint64_t exact = (uint64_t)600000000u * PPQ / tempos[k];
        CHECK_EQ(transport_ticks(&t, now), (uint32_t)exact);
    }
}

static void test_tempo_change_is_continuous(void)
{
    transport_t t;
    transport_init(&t, 0);
    transport_set_tempo(&t, 1000000, 1000000); /* at 1 s: 120 -> 60 BPM */
    CHECK_EQ(transport_ticks(&t, 1000000), 2 * PPQ);
    CHECK_EQ(transport_ticks(&t, 2000000), 3 * PPQ);
    transport_set_tempo(&t, 1, 1); /* clamped to the fastest tempo */
    CHECK_EQ(t.us_per_quarter, TRANSPORT_US_PER_QUARTER_MIN);
}

static void test_locate_and_time_of(void)
{
    const uint32_t tempos[] = {500000, 451128, 60000, 1234567};
    for (unsigned k = 0; k < sizeof tempos / sizeof tempos[0]; k++) {
        transport_t t;
        transport_init(&t, 0);
        transport_set_tempo(&t, 0, tempos[k]);
        transport_locate(&t, 1000, 7 * PPQ + 3, 0, true); /* host says: here, playing */
        CHECK(t.playing);
        CHECK_EQ(transport_ticks(&t, 1000), 7 * PPQ + 3);
        transport_tick(&t, 54321); /* leaves a fractional tick behind */
        uint32_t now_ticks = transport_ticks(&t, 54321);
        CHECK(transport_time_of(&t, now_ticks) <= 54321); /* already reached: now or earlier */
        for (uint32_t target = now_ticks + 1; target < now_ticks + 5 * PPQ; target += 97) {
            uint32_t at = transport_time_of(&t, target);
            /* `at` is the first µs where the position reaches the target */
            CHECK(transport_ticks(&t, at) >= target);
            CHECK(transport_ticks(&t, at - 1) < target);
        }
    }
}

static void test_survives_us_wrap(void)
{
    transport_t t;
    uint32_t now = 0xFFFFFFFFu - 300000u; /* 0.3 s before the µs clock wraps */
    transport_init(&t, now);
    for (int ms = 0; ms < 1000; ms++) {
        now += 1000; /* wraps along the way */
        transport_tick(&t, now);
    }
    CHECK_EQ(transport_ticks(&t, now), 2 * PPQ); /* 1 s at 120 BPM */
}

static void test_app_reports_next_deadline(void)
{
    fake_reset();
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    app_init(&fake_app, &fake_hal, &cfg);
    uint32_t due;
    CHECK(!app_next_due(&fake_app, &due)); /* idle: nothing scheduled */

    fake_now = 100;
    const uint8_t on[] = {0x90, 48, 100};
    for (int i = 0; i < 3; i++) app_feed(&fake_app, 0, on[i]);
    CHECK(app_next_due(&fake_app, &due));
    CHECK_EQ(due, (100 + 15) * 1000); /* the chord settles 15 ms after the key */

    fake_now = 115;
    app_tick(&fake_app);
    CHECK(!app_next_due(&fake_app, &due)); /* played: nothing left to do */

    /* A SysEx in progress schedules its timeout. */
    fake_now = 200;
    const uint8_t sx[] = {0xF0, 0x7D};
    for (int i = 0; i < 2; i++) app_feed(&fake_app, 0, sx[i]);
    CHECK(app_next_due(&fake_app, &due));
    CHECK_EQ(due, (200 + APP_SYSEX_TIMEOUT_MS) * 1000);
}

void run_transport_tests(void)
{
    printf("transport\n");
    RUN_TEST(test_ticks_at_120_bpm);
    RUN_TEST(test_no_drift_over_ten_minutes);
    RUN_TEST(test_tempo_change_is_continuous);
    RUN_TEST(test_locate_and_time_of);
    RUN_TEST(test_survives_us_wrap);
    RUN_TEST(test_app_reports_next_deadline);
}
