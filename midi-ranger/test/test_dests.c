/*
 * Destinations (plan/04): a Part to any number of (port, channel, octave); parts sharing
 * a (port, channel) without hanging or cutting each other's notes; the player's
 * controllers once per (port, channel); bend + drift per part; changing destinations;
 * the part mixer (mute / solo / gain), which acts on what goes to the destinations.
 * Fake HAL: port 0 IN, ports 1..5 OUT (all messages are 3 bytes here).
 */
#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "params.h"
#include "test.h"

#define BIT(n) (1u << (n))

static void feed3(uint8_t a, uint8_t b, uint8_t c)
{
    app_feed(&fake_app, 0, a);
    app_feed(&fake_app, 0, b);
    app_feed(&fake_app, 0, c);
}

static void run_ms(int ms)
{
    for (int i = 0; i < ms; i++) {
        fake_now++;
        app_tick(&fake_app);
    }
}

static void clear_out(void) { memset(fake_out_len, 0, sizeof fake_out_len); }

/* Messages on `port` with this status (and data1, or -1 for any). */
static int count(int port, uint8_t status, int d1)
{
    int n = 0;
    for (int i = 0; i + 2 < fake_out_len[port]; i += 3) {
        if (fake_out[port][i] == status && (d1 < 0 || fake_out[port][i + 1] == d1)) n++;
    }
    return n;
}

/* Default config (chords on, input 0 drives `parts`), with these destinations. */
static void setup(app_mask_t parts, const app_dest_t *d, uint8_t n)
{
    fake_reset();
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.route[0].out_mask = parts;
    cfg.dest_count = n;
    memcpy(cfg.dest, d, n * sizeof *d);
    app_init(&fake_app, &fake_hal, &cfg);
}

static void test_dests_default_is_part_n_to_port_n(void)
{
    fake_reset();
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    CHECK_EQ(cfg.dest_count, 5);
    for (int i = 0; i < 5; i++) {
        CHECK_EQ(cfg.dest[i].part, i + 1);
        CHECK_EQ(cfg.dest[i].port, i + 1);
        CHECK_EQ(cfg.dest[i].channel, APP_DEST_CH_PART);
        CHECK_EQ(cfg.dest[i].octave, 0);
    }
}

static void test_dests_one_part_many_places(void)
{
    /* Part 0 (the first: no port behind it) -> port 1 as played, and port 3 on
     * channel 5 an octave up: a doubled line. */
    const app_dest_t d[] = {{0, 1, APP_DEST_CH_PART, 0}, {0, 3, 4, 1}};
    setup(BIT(0), d, 2);
    feed3(0x90, 48, 100); /* C3: C major */
    run_ms(30);
    CHECK_EQ(count(1, 0x90, 48), 1);
    CHECK_EQ(count(1, 0x90, 52), 1);
    CHECK_EQ(count(1, 0x90, 55), 1);
    CHECK_EQ(count(3, 0x94, 60), 1); /* +12, channel 5 */
    CHECK_EQ(count(3, 0x94, 64), 1);
    CHECK_EQ(count(3, 0x94, 67), 1);
    CHECK_EQ(fake_out_len[2], 0);
    feed3(0x80, 48, 0);
    run_ms(5);
    CHECK_EQ(count(3, 0x84, 60), 1);
    CHECK_EQ(count(1, 0x80, 48), 1);
}

static void test_dests_shared_channel_no_cut_no_hang(void)
{
    /* Part 1 holds the chord, part 2 arpeggiates it, both on port 1 channel 1. The arp's
     * note-offs must not cut the held chord; at the end everything is off exactly once. */
    const app_dest_t d[] = {{1, 1, 0, 0}, {2, 1, 0, 0}};
    setup(BIT(1) | BIT(2), d, 2);
    app_config_t cfg = *app_config(&fake_app);
    cfg.chord.parts[2].rhythm = CHORD_RHYTHM_UP;
    app_apply_settings(&fake_app, &cfg);
    feed3(0x90, 48, 100);
    run_ms(1000); /* the arp steps over C E G a few times */
    CHECK(count(1, 0x90, 48) >= 3);   /* the hold, and the arp re-triggering it */
    CHECK_EQ(count(1, 0x80, 48), 0);  /* never cut while the hold has it */
    CHECK_EQ(count(1, 0x80, 52), 0);
    CHECK_EQ(count(1, 0x80, 55), 0);
    feed3(0x80, 48, 0);
    run_ms(50);
    CHECK_EQ(count(1, 0x80, 48), 1); /* off once, when the last holder lets go */
    CHECK_EQ(count(1, 0x80, 52), 1);
    CHECK_EQ(count(1, 0x80, 55), 1);
    for (int i = 0; i < 16; i++) {
        CHECK_EQ(fake_app.dest_held[0][i], 0);
        CHECK_EQ(fake_app.dest_held[1][i], 0);
    }
}

static void test_dests_octave_out_of_range(void)
{
    const app_dest_t d[] = {{1, 1, 0, 3}};
    setup(BIT(1), d, 1);
    feed3(0x90, 100, 100); /* 100 + 36 > 127: dropped, on and off */
    run_ms(30);
    feed3(0x80, 100, 0);
    run_ms(5);
    CHECK_EQ(count(1, 0x90, -1), 0);
    CHECK_EQ(count(1, 0x80, -1), 0);
}

static void test_dests_player_controllers_once_per_channel(void)
{
    /* Parts 1 and 2 both on port 1 ch 3, part 2 also on port 2 ch 3: the mod wheel goes
     * to (1, 3) once and (2, 3) once. */
    const app_dest_t d[] = {{1, 1, 2, 0}, {2, 1, 2, 0}, {2, 2, 2, 1}};
    setup(BIT(1) | BIT(2), d, 3);
    feed3(0xB0, 1, 64);
    CHECK_EQ(count(1, 0xB2, 1), 1);
    CHECK_EQ(count(2, 0xB2, 1), 1);
    CHECK_EQ(fake_out_len[3], 0);
    /* The player's bend goes to every destination's channel. */
    clear_out();
    feed3(0xE0, 0, 80);
    CHECK_EQ(count(1, 0xE2, -1), 2); /* one per part (they share it: the last wins) */
    CHECK_EQ(count(2, 0xE2, -1), 1);
}

static void test_dests_change_releases_notes(void)
{
    const app_dest_t d[] = {{1, 1, 0, 0}};
    setup(BIT(1), d, 1);
    feed3(0x90, 48, 100);
    run_ms(30);
    clear_out();
    const app_dest_t next[] = {{1, 2, 5, 0}};
    app_set_dests(&fake_app, next, 1);
    CHECK_EQ(count(1, 0x80, 48), 1); /* the old destination is let go */
    CHECK_EQ(count(1, 0x80, 52), 1);
    CHECK_EQ(app_config(&fake_app)->dest_count, 1);
    CHECK_EQ(app_config(&fake_app)->dest[0].port, 2);
    feed3(0x80, 48, 0);
    feed3(0x90, 50, 100);
    run_ms(30);
    CHECK_EQ(count(2, 0x95, 50), 1); /* the new one plays */
}

static void test_dests_invalid_dropped(void)
{
    fake_reset();
    fake_caps[4] = HAL_PORT_CAN_IN; /* not an OUT */
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    const app_dest_t d[] = {{1, 1, 0, 0},  {16, 1, 0, 0}, {1, 0, 0, 0}, {1, 4, 0, 0},
                            {1, 2, 16, 0}, {1, 2, 0, 4},  {15, 3, 9, -3}};
    cfg.dest_count = 7;
    memcpy(cfg.dest, d, sizeof d);
    app_init(&fake_app, &fake_hal, &cfg);
    const app_config_t *a = app_config(&fake_app);
    CHECK_EQ(a->dest_count, 2); /* part 16, port 0 (IN), port 4 (IN), channel 16, octave 4: out */
    CHECK_EQ(a->dest[0].part, 1);
    CHECK_EQ(a->dest[1].part, 15);
    CHECK(app_stats(&fake_app)->config_errors >= 5);
}

static void test_dests_sixteen_parts(void)
{
    /* Part 15 plays on port 3 channel 16; parts with no destination are silent. */
    const app_dest_t d[] = {{15, 3, 15, 0}};
    setup(0xFFFF, d, 1);
    feed3(0x90, 48, 100);
    run_ms(30);
    CHECK_EQ(count(3, 0x9F, 48), 1);
    for (int p = 1; p < FAKE_PORTS; p++)
        if (p != 3) CHECK_EQ(fake_out_len[p], 0);
}

static void test_dests_drift_to_every_destination(void)
{
    const app_dest_t d[] = {{1, 1, 0, 0}, {1, 2, 6, 0}};
    setup(BIT(1), d, 2);
    app_config_t cfg = *app_config(&fake_app);
    cfg.chord.parts[1].vintage = 100;
    cfg.chord.parts[1].drift = CHORD_DRIFT_FAST;
    app_apply_settings(&fake_app, &cfg);
    feed3(0x90, 48, 100);
    run_ms(500);
    CHECK(count(1, 0xE0, -1) > 3); /* the part's drift, on both of its channels */
    CHECK(count(2, 0xE6, -1) > 3);
    CHECK_EQ(count(1, 0xE0, -1), count(2, 0xE6, -1));
}

static void test_dests_recording_part_zero(void)
{
    /* Part 0 can be armed now (none = APP_NO_PART). */
    const app_dest_t d[] = {{0, 1, 0, 0}};
    setup(BIT(0), d, 1);
    app_rec_arm(&fake_app, 0);
    uint8_t armed = 99;
    app_rec_state(&fake_app, &armed);
    CHECK_EQ(armed, 0);
    app_rec_arm(&fake_app, APP_NO_PART);
    app_rec_state(&fake_app, &armed);
    CHECK_EQ(armed, APP_NO_PART);
    app_rec_press(&fake_app); /* nothing armed: nothing happens */
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_IDLE);
}

static void test_dests_editing(void)
{
    app_dest_t d[APP_MAX_DESTS];
    uint8_t n = 0;
    CHECK(app_dest_toggle(d, &n, 2, 1, 5));  /* on */
    CHECK(app_dest_toggle(d, &n, 3, 1, 5));  /* another part on the same (port, ch): fine */
    CHECK(app_dest_toggle(d, &n, 2, 4, 0));
    CHECK_EQ(n, 3);
    CHECK_EQ(app_dest_find(d, n, 3, 1, 5), 1);
    CHECK(app_dest_octave(d, n, 2, 4, 0, 2));
    CHECK(app_dest_octave(d, n, 2, 4, 0, 9)); /* clamps */
    CHECK_EQ(d[2].octave, APP_DEST_OCTAVE_MAX);
    CHECK(!app_dest_octave(d, n, 9, 4, 0, 1)); /* not there */
    CHECK(!app_dest_toggle(d, &n, 2, 1, 5));  /* off: removed, the rest keep their order */
    CHECK_EQ(n, 2);
    CHECK(d[0].part == 3 && d[1].part == 2 && d[1].octave == APP_DEST_OCTAVE_MAX);
    CHECK_EQ(app_dest_find(d, n, 2, 1, 5), -1);
    n = 0;
    for (int i = 0; i < APP_MAX_DESTS; i++) app_dest_toggle(d, &n, (uint8_t)(i % 16), (uint8_t)(1 + i / 16), (uint8_t)(i % 16));
    CHECK_EQ(n, APP_MAX_DESTS);
    CHECK(!app_dest_toggle(d, &n, 0, 1, 1)); /* full: not added */
    CHECK_EQ(n, APP_MAX_DESTS);
}

/* ---- the part mixer ---------------------------------------------------------- */

/* The velocity of the last message on `port` with this status and note (-1: none). */
static int vel_of(int port, uint8_t status, int d1)
{
    int v = -1;
    for (int i = 0; i + 2 < fake_out_len[port]; i += 3) {
        if (fake_out[port][i] == status && fake_out[port][i + 1] == d1) v = fake_out[port][i + 2];
    }
    return v;
}

static void mix_set(const char *key, uint8_t part, uint8_t index)
{
    const param_desc_t *d = param_by_key(key);
    CHECK(d != NULL);
    if (d) CHECK(app_set_param(&fake_app, param_edit_id(d, part), index));
}

static bool all_released(void)
{
    for (int d = 0; d < APP_MAX_DESTS; d++)
        for (int i = 0; i < 16; i++)
            if (fake_app.dest_held[d][i]) return false;
    return true;
}

static void test_mix_mute_cuts_and_brings_back(void)
{
    /* Parts 1 and 2 hold the chord on ports 1 and 2. Muting part 1 lets go of its notes at
     * once (part 2 plays on); unmuting sounds its chord again; the key-up ends it once. */
    const app_dest_t d[] = {{1, 1, 0, 0}, {2, 2, 0, 0}};
    setup(BIT(1) | BIT(2), d, 2);
    feed3(0x90, 48, 90);
    run_ms(30);
    clear_out();
    mix_set("part.mute", 1, 1);
    run_ms(1);
    CHECK_EQ(count(1, 0x80, 48), 1);
    CHECK_EQ(count(1, 0x80, 52), 1);
    CHECK_EQ(count(1, 0x80, 55), 1);
    CHECK_EQ(fake_out_len[2], 0);
    CHECK_EQ(app_audible_parts(app_config(&fake_app)), 0xFFFF & ~BIT(1));
    feed3(0x90, 50, 90); /* a new chord while muted: only part 2 */
    run_ms(30);
    CHECK_EQ(count(1, 0x90, -1), 0);
    CHECK(count(2, 0x90, -1) > 0);
    feed3(0x80, 50, 0);
    run_ms(30);
    clear_out();
    mix_set("part.mute", 1, 0);
    run_ms(1);
    CHECK_EQ(vel_of(1, 0x90, 48), 90); /* the held C chord, as played */
    CHECK_EQ(count(1, 0x90, 52), 1);
    CHECK_EQ(count(1, 0x90, 55), 1);
    CHECK_EQ(fake_out_len[2], 0);
    feed3(0x80, 48, 0);
    run_ms(50);
    CHECK_EQ(count(1, 0x80, 48), 1);
    CHECK_EQ(count(1, 0x80, 52), 1);
    CHECK(all_released());
}

static void test_mix_solo(void)
{
    /* Solo part 2: parts 1 and 3 stop; muting the soloed part too leaves silence; solo part 3
     * as well and it comes back with part 2's... no: part 2 is muted, so only part 3. */
    const app_dest_t d[] = {{1, 1, 0, 0}, {2, 2, 0, 0}, {3, 3, 0, 0}};
    setup(BIT(1) | BIT(2) | BIT(3), d, 3);
    feed3(0x90, 48, 100);
    run_ms(30);
    clear_out();
    mix_set("part.solo", 2, 1);
    run_ms(1);
    CHECK_EQ(app_audible_parts(app_config(&fake_app)), BIT(2));
    CHECK_EQ(count(1, 0x80, 48), 1);
    CHECK_EQ(count(3, 0x80, 48), 1);
    CHECK_EQ(fake_out_len[2], 0);
    mix_set("part.mute", 2, 1); /* mute wins over solo */
    run_ms(1);
    CHECK_EQ(count(2, 0x80, 48), 1);
    CHECK_EQ(app_audible_parts(app_config(&fake_app)), 0);
    clear_out();
    mix_set("part.solo", 3, 1);
    run_ms(1);
    CHECK_EQ(count(3, 0x90, 48), 1);
    CHECK_EQ(fake_out_len[1] + fake_out_len[2], 0);
    mix_set("part.solo", 2, 0); /* clearing solos and mutes: everyone */
    mix_set("part.solo", 3, 0);
    mix_set("part.mute", 2, 0);
    run_ms(1);
    CHECK_EQ(app_audible_parts(app_config(&fake_app)), 0xFFFF);
    CHECK_EQ(count(1, 0x90, 48), 1);
    CHECK_EQ(count(2, 0x90, 48), 1);
    CHECK_EQ(count(3, 0x90, 48), 1); /* still on: not sounded twice */
    feed3(0x80, 48, 0);
    run_ms(50);
    CHECK(all_released());
}

static void test_mix_gain(void)
{
    const app_dest_t d[] = {{1, 1, 0, 0}, {2, 2, 0, 0}, {3, 3, 0, 0}};
    setup(BIT(1) | BIT(2) | BIT(3), d, 3);
    mix_set("part.gain", 1, 10); /* 50 % */
    mix_set("part.gain", 2, 30); /* 150 % */
    mix_set("part.gain", 3, 0);  /* 0 %: silent */
    CHECK_EQ(app_config(&fake_app)->chord.parts[2].gain, 150);
    feed3(0x90, 48, 60);
    run_ms(30);
    CHECK_EQ(vel_of(1, 0x90, 48), 30);
    CHECK_EQ(vel_of(2, 0x90, 48), 90);
    CHECK_EQ(fake_out_len[3], 0);
    feed3(0x80, 48, 0);
    feed3(0x90, 48, 100);
    run_ms(30);
    CHECK_EQ(vel_of(2, 0x90, 48), 127); /* clamped */
    feed3(0x80, 48, 0);
    run_ms(30);
    CHECK_EQ(fake_out_len[3], 0); /* no note-offs either */
    CHECK(all_released());
}

static void test_mix_engine_plays_on(void)
{
    /* Part 2 echoes part 1. Muting the leader leaves the echo playing; a muted arp sends
     * nothing, and unmuted it comes back on its next step (not straight away). */
    const app_dest_t d[] = {{1, 1, 0, 0}, {2, 2, 0, 0}, {3, 3, 0, 0}};
    setup(BIT(1) | BIT(2) | BIT(3), d, 3);
    app_config_t cfg = *app_config(&fake_app);
    cfg.chord.parts[2].rhythm = CHORD_RHYTHM_ECHO;
    cfg.chord.parts[2].follow = 1;
    cfg.chord.parts[3].rhythm = CHORD_RHYTHM_UP;
    cfg.chord.parts[1].mute = 1;
    cfg.chord.parts[3].mute = 1;
    app_apply_settings(&fake_app, &cfg);
    feed3(0x90, 48, 100);
    run_ms(1500);
    CHECK_EQ(fake_out_len[1], 0);
    CHECK_EQ(fake_out_len[3], 0);
    CHECK_EQ(count(2, 0x90, 48), 1); /* the echo of the (muted) held chord */
    mix_set("part.mute", 3, 0);
    run_ms(1);
    CHECK_EQ(fake_out_len[3], 0); /* stepped: waits for its step */
    run_ms(1000);
    CHECK(count(3, 0x90, -1) > 0);
    feed3(0x80, 48, 0);
    run_ms(3000);
    CHECK(all_released());
}

void run_dests_tests(void)
{
    RUN_TEST(test_dests_editing);
    RUN_TEST(test_dests_default_is_part_n_to_port_n);
    RUN_TEST(test_dests_one_part_many_places);
    RUN_TEST(test_dests_shared_channel_no_cut_no_hang);
    RUN_TEST(test_dests_octave_out_of_range);
    RUN_TEST(test_dests_player_controllers_once_per_channel);
    RUN_TEST(test_dests_change_releases_notes);
    RUN_TEST(test_dests_invalid_dropped);
    RUN_TEST(test_dests_sixteen_parts);
    RUN_TEST(test_dests_drift_to_every_destination);
    RUN_TEST(test_dests_recording_part_zero);
    RUN_TEST(test_mix_mute_cuts_and_brings_back);
    RUN_TEST(test_mix_solo);
    RUN_TEST(test_mix_gain);
    RUN_TEST(test_mix_engine_plays_on);
}
