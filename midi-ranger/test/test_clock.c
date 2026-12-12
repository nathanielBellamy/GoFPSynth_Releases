/*
 * MIDI clock (M3): thru with per-port enable, internal master, follow an
 * external master. Fake HAL with a 1 ms clock; port 0 IN, ports 1-5 OUT.
 */
#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "test.h"

static app_config_t cfg_with(uint8_t mode)
{
    fake_reset();
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.clock_mode = mode;
    return cfg;
}

static void feed(const uint8_t *b, int n)
{
    for (int i = 0; i < n; i++) app_feed(&fake_app, 0, b[i]);
}

static void feed1(uint8_t b) { feed(&b, 1); }

static int count_byte(int port, uint8_t b)
{
    int n = 0;
    for (int i = 0; i < fake_out_len[port]; i++) n += fake_out[port][i] == b;
    return n;
}

static void clear(void)
{
    for (int p = 0; p < FAKE_PORTS; p++) fake_out_len[p] = 0;
}

static void run_ms(int ms)
{
    for (int i = 0; i < ms; i++) {
        fake_now++;
        app_tick(&fake_app);
    }
}

static void test_thru_respects_clock_out_mask(void)
{
    app_config_t cfg = cfg_with(CLOCK_THRU);
    cfg.clock_out_mask = 0x02; /* only port 1 wants clock */
    app_init(&fake_app, &fake_hal, &cfg);
    feed1(0xF8);
    feed1(0xFA);
    CHECK_EQ(count_byte(1, 0xF8), 1);
    CHECK_EQ(count_byte(1, 0xFA), 1);
    CHECK_EQ(fake_out_len[2], 0); /* port 2 doesn't */
    const uint8_t cc[] = {0xB0, 1, 64};
    feed(cc, 3);
    CHECK_EQ(fake_out_len[2], 3); /* ...but still gets everything else */
}

/* Internal master at 120 BPM: Start, then 48 clocks a second, then Stop. */
static void test_internal_master(void)
{
    app_config_t cfg = cfg_with(CLOCK_INTERNAL);
    app_init(&fake_app, &fake_hal, &cfg);
    run_ms(100);
    CHECK_EQ(fake_out_len[1], 0); /* not playing: silent */
    feed1(0xF8);                  /* someone else's clock: ignored, not passed on */
    CHECK_EQ(fake_out_len[1], 0);
    feed1(0xFA);                  /* the KeyStep's play button */
    run_ms(1000);
    CHECK_EQ(fake_out[1][0], 0xFA); /* Start first */
    int clocks = count_byte(1, 0xF8);
    CHECK(clocks >= 48 && clocks <= 49);
    CHECK_EQ(count_byte(3, 0xF8), clocks); /* every clock output */
    clear();
    feed1(0xFC);
    run_ms(100);
    CHECK_EQ(count_byte(1, 0xFC), 1);
    CHECK_EQ(count_byte(1, 0xF8), 0);

    /* Continue mid-song: song position (16ths) first, then Continue, then clocks again */
    clear();
    feed1(0xFB);
    run_ms(50);
    CHECK_EQ(fake_out[1][0], 0xF2);
    uint32_t spp = (uint32_t)fake_out[1][1] | ((uint32_t)fake_out[1][2] << 7);
    CHECK(spp >= 8 && spp <= 9); /* ~1.1 s at 120 BPM = 2.2 beats = 8.8 sixteenths */
    CHECK_EQ(fake_out[1][3], 0xFB);
    CHECK(count_byte(1, 0xF8) >= 2);
}

static void test_internal_tempo(void)
{
    app_config_t cfg = cfg_with(CLOCK_INTERNAL);
    cfg.tempo_us_per_quarter = 600000; /* 100 BPM: 40 clocks a second */
    app_init(&fake_app, &fake_hal, &cfg);
    feed1(0xFA);
    run_ms(1000);
    int clocks = count_byte(1, 0xF8);
    CHECK(clocks >= 40 && clocks <= 41);
}

/* Follow: clocks every 25 ms = 100 BPM; tempo and position track the master. */
static void test_follow_external_master(void)
{
    app_config_t cfg = cfg_with(CLOCK_FOLLOW);
    cfg.clock_in_port = 0;
    app_init(&fake_app, &fake_hal, &cfg);
    feed1(0xFA);
    for (int i = 0; i < 96; i++) { /* 4 beats */
        feed1(0xF8);
        run_ms(25);
    }
    const transport_t *t = app_transport(&fake_app);
    CHECK(t->playing);
    CHECK(t->us_per_quarter >= 594000 && t->us_per_quarter <= 606000);
    uint32_t pos = transport_ticks(t, fake_now * 1000u);
    CHECK(pos >= 4 * TRANSPORT_PPQ - 40 && pos <= 4 * TRANSPORT_PPQ + 40);
    CHECK_EQ(count_byte(1, 0xF8), 96); /* the master's clock goes through */

    /* It speeds up to 150 BPM (clocks every ~16.7 ms): we follow. */
    for (int i = 0; i < 96; i++) {
        feed1(0xF8);
        run_ms(i % 3 == 2 ? 16 : 17);
    }
    CHECK(t->us_per_quarter >= 390000 && t->us_per_quarter <= 410000);

    /* Song position: jump to bar 3 (32 sixteenths) */
    const uint8_t spp[] = {0xF2, 32, 0};
    feed(spp, 3);
    CHECK_EQ(transport_ticks(t, fake_now * 1000u), 32 * 240);
    feed1(0xFC);
    CHECK(!t->playing);
}

/* An arp following an external master: one 1/16 step per 6 clocks. */
static void test_arp_follows_external_clock(void)
{
    app_config_t cfg = cfg_with(CLOCK_FOLLOW);
    cfg.route[0].out_mask = 0x02;
    app_init(&fake_app, &fake_hal, &cfg);
    chord_part_t part;
    chord_default_part(&part);
    part.rhythm = CHORD_RHYTHM_UP;
    app_set_part(&fake_app, 1, &part);
    feed1(0xFA);
    const uint8_t on[] = {0x90, 48, 100};
    feed(on, 3);
    clear();
    int steps = 0;
    for (int i = 0; i < 24 * 4; i++) { /* 4 beats at 100 BPM = 16 sixteenths */
        feed1(0xF8);
        for (int k = 0; k < 25; k++) {
            fake_now++;
            app_tick(&fake_app);
        }
    }
    for (int i = 0; i + 2 < fake_out_len[1]; i++)
        if (fake_out[1][i] == 0x90 && fake_out[1][i + 2]) steps++;
    CHECK(steps >= 15 && steps <= 17);
}

/* Follow: Stop/Start pauses and clock dropouts must not slam tempo to 10 BPM or overflow. */
static void test_follow_survives_pause_and_stop_start(void)
{
    app_config_t cfg = cfg_with(CLOCK_FOLLOW);
    cfg.clock_in_port = 0;
    app_init(&fake_app, &fake_hal, &cfg);
    feed1(0xFA);
    for (int i = 0; i < 24; i++) { /* lock to 100 BPM (25 ms/clock) */
        feed1(0xF8);
        run_ms(25);
    }
    const transport_t *t = app_transport(&fake_app);
    CHECK(t->us_per_quarter >= 594000 && t->us_per_quarter <= 606000);

    /* Stop, pause 5 s, then Start at 150 BPM (~17 ms/clock): no 10 BPM dip. */
    feed1(0xFC);
    run_ms(5000);
    feed1(0xFA);
    feed1(0xF8); /* downbeat: keeps prior 100 BPM until interval 1 arrives */
    CHECK(t->us_per_quarter >= 594000 && t->us_per_quarter <= 606000);
    run_ms(17);
    feed1(0xF8); /* locks immediately to ~147 BPM (17 ms * 24 = 408 ms) */
    CHECK(t->us_per_quarter >= 400000 && t->us_per_quarter <= 416000);

    /* Quick Stop -> 150 ms pause -> Start (under the 250 ms gap timeout): still no drag. */
    feed1(0xFC);
    run_ms(150);
    feed1(0xFA);
    feed1(0xF8);
    CHECK(t->us_per_quarter >= 400000 && t->us_per_quarter <= 416000);
    run_ms(17);
    feed1(0xF8);
    CHECK(t->us_per_quarter >= 400000 && t->us_per_quarter <= 416000);

    /* Clock cable pulled for 15 minutes with no Stop/Start (used to overflow uint32):
     * stays sane and relocks cleanly on the second pulse back. */
    fake_now += 900000u; /* +15 min in ms -> +900,000,000 us */
    app_tick(&fake_app);
    feed1(0xF8);
    CHECK(t->us_per_quarter >= 400000 && t->us_per_quarter <= 416000);
    run_ms(20);
    feed1(0xF8); /* 20 ms * 24 = 480 ms (125 BPM) */
    CHECK(t->us_per_quarter >= 475000 && t->us_per_quarter <= 485000);
}

/* app_apply_settings preserves running clock follow/internal state and applies new tempos. */
static void test_apply_settings_preserves_clock_and_updates_tempo(void)
{
    /* 1. CLOCK_FOLLOW: applying settings mid-song keeps clock.pos and locked tempo. */
    app_config_t cfg = cfg_with(CLOCK_FOLLOW);
    cfg.clock_in_port = 0;
    app_init(&fake_app, &fake_hal, &cfg);
    feed1(0xFA);
    for (int i = 0; i < 48; i++) { /* 2 beats = 1920 ticks at 100 BPM */
        feed1(0xF8);
        run_ms(25);
    }
    const transport_t *t = app_transport(&fake_app);
    CHECK(t->us_per_quarter >= 594000 && t->us_per_quarter <= 606000);
    app_config_t next = *app_config(&fake_app);
    next.chord.parts[0].octave = -1;
    app_apply_settings(&fake_app, &next);
    feed1(0xF8);
    uint32_t pos = transport_ticks(t, fake_now * 1000u);
    CHECK_EQ(pos, 48u * CLOCK_TICKS_PER_CLOCK); /* did NOT snap back to tick 0 */
    CHECK(t->us_per_quarter >= 594000 && t->us_per_quarter <= 606000);

    /* 2. CLOCK_INTERNAL: a new tempo in settings takes effect without spurious Start/Continue. */
    cfg = cfg_with(CLOCK_INTERNAL);
    app_init(&fake_app, &fake_hal, &cfg);
    feed1(0xFA);
    run_ms(500);
    clear();
    next = *app_config(&fake_app);
    next.tempo_us_per_quarter = 400000; /* 150 BPM */
    app_apply_settings(&fake_app, &next);
    run_ms(20);
    CHECK_EQ(app_transport(&fake_app)->us_per_quarter, 400000);
    CHECK_EQ(count_byte(1, 0xFA), 0);
    CHECK_EQ(count_byte(1, 0xFB), 0);
}

/* Ratchet with step_len < hits (e.g. chord settling 1 tick before a grid line) must not
 * fire zero-length back-to-back repeats. */
static void test_ratchet_skips_zero_sub_length(void)
{
    app_config_t cfg = cfg_with(CLOCK_INTERNAL);
    cfg.chord.settle_ms = 0;
    cfg.route[0].out_mask = 0x01;
    cfg.dest_count = 1;
    cfg.dest[0] = (app_dest_t){0, 1, 0, 0};
    cfg.chord.parts[0].tones = CHORD_TONE_ROOT;
    cfg.chord.parts[0].rhythm = CHORD_RHYTHM_CHORD;
    cfg.chord.parts[0].rate = CHORD_RATE_1_16; /* 240 ticks = 125 ms at 120 BPM */
    cfg.chord.parts[0].ratchet = 100;
    cfg.chord.parts[0].ratchet_max = 3;
    app_init(&fake_app, &fake_hal, &cfg);
    feed1(0xFA);
    run_ms(124); /* 1 ms (~2 ticks) before the 240-tick grid boundary */
    clear();
    const uint8_t on[] = {0x90, 48, 100};
    feed(on, 3);
    /* Before the boundary arrives (next 1 ms), only the initial hit should sound. */
    int note_ons = 0;
    for (int i = 0; i + 2 < fake_out_len[1]; i++) {
        if (fake_out[1][i] == 0x90 && fake_out[1][i + 2] > 0) note_ons++;
    }
    CHECK_EQ(note_ons, 1);
    app_tick(&fake_app); /* same timestamp: zero-length ratchet would burst here */
    note_ons = 0;
    for (int i = 0; i + 2 < fake_out_len[1]; i++) {
        if (fake_out[1][i] == 0x90 && fake_out[1][i + 2] > 0) note_ons++;
    }
    CHECK_EQ(note_ons, 1);
}

void run_clock_tests(void)
{
    printf("clock\n");
    RUN_TEST(test_thru_respects_clock_out_mask);
    RUN_TEST(test_internal_master);
    RUN_TEST(test_internal_tempo);
    RUN_TEST(test_follow_external_master);
    RUN_TEST(test_arp_follows_external_clock);
    RUN_TEST(test_follow_survives_pause_and_stop_start);
    RUN_TEST(test_apply_settings_preserves_clock_and_updates_tempo);
    RUN_TEST(test_ratchet_skips_zero_sub_length);
}
