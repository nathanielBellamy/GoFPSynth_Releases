/*
 * End-to-end chord tests: raw bytes in via app_feed(), raw bytes out of the
 * fake HAL. Note numbers use C4 = 60, so C3 = 48.
 */
#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "test.h"

enum { C3 = 48, Eb3 = 51, E3 = 52, F3 = 53, G3 = 55, Bb3 = 58, B3 = 59, F4 = 65,
       G4 = 67, A4 = 69, D5 = 74 };

#define VEL 100
#define SETTLE 15

static void setup(void)
{
    fake_reset();
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg); /* port 0 IN (chords on) -> ports 1-5 OUT */
    app_init(&fake_app, &fake_hal, &cfg);
}

static void feed(const uint8_t *b, int n)
{
    for (int i = 0; i < n; i++) app_feed(&fake_app, 0, b[i]);
}
static void on(uint8_t n)
{
    const uint8_t m[] = {0x90, n, VEL};
    feed(m, 3);
}
static void off(uint8_t n)
{
    const uint8_t m[] = {0x80, n, 0};
    feed(m, 3);
}
static void advance(int ms)
{
    for (int i = 0; i < ms; i++) {
        fake_now++;
        app_tick(&fake_app);
    }
}

/* Compare port-1 output (the first OUT) against expectation, then clear all. */
#define EXPECT_OUT(...)                                                          \
    do {                                                                         \
        const uint8_t _exp[] = {__VA_ARGS__};                                    \
        expect_out(_exp, (int)sizeof _exp, __LINE__);                            \
    } while (0)
#define EXPECT_NOTHING() expect_out(NULL, 0, __LINE__)

static void expect_out(const uint8_t *exp, int n, int line)
{
    g_test_checks++;
    if (fake_out_len[1] != n || (n && memcmp(fake_out[1], exp, (size_t)n) != 0)) {
        g_test_failures++;
        fprintf(stderr, "  FAIL line %d\n    expected:", line);
        for (int i = 0; i < n; i++) fprintf(stderr, " %02X", exp[i]);
        fprintf(stderr, "\n    actual:  ");
        for (int i = 0; i < fake_out_len[1]; i++) fprintf(stderr, " %02X", fake_out[1][i]);
        fprintf(stderr, "\n");
    }
    for (int p = 0; p < FAKE_PORTS; p++) fake_out_len[p] = 0;
}

#define ON(n)  0x90, n, VEL
#define OFF(n) 0x80, n, 0

/* ---- the four spec examples ------------------------------------------- */

static void test_one_key_major(void)
{
    setup();
    on(C3);
    EXPECT_NOTHING(); /* waiting for the settle window */
    advance(SETTLE);
    EXPECT_OUT(ON(C3), ON(E3), ON(G3));
    off(C3);
    EXPECT_OUT(OFF(C3), OFF(E3), OFF(G3));
}

static void test_two_keys_minor(void)
{
    setup();
    on(C3);
    advance(3);
    on(F3);
    advance(SETTLE);
    EXPECT_OUT(ON(C3), ON(Eb3), ON(G3));
}

static void test_three_keys_dom7(void)
{
    setup();
    on(C3);
    on(E3);
    on(F4);
    advance(SETTLE);
    EXPECT_OUT(ON(C3), ON(E3), ON(G3), ON(Bb3));
}

static void test_four_keys_min7(void)
{
    setup();
    on(G4); /* order of arrival doesn't matter: lowest key is the root */
    on(D5);
    on(C3);
    on(A4);
    advance(SETTLE);
    EXPECT_OUT(ON(C3), ON(Eb3), ON(G3), ON(Bb3));
}

static void test_five_keys_clamp_to_min7(void)
{
    setup();
    on(C3);
    on(E3);
    on(F3);
    on(G4);
    on(A4);
    advance(SETTLE);
    EXPECT_OUT(ON(C3), ON(Eb3), ON(G3), ON(Bb3));
}

/* ---- behaviour around the edges ---------------------------------------- */

static void test_settle_window_restarts_on_each_key(void)
{
    setup();
    on(C3);
    advance(SETTLE - 1);
    on(F3); /* arrives just inside the window: no major chord flash */
    advance(SETTLE - 1);
    EXPECT_NOTHING();
    advance(1);
    EXPECT_OUT(ON(C3), ON(Eb3), ON(G3));
}

static void test_adding_key_revoices_keeping_common_tones(void)
{
    setup();
    on(C3);
    advance(SETTLE);
    EXPECT_OUT(ON(C3), ON(E3), ON(G3));
    on(F3); /* major -> minor: only the third changes */
    advance(SETTLE);
    EXPECT_OUT(OFF(E3), ON(Eb3));
    off(F3); /* back to major */
    advance(SETTLE);
    EXPECT_OUT(OFF(Eb3), ON(E3));
}

static void test_new_root_when_lowest_changes(void)
{
    setup();
    on(E3);
    advance(SETTLE);
    EXPECT_OUT(ON(E3), 0x90, 56, VEL, ON(Bb3 + 1));
    off(E3);
    EXPECT_OUT(OFF(E3), 0x80, 56, 0, OFF(Bb3 + 1));
}

static void test_release_all_is_immediate(void)
{
    setup();
    on(C3);
    on(F3);
    advance(SETTLE);
    fake_out_len[1] = 0;
    off(F3);
    off(C3); /* last key up: silence now, not after the window */
    EXPECT_OUT(OFF(C3), OFF(Eb3), OFF(G3));
    advance(SETTLE * 2);
    EXPECT_NOTHING();
}

static void test_quick_tap_still_sounds_nothing_stuck(void)
{
    setup();
    on(C3);
    off(C3); /* released before the chord ever sounded */
    advance(SETTLE * 2);
    EXPECT_NOTHING();
}

static void test_velocity_and_channel_follow_first_key(void)
{
    setup();
    const uint8_t a[] = {0x93, C3, 77};
    feed(a, 3);
    advance(SETTLE);
    EXPECT_OUT(0x93, C3, 77, 0x93, E3, 77, 0x93, G3, 77);
    const uint8_t b[] = {0x93, C3, 0}; /* note-on velocity 0 == note-off */
    feed(b, 3);
    EXPECT_OUT(0x83, C3, 0, 0x83, E3, 0, 0x83, G3, 0);
}

static void test_top_of_range_is_clamped(void)
{
    setup();
    on(125);
    advance(SETTLE);
    EXPECT_OUT(ON(125)); /* 129 and 132 don't exist */
}

static void test_realtime_and_cc_pass_through_immediately(void)
{
    setup();
    on(C3);
    const uint8_t rt[] = {0xF8, 0xB0, 1, 64, 0xFA};
    feed(rt, sizeof rt);
    EXPECT_OUT(0xF8, 0xB0, 1, 64, 0xFA);
    advance(SETTLE);
    EXPECT_OUT(ON(C3), ON(E3), ON(G3));
}

static void test_all_notes_off_panics(void)
{
    setup();
    on(C3);
    advance(SETTLE);
    fake_out_len[1] = 0;
    const uint8_t cc[] = {0xB0, 123, 0};
    feed(cc, 3);
    EXPECT_OUT(OFF(C3), OFF(E3), OFF(G3), 0xB0, 123, 0);
}

static void test_in_channel_filter(void)
{
    fake_reset();
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.route[0].out_mask = 0x02;
    cfg.chord.in_channel = 0;
    app_init(&fake_app, &fake_hal, &cfg);

    const uint8_t other[] = {0x91, C3, VEL};
    feed(other, 3);
    EXPECT_OUT(0x91, C3, VEL); /* channel 2 is untouched */
    on(C3);
    advance(SETTLE);
    EXPECT_OUT(ON(C3), ON(E3), ON(G3));
}

static void test_fans_out_to_all_ports(void)
{
    setup();
    on(C3);
    advance(SETTLE);
    CHECK_EQ(fake_out_len[0], 0); /* the IN port never gets written */
    for (int p = 1; p < FAKE_PORTS; p++) {
        CHECK_EQ(fake_out_len[p], 9);
        CHECK(memcmp(fake_out[p], fake_out[1], 9) == 0);
    }
}

static void test_full_queue_counts_drops(void)
{
    setup();
    fake_port_room = 2; /* too small for a 3-byte message */
    const uint8_t cc[] = {0xB0, 1, 1};
    feed(cc, 3);
    CHECK_EQ(app_stats(&fake_app)->tx_dropped, 5); /* one per OUT port */
    CHECK_EQ(fake_out_len[1], 0);
}

/* ---- parts: each OUT port voices the chord its own way (M2) -------------- */

static int port_is(int port, const uint8_t *exp, int n)
{
    return fake_out_len[port] == n && memcmp(fake_out[port], exp, (size_t)n) == 0;
}

static void clear_all(void)
{
    for (int p = 0; p < FAKE_PORTS; p++) fake_out_len[p] = 0;
}

/* Port 1: bass (root an octave down, mono). Port 2: upper tones. Port 3: 1st inversion. */
static void setup_parts(void)
{
    setup();
    chord_part_t bass, upper, inv1;
    chord_default_part(&bass);
    bass.tones = CHORD_TONE_ROOT;
    bass.octave = -1;
    bass.max_voices = 1;
    chord_default_part(&upper);
    upper.tones = CHORD_TONES_ALL & (uint8_t)~CHORD_TONE_ROOT;
    chord_default_part(&inv1);
    inv1.inversion = 1;
    app_set_part(&fake_app, 1, &bass);
    app_set_part(&fake_app, 2, &upper);
    app_set_part(&fake_app, 3, &inv1);
}

static void test_parts_split_the_chord(void)
{
    setup_parts();
    on(C3);
    advance(SETTLE);
    const uint8_t bass[] = {ON(36)};
    const uint8_t upper[] = {ON(E3), ON(G3)};
    const uint8_t inv1[] = {ON(E3), ON(G3), ON(60)};
    const uint8_t full[] = {ON(C3), ON(E3), ON(G3)};
    CHECK(port_is(1, bass, 3));
    CHECK(port_is(2, upper, 6));
    CHECK(port_is(3, inv1, 9));
    CHECK(port_is(4, full, 9)); /* untouched parts keep the full chord */
    clear_all();

    /* Change to C minor (2 keys): only what changed moves, per part. */
    on(F3);
    advance(SETTLE);
    const uint8_t bass2[] = {0}; /* root unchanged: nothing */
    const uint8_t upper2[] = {OFF(E3), ON(Eb3)};
    const uint8_t inv1_2[] = {OFF(E3), ON(Eb3)};
    CHECK(port_is(1, bass2, 0));
    CHECK(port_is(2, upper2, 6));
    CHECK(port_is(3, inv1_2, 6));
    clear_all();

    off(F3);
    off(C3);
    const uint8_t bass_off[] = {OFF(36)};
    const uint8_t upper_off[] = {OFF(Eb3), OFF(G3)}; /* ascending */
    CHECK(port_is(1, bass_off, 3));
    CHECK(port_is(2, upper_off, 6));
}

static void test_changing_a_part_mid_chord(void)
{
    setup_parts();
    on(C3);
    advance(SETTLE);
    clear_all();

    /* Port 3: 1st inversion (E3 G3 C4) -> root position (C3 E3 G3). E3, G3 keep sounding. */
    chord_part_t root_pos;
    chord_default_part(&root_pos);
    app_set_part(&fake_app, 3, &root_pos);
    const uint8_t moved[] = {OFF(60), ON(C3)};
    CHECK(port_is(3, moved, 6));
    CHECK_EQ(fake_out_len[1] + fake_out_len[2] + fake_out_len[4], 0); /* others untouched */
    clear_all();

    /* Port 2 goes silent (no tones): its notes are released. */
    chord_part_t silent;
    chord_default_part(&silent);
    silent.tones = 0;
    app_set_part(&fake_app, 2, &silent);
    const uint8_t released[] = {OFF(E3), OFF(G3)};
    CHECK(port_is(2, released, 6));
    clear_all();

    /* Releasing the key turns off exactly what's left on every port. */
    off(C3);
    const uint8_t p1[] = {OFF(36)}, p3[] = {OFF(C3), OFF(E3), OFF(G3)};
    CHECK(port_is(1, p1, 3));
    CHECK(port_is(2, NULL, 0));
    CHECK(port_is(3, p3, 9));
}

static void test_part_on_its_own_channel(void)
{
    setup();
    chord_part_t bass;
    chord_default_part(&bass);
    bass.tones = CHORD_TONE_ROOT;
    bass.channel = 9; /* channel 10 */
    app_set_part(&fake_app, 1, &bass);
    on(C3);
    advance(SETTLE);
    const uint8_t exp[] = {0x99, C3, VEL};
    CHECK(port_is(1, exp, 3));
    clear_all();
    off(C3);
    const uint8_t exp_off[] = {0x89, C3, 0};
    CHECK(port_is(1, exp_off, 3));
}

void run_chord_tests(void)
{
    printf("chord\n");
    RUN_TEST(test_one_key_major);
    RUN_TEST(test_two_keys_minor);
    RUN_TEST(test_three_keys_dom7);
    RUN_TEST(test_four_keys_min7);
    RUN_TEST(test_five_keys_clamp_to_min7);
    RUN_TEST(test_settle_window_restarts_on_each_key);
    RUN_TEST(test_adding_key_revoices_keeping_common_tones);
    RUN_TEST(test_new_root_when_lowest_changes);
    RUN_TEST(test_release_all_is_immediate);
    RUN_TEST(test_quick_tap_still_sounds_nothing_stuck);
    RUN_TEST(test_velocity_and_channel_follow_first_key);
    RUN_TEST(test_top_of_range_is_clamped);
    RUN_TEST(test_realtime_and_cc_pass_through_immediately);
    RUN_TEST(test_all_notes_off_panics);
    RUN_TEST(test_in_channel_filter);
    RUN_TEST(test_fans_out_to_all_ports);
    RUN_TEST(test_full_queue_counts_drops);
    RUN_TEST(test_parts_split_the_chord);
    RUN_TEST(test_changing_a_part_mid_chord);
    RUN_TEST(test_part_on_its_own_channel);
}
