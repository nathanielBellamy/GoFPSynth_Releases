/*
 * Feel (M7): strum on held chords, velocity curves, humanize. End to end
 * through the router, fake HAL with a 1 ms clock, port 1.
 */
#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "test.h"

enum { C3 = 48, E3 = 52, F3 = 53, G3 = 55 };

typedef struct {
    uint32_t ms;
    uint8_t status, note, vel;
} ev_t;

static ev_t s_ev[4096];
static int s_n;
static uint8_t s_sounding[16][128];
static int s_bad;

static void collect(void)
{
    for (int i = 0; i + 2 < fake_out_len[1]; i += 3) {
        uint8_t st = fake_out[1][i], n = fake_out[1][i + 1], v = fake_out[1][i + 2];
        if (s_n < 4096) s_ev[s_n++] = (ev_t){fake_now, st, n, v};
        uint8_t *snd = &s_sounding[st & 0x0F][n & 0x7F];
        if ((st & 0xF0) == 0x90 && v) {
            s_bad += *snd;
            *snd = 1;
        } else if ((st & 0xF0) == 0x80 || (st & 0xF0) == 0x90) {
            s_bad += !*snd;
            *snd = 0;
        }
    }
    for (int p = 0; p < FAKE_PORTS; p++) fake_out_len[p] = 0;
}

static void run_to(uint32_t ms)
{
    while (fake_now < ms) {
        fake_now++;
        app_tick(&fake_app);
        collect();
    }
}

static void key(int on, uint8_t note, uint8_t vel)
{
    const uint8_t m[] = {(uint8_t)(on ? 0x90 : 0x80), note, (uint8_t)(on ? vel : 0)};
    for (int i = 0; i < 3; i++) app_feed(&fake_app, 0, m[i]);
    collect();
}

static int balanced(void)
{
    if (s_bad) return 0;
    for (int ch = 0; ch < 16; ch++)
        for (int n = 0; n < 128; n++)
            if (s_sounding[ch][n]) return 0;
    return 1;
}

static chord_part_t setup_part(void)
{
    fake_reset();
    s_n = 0;
    s_bad = 0;
    memset(s_sounding, 0, sizeof s_sounding);
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.route[0].out_mask = 0x02;
    app_init(&fake_app, &fake_hal, &cfg);
    chord_part_t part;
    chord_default_part(&part);
    return part;
}

static void test_strum_on_hold(void)
{
    chord_part_t part = setup_part();
    part.strum_ms = 10;
    app_set_part(&fake_app, 1, &part);
    key(1, C3, 100);
    run_to(60);
    CHECK_EQ(s_n, 3);
    CHECK(s_ev[0].note == C3 && s_ev[0].ms == 15); /* low to high, 10 ms apart */
    CHECK(s_ev[1].note == E3 && s_ev[1].ms == 25);
    CHECK(s_ev[2].note == G3 && s_ev[2].ms == 35);

    /* C -> Cm while held: only the changed note is (re)strummed */
    key(1, F3, 100);
    run_to(100);
    CHECK_EQ(s_n, 5);
    CHECK(s_ev[3].status == 0x80 && s_ev[3].note == E3);
    CHECK(s_ev[4].note == 51);

    /* Release in the middle of a strum: the unplayed notes simply never sound */
    key(0, F3, 0);
    key(0, C3, 0);
    part.strum_ms = 50;
    app_set_part(&fake_app, 1, &part);
    key(1, C3, 100);
    run_to(fake_now + 40); /* C3 played, E3 and G3 still waiting */
    key(0, C3, 0);
    run_to(fake_now + 200);
    CHECK(balanced());
}

static uint8_t first_velocity(uint8_t curve, uint8_t in)
{
    chord_part_t part = setup_part();
    part.vel_curve = curve;
    app_set_part(&fake_app, 1, &part);
    key(1, C3, in);
    run_to(20);
    uint8_t v = s_n ? s_ev[0].vel : 0;
    key(0, C3, 0);
    return v;
}

static void test_velocity_curves(void)
{
    CHECK_EQ(first_velocity(CHORD_VEL_AS_PLAYED, 40), 40);
    CHECK_EQ(first_velocity(CHORD_VEL_SOFT, 40), 53);   /* quiet notes lifted */
    CHECK_EQ(first_velocity(CHORD_VEL_HARD, 40), 12);   /* ... or pushed down */
    CHECK_EQ(first_velocity(CHORD_VEL_SOFT, 127), 127); /* ends stay put */
    CHECK_EQ(first_velocity(CHORD_VEL_HARD, 127), 127);
    CHECK_EQ(first_velocity(CHORD_VEL_FIXED_96, 20), 96);
}

/* Humanize 100%: every note a little late (0-20 ms) and +-12 velocity; nothing early,
 * nothing stuck, and not all the same. */
static void test_humanize(void)
{
    chord_part_t part = setup_part();
    part.rhythm = CHORD_RHYTHM_UP; /* steps every 125 ms from 15 ms */
    part.humanize = 100;
    app_set_part(&fake_app, 1, &part);
    key(1, C3, 100);
    run_to(15 + 125 * 40);
    int ons = 0, late_min = 1000, late_max = -1, vmin = 200, vmax = -1;
    for (int i = 0; i < s_n; i++) {
        if ((s_ev[i].status & 0xF0) != 0x90) continue;
        int late = (int)((s_ev[i].ms - 15) % 125); /* ms after its step */
        late_min = late < late_min ? late : late_min;
        late_max = late > late_max ? late : late_max;
        vmin = s_ev[i].vel < vmin ? s_ev[i].vel : vmin;
        vmax = s_ev[i].vel > vmax ? s_ev[i].vel : vmax;
        ons++;
    }
    CHECK(ons >= 39);
    CHECK(late_min >= 0 && late_max <= 20);  /* never early, at most 20 ms late */
    CHECK(late_max - late_min >= 5);          /* and actually varied */
    CHECK(vmin >= 100 - 12 && vmax <= 100 + 12);
    CHECK(vmax - vmin >= 4);
    key(0, C3, 0);
    run_to(fake_now + 200);
    CHECK(balanced());
}

/* Strum + humanize + rhythm changes + chord changes: nothing sticks. */
static void test_soak(void)
{
    chord_part_t part = setup_part();
    uint32_t rng = 99;
    uint8_t down[4] = {0};
    for (int i = 0; i < 2000; i++) {
        rng = rng * 1103515245u + 12345u;
        uint32_t r = rng >> 16;
        if (r % 7 == 0) {
            part.rhythm = (uint8_t)(r % CHORD_NUM_RHYTHMS);
            part.strum_ms = (uint8_t)(r % 60);
            part.humanize = (uint8_t)(r % 101);
            part.vel_curve = (uint8_t)(r % CHORD_NUM_VEL_CURVES);
            part.gate = (uint8_t)(10 + r % 91);
            part.swing = (uint8_t)(50 + r % 26);
            part.strum_dir = (uint8_t)(r % CHORD_NUM_STRUM_DIRS);
            part.vel_top = (int8_t)((int)(r % 21) - 10);
            fake_app.cfg.chord.latch = (uint8_t)((r >> 3) & 1u);
            app_set_part(&fake_app, 1, &part);
            collect();
        } else {
            int k = (int)(r % 4);
            key(!down[k], (uint8_t)(C3 + k * 3), (uint8_t)(1 + r % 127));
            down[k] = !down[k];
        }
        run_to(fake_now + (r % 70));
    }
    for (int k = 0; k < 4; k++)
        if (down[k]) key(0, (uint8_t)(C3 + k * 3), 0);
    fake_app.cfg.chord.latch = 0; /* a latched chord ends when latch goes off */
    run_to(fake_now + 500);
    CHECK(s_n > 300);
    CHECK(balanced());
}

static void test_strum_directions(void)
{
    chord_part_t part = setup_part();
    part.strum_ms = 10;
    part.strum_dir = CHORD_STRUM_DOWN;
    app_set_part(&fake_app, 1, &part);
    key(1, C3, 100);
    run_to(60);
    CHECK(s_ev[0].note == G3 && s_ev[1].note == E3 && s_ev[2].note == C3); /* high to low */
    key(0, C3, 0);

    part.strum_dir = CHORD_STRUM_ALTERNATE;
    part.rhythm = CHORD_RHYTHM_CHORD; /* a strummed chord every 1/16 */
    app_set_part(&fake_app, 1, &part);
    s_n = 0;
    key(1, C3, 100);
    run_to(fake_now + 300); /* 3 steps (15, 140, 265 ms): up, down, up */
    uint8_t first[3];
    int k = 0;
    for (int i = 0; i < s_n && k < 3; i++) {
        if ((s_ev[i].status & 0xF0) == 0x90 && (i == 0 || s_ev[i].ms - s_ev[i - 1].ms > 50)) first[k++] = s_ev[i].note;
    }
    CHECK_EQ(k, 3);
    CHECK(first[0] == C3 && first[1] == G3 && first[2] == C3);
    key(0, C3, 0);
    run_to(fake_now + 200);
    CHECK(balanced());
}

static void test_voice_velocity_offsets(void)
{
    chord_part_t part = setup_part();
    part.vel_bass = 10;
    part.vel_inner = -20;
    part.vel_top = 15;
    app_set_part(&fake_app, 1, &part);
    key(1, C3, 100);
    run_to(30);
    CHECK_EQ(s_n, 3);
    CHECK(s_ev[0].note == C3 && s_ev[0].vel == 110); /* bass */
    CHECK(s_ev[1].note == E3 && s_ev[1].vel == 80);  /* inner */
    CHECK(s_ev[2].note == G3 && s_ev[2].vel == 115); /* top */
    key(0, C3, 0);

    /* Arps take the offset of the voice each note belongs to */
    part.rhythm = CHORD_RHYTHM_UP;
    app_set_part(&fake_app, 1, &part);
    s_n = 0;
    key(1, C3, 100);
    run_to(fake_now + 380);
    uint8_t vels[3];
    int k = 0;
    for (int i = 0; i < s_n && k < 3; i++)
        if ((s_ev[i].status & 0xF0) == 0x90) vels[k++] = s_ev[i].vel;
    CHECK(k == 3 && vels[0] == 110 && vels[1] == 80 && vels[2] == 115);
    key(0, C3, 0);
    CHECK(balanced());
}

/* Swing 66: every second 1/16 lands (66-50)% x 2 x 125 ms = 40 ms late. */
static void test_swing(void)
{
    chord_part_t part = setup_part();
    part.rhythm = CHORD_RHYTHM_UP;
    part.swing = 66;
    app_set_part(&fake_app, 1, &part);
    app_locate(&fake_app, 0, 0, true); /* on the grid, so even/odd steps are the grid's */
    key(1, C3, 100);
    run_to(1010);
    uint32_t t[16];
    int k = 0;
    for (int i = 0; i < s_n && k < 16; i++)
        if ((s_ev[i].status & 0xF0) == 0x90) t[k++] = s_ev[i].ms;
    CHECK(k >= 8);
    for (int i = 1; i < k; i++) {
        uint32_t grid = (uint32_t)i * 125u;   /* steps 1, 2, ... on the 1/16 grid */
        uint32_t want = grid + (i % 2 ? 40u : 0u);
        CHECK(t[i] + 1 >= want && t[i] <= want + 1);
    }
    key(0, C3, 0);
    run_to(fake_now + 200);
    CHECK(balanced());
}

static void test_random_arp(void)
{
    chord_part_t part = setup_part();
    part.rhythm = CHORD_RHYTHM_RANDOM;
    part.span = 2;
    app_set_part(&fake_app, 1, &part);
    key(1, C3, 100);
    run_to(15 + 125 * 30);
    int seen[128] = {0}, ons = 0, repeats = 0;
    uint8_t prev = 0;
    for (int i = 0; i < s_n; i++) {
        if ((s_ev[i].status & 0xF0) != 0x90) continue;
        uint8_t n = s_ev[i].note;
        CHECK(n == C3 || n == E3 || n == G3 || n == C3 + 12 || n == E3 + 12 || n == G3 + 12);
        seen[n] = 1;
        repeats += n == prev;
        prev = n;
        ons++;
    }
    int distinct = 0;
    for (int n = 0; n < 128; n++) distinct += seen[n];
    CHECK(ons >= 30);
    CHECK(distinct == 6);    /* every note of the 2-octave pattern turns up */
    CHECK(repeats < ons / 2); /* and it isn't stuck */
    key(0, C3, 0);
    CHECK(balanced());
}

static void test_latch(void)
{
    chord_part_t part = setup_part();
    (void)part;
    fake_app.cfg.chord.latch = 1;
    key(1, C3, 100);
    run_to(30);
    key(0, C3, 0);
    run_to(500);
    CHECK_EQ(s_n, 3); /* released, but the chord keeps playing */
    CHECK(s_sounding[0][C3] && s_sounding[0][E3] && s_sounding[0][G3]);

    key(1, 50, 100); /* a new press replaces it: D major */
    run_to(560);
    CHECK(!s_sounding[0][C3] && s_sounding[0][50] && s_sounding[0][54] && s_sounding[0][57]);
    key(0, 50, 0);

    /* Quick tap (released before the chord even settled): still latches */
    key(1, F3, 100);
    run_to(fake_now + 3);
    key(0, F3, 0);
    run_to(fake_now + 50);
    CHECK(s_sounding[0][F3] && s_sounding[0][57] && s_sounding[0][60]);

    /* Transport stop releases a latched chord while keeping HOLD armed for the next press */
    app_set_playing(&fake_app, true);
    run_to(fake_now + 5);
    key(1, C3, 100);
    run_to(fake_now + 30);
    key(0, C3, 0);
    run_to(fake_now + 50);
    CHECK(s_sounding[0][C3] && s_sounding[0][E3] && s_sounding[0][G3]);
    app_set_playing(&fake_app, false);
    run_to(fake_now + 5);
    CHECK(balanced());
    CHECK_EQ(fake_app.cfg.chord.latch, 1); /* HOLD still enabled */
    key(1, F3, 100);
    run_to(fake_now + 30);
    key(0, F3, 0);
    run_to(fake_now + 50);
    CHECK(s_sounding[0][F3] && s_sounding[0][57] && s_sounding[0][60]);

    /* Latch off with no keys down: the chord stops */
    fake_app.cfg.chord.latch = 0;
    run_to(fake_now + 5);
    CHECK(balanced());
}

static void test_tap_tempo(void)
{
    setup_part();
    app_tap_tempo(&fake_app);
    for (int i = 0; i < 4; i++) {
        run_to(fake_now + 400); /* taps 400 ms apart: 150 BPM */
        app_tap_tempo(&fake_app);
    }
    CHECK_EQ(app_transport(&fake_app)->us_per_quarter, 400000);
    CHECK_EQ(fake_app.cfg.tempo_us_per_quarter, 400000);
    run_to(fake_now + 3000); /* a long pause, then a new count-in at 100 BPM */
    app_tap_tempo(&fake_app);
    run_to(fake_now + 600);
    app_tap_tempo(&fake_app);
    CHECK_EQ(app_transport(&fake_app)->us_per_quarter, 600000);
}

static void test_memory_save_restore(void)
{
    setup_part();
    fake_app.cfg.chord.mode = CHORD_MODE_MEMORY;
    key(1, C3, 100);
    key(1, G3, 100);
    run_to(30);
    key(0, C3, 0);
    key(0, G3, 0);
    chord_shape_t saved = *app_memory(&fake_app);
    CHECK(saved.count == 2 && saved.intervals[1] == 7);

    setup_part(); /* a fresh instance (e.g. the project reloaded) */
    fake_app.cfg.chord.mode = CHORD_MODE_MEMORY;
    app_set_memory(&fake_app, &saved);
    s_n = 0;
    key(1, 50, 100);
    run_to(fake_now + 30);
    CHECK(s_n == 2 && s_ev[0].note == 50 && s_ev[1].note == 57); /* D + its fifth */
    key(0, 50, 0);
}

void run_feel_tests(void)
{
    printf("feel\n");
    RUN_TEST(test_strum_on_hold);
    RUN_TEST(test_velocity_curves);
    RUN_TEST(test_humanize);
    RUN_TEST(test_strum_directions);
    RUN_TEST(test_voice_velocity_offsets);
    RUN_TEST(test_swing);
    RUN_TEST(test_random_arp);
    RUN_TEST(test_latch);
    RUN_TEST(test_tap_tempo);
    RUN_TEST(test_memory_save_restore);
    RUN_TEST(test_soak);
}
