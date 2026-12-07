/*
 * Chance (M14) and per-part randomness (R7), end to end through the router with
 * the fake HAL (1 ms clock). 120 BPM: a bar is 2000 ms, a 1/4 step 500 ms, a
 * 1/16 step 125 ms.
 */
#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "test.h"

enum { C3 = 48, E3 = 52, G3 = 55 };
#define RATE_QUARTER CHORD_RATE_1_4
#define RATE_SIXTEENTH CHORD_RATE_1_16
#define MAX_EV 4096

typedef struct {
    uint32_t ms;
    uint8_t port, status, note, vel;
} ev_t;

static ev_t s_ev[MAX_EV];
static int s_n;
static uint8_t s_sounding[FAKE_PORTS][16][128];
static int s_bad; /* double note-ons / stray note-offs */

static void collect(void)
{
    for (int p = 1; p < FAKE_PORTS; p++) {
        for (int i = 0; i + 2 < fake_out_len[p]; i += 3) {
            uint8_t st = fake_out[p][i], n = fake_out[p][i + 1], v = fake_out[p][i + 2];
            if ((st & 0xF0) != 0x80 && (st & 0xF0) != 0x90) continue;
            if (s_n < MAX_EV) s_ev[s_n++] = (ev_t){fake_now, (uint8_t)p, st, n, v};
            uint8_t *snd = &s_sounding[p][st & 0x0F][n & 0x7F];
            if ((st & 0xF0) == 0x90 && v) {
                s_bad += *snd;
                *snd = 1;
            } else {
                s_bad += !*snd;
                *snd = 0;
            }
        }
        fake_out_len[p] = 0;
    }
}

static void run_to(uint32_t ms)
{
    while (fake_now < ms) {
        fake_now++;
        app_tick(&fake_app);
        collect();
    }
}

static void key(int on, uint8_t note)
{
    const uint8_t m[] = {(uint8_t)(on ? 0x90 : 0x80), note, (uint8_t)(on ? 100 : 0)};
    for (int i = 0; i < 3; i++) app_feed(&fake_app, 0, m[i]);
    collect();
}

static int sounding_total(void)
{
    int n = 0;
    for (int p = 0; p < FAKE_PORTS; p++)
        for (int c = 0; c < 16; c++)
            for (int k = 0; k < 128; k++) n += s_sounding[p][c][k];
    return n;
}

/* Ports 1-3 out, nothing else changed. */
static void setup(void)
{
    fake_reset();
    s_n = 0;
    s_bad = 0;
    memset(s_sounding, 0, sizeof s_sounding);
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.route[0].out_mask = 0x0E;
    for (int p = 1; p <= 3; p++) cfg.chord.parts[p].tones = 0; /* silent until a test sets it */
    app_init(&fake_app, &fake_hal, &cfg);
}

static chord_part_t arp(uint8_t rate)
{
    chord_part_t p;
    chord_default_part(&p);
    p.rhythm = CHORD_RHYTHM_UP;
    p.rate = rate;
    return p;
}

static void set(uint8_t port, const chord_part_t *p)
{
    app_set_part(&fake_app, port, p);
    collect();
}

static int ons(uint8_t port)
{
    int k = 0;
    for (int i = 0; i < s_n; i++)
        if (s_ev[i].port == port && (s_ev[i].status & 0xF0) == 0x90 && s_ev[i].vel) k++;
    return k;
}

/* Play C for `ms` from now, then release and let tails finish. */
static void hold_chord_for(uint32_t ms)
{
    key(1, C3);
    run_to(fake_now + ms);
    key(0, C3);
    run_to(fake_now + 50);
}

/* Bitmask of the 1/4 steps (0-3) of `bar` in which `port` started a note. */
static unsigned bar_pattern(uint8_t port, uint32_t bar, uint32_t t0)
{
    unsigned m = 0;
    for (int i = 0; i < s_n; i++) {
        if (s_ev[i].port != port || (s_ev[i].status & 0xF0) != 0x90 || !s_ev[i].vel) continue;
        uint32_t t = s_ev[i].ms - t0;
        if (t / 2000u == bar) m |= 1u << ((t % 2000u) / 500u);
    }
    return m;
}

static void test_chance_rate_and_extremes(void)
{
    setup();
    chord_part_t p = arp(RATE_SIXTEENTH);
    p.chance = 50;
    set(1, &p);
    hold_chord_for(50000); /* 400 steps */
    int n = ons(1);
    CHECK(n > 160 && n < 240);
    CHECK_EQ(s_bad, 0);
    CHECK_EQ(sounding_total(), 0);

    setup();
    p.chance = 0;
    set(1, &p);
    hold_chord_for(5000);
    CHECK_EQ(ons(1), 0);

    setup();
    p.chance = 100;
    set(1, &p);
    hold_chord_for(5000);
    CHECK_EQ(ons(1), 40); /* every step: 5 s / 125 ms */
}

/* Transport rolling from bar 0, 1/4 steps: 4 steps a bar. */
static void start_transport(void)
{
    app_locate(&fake_app, 0, 0, true);
    app_tick(&fake_app);
}

static void test_a_b_and_first(void)
{
    setup();
    chord_part_t p = arp(RATE_QUARTER);
    p.cond = CHORD_COND_AB + 0; /* 1:2 */
    set(1, &p);
    start_transport();
    uint32_t t0 = fake_now;
    key(1, C3);
    run_to(t0 + 8000); /* 4 bars */
    CHECK_EQ(bar_pattern(1, 0, t0), 0xF);
    CHECK_EQ(bar_pattern(1, 1, t0), 0);
    CHECK_EQ(bar_pattern(1, 2, t0), 0xF);
    CHECK_EQ(bar_pattern(1, 3, t0), 0);
    uint8_t a, b;
    CHECK(chord_cond_ab(CHORD_COND_AB + 4, &a, &b) && a == 3 && b == 3);
    CHECK(chord_cond_ab(CHORD_NUM_CONDS - 1, &a, &b) && a == 8 && b == 8);
    CHECK(!chord_cond_ab(CHORD_COND_FILL, &a, &b));

    setup();
    p.cond = CHORD_COND_FIRST;
    set(1, &p);
    p.cond = CHORD_COND_NOT_FIRST;
    set(2, &p);
    start_transport();
    t0 = fake_now;
    key(1, C3);
    run_to(t0 + 6000);
    CHECK_EQ(bar_pattern(1, 0, t0), 0xF);
    CHECK_EQ(bar_pattern(1, 1, t0) | bar_pattern(1, 2, t0), 0);
    CHECK_EQ(bar_pattern(2, 0, t0), 0);
    CHECK_EQ(bar_pattern(2, 1, t0), 0xF);
}

static void test_fill(void)
{
    setup();
    chord_part_t p = arp(RATE_SIXTEENTH);
    p.cond = CHORD_COND_FILL;
    set(1, &p);
    p.cond = CHORD_COND_NOT_FILL;
    set(2, &p);
    key(1, C3);
    run_to(fake_now + 1000);
    CHECK_EQ(ons(1), 0);
    int before = ons(2);
    CHECK(before >= 7);
    app_set_fill(&fake_app, true);
    run_to(fake_now + 1000);
    CHECK(ons(1) >= 7);
    CHECK(ons(2) <= before + 1); /* at most the step in flight */
    key(0, C3);
    run_to(fake_now + 200);
    CHECK_EQ(sounding_total(), 0);
}

/* Part 2 answers exactly when part 1 stays quiet (Not nei), step by step. */
static void test_neighbour_call_and_response(void)
{
    setup();
    chord_part_t p = arp(RATE_SIXTEENTH);
    p.chance = 50;
    set(1, &p);
    chord_part_t q = arp(RATE_SIXTEENTH);
    q.cond = CHORD_COND_NOT_NEI;
    q.neighbor = 1;
    set(2, &q);
    key(1, C3);
    run_to(fake_now + 10000); /* 80 steps */
    /* who played each step (steps are 125 ms apart from the first note) */
    uint8_t who[100] = {0};
    uint32_t t0 = 0;
    bool have_t0 = false;
    for (int i = 0; i < s_n; i++) {
        if ((s_ev[i].status & 0xF0) != 0x90 || !s_ev[i].vel) continue;
        if (!have_t0) {
            t0 = s_ev[i].ms;
            have_t0 = true;
        }
        uint32_t step = (s_ev[i].ms - t0 + 62u) / 125u;
        if (step < 100) who[step] |= (uint8_t)(1u << (s_ev[i].port - 1));
    }
    int steps = 0, xor_ok = 0;
    for (int k = 0; k < 78; k++) {
        steps++;
        if (who[k] == 1 || who[k] == 2) xor_ok++; /* exactly one of the two */
    }
    CHECK(steps > 70);
    CHECK_EQ(xor_ok, steps);
    CHECK(ons(1) > 20 && ons(2) > 20);
}

/* Lock 1 bar: the random choices repeat every bar. Seeds differ, and a seed repeats. */
static void test_lock_and_seed(void)
{
    unsigned bars[2][4];
    for (int run = 0; run < 2; run++) {
        setup();
        chord_part_t p = arp(RATE_QUARTER);
        p.chance = 50;
        p.lock = 1;
        p.seed = (uint8_t)(run * 7);
        set(1, &p);
        start_transport();
        uint32_t t0 = fake_now;
        key(1, C3);
        run_to(t0 + 8000);
        for (uint32_t b = 0; b < 4; b++) bars[run][b] = bar_pattern(1, b, t0);
        CHECK_EQ(bars[run][1], bars[run][0]);
        CHECK_EQ(bars[run][2], bars[run][0]);
        CHECK_EQ(bars[run][3], bars[run][0]);
    }
    /* Unlocked, a fixed seed is still reproducible run to run */
    uint8_t first[64];
    for (int run = 0; run < 2; run++) {
        setup();
        chord_part_t p = arp(RATE_SIXTEENTH);
        p.rhythm = CHORD_RHYTHM_RANDOM;
        p.seed = 42;
        set(1, &p);
        hold_chord_for(4000);
        int k = 0;
        for (int i = 0; i < s_n && k < 32; i++)
            if ((s_ev[i].status & 0xF0) == 0x90 && s_ev[i].vel) {
                if (run == 0) first[k] = s_ev[i].note;
                else CHECK_EQ(s_ev[i].note, first[k]);
                k++;
            }
        CHECK_EQ(k, 32);
    }
}

/* R7: another part's chance doesn't change this part's random choices. */
static void test_streams_are_independent(void)
{
    uint8_t seq[2][40];
    for (int run = 0; run < 2; run++) {
        setup();
        chord_part_t p = arp(RATE_SIXTEENTH);
        p.rhythm = CHORD_RHYTHM_RANDOM;
        p.humanize = 50;
        set(1, &p);
        chord_part_t q = arp(RATE_SIXTEENTH);
        q.chance = run ? 30 : 100;
        q.ratchet = run ? 50 : 0;
        set(2, &q);
        hold_chord_for(5000);
        int k = 0;
        for (int i = 0; i < s_n && k < 40; i++)
            if (s_ev[i].port == 1 && (s_ev[i].status & 0xF0) == 0x90 && s_ev[i].vel) seq[run][k++] = s_ev[i].note;
        CHECK_EQ(k, 40);
    }
    CHECK(memcmp(seq[0], seq[1], sizeof seq[0]) == 0);
}

static void test_ratchet(void)
{
    setup();
    chord_part_t p = arp(RATE_SIXTEENTH);
    p.ratchet = 100;
    p.ratchet_max = 2;
    set(1, &p);
    hold_chord_for(1000); /* 8 steps, each hit twice */
    CHECK_EQ(ons(1), 16);
    CHECK_EQ(s_bad, 0);
    CHECK_EQ(sounding_total(), 0);
    /* the second hit of the first step: half a step later, same note */
    int first = -1, second = -1;
    for (int i = 0; i < s_n; i++)
        if ((s_ev[i].status & 0xF0) == 0x90 && s_ev[i].vel) {
            if (first < 0) first = i;
            else if (second < 0) second = i;
        }
    CHECK(first >= 0 && second >= 0);
    if (first >= 0 && second >= 0) {
        CHECK_EQ(s_ev[second].note, s_ev[first].note);
        uint32_t gap = s_ev[second].ms - s_ev[first].ms;
        CHECK(gap >= 61 && gap <= 65); /* half of 125 ms, give or take tick rounding */
    }

    /* Released mid-ratchet: nothing more plays, nothing hangs */
    setup();
    p.ratchet_max = 4;
    set(1, &p);
    key(1, C3);
    run_to(fake_now + 40);
    key(0, C3);
    int after = ons(1);
    run_to(fake_now + 500);
    CHECK_EQ(ons(1), after);
    CHECK_EQ(sounding_total(), 0);
}

static void test_random_octave_and_note_stay_harmonic(void)
{
    setup();
    chord_part_t p = arp(RATE_SIXTEENTH);
    p.rand_oct = 100;
    p.rand_note = 50;
    set(1, &p);
    hold_chord_for(5000);
    int n = 0, off_octave = 0, bad_pc = 0;
    for (int i = 0; i < s_n; i++) {
        if ((s_ev[i].status & 0xF0) != 0x90 || !s_ev[i].vel) continue;
        n++;
        uint8_t note = s_ev[i].note;
        if (note < C3 || note > G3) off_octave++;
        uint8_t pc = note % 12;
        if (pc != 0 && pc != 4 && pc != 7) bad_pc++;
    }
    CHECK(n == 40);
    CHECK_EQ(off_octave, n); /* every note jumped out of C3..G3 */
    CHECK_EQ(bad_pc, 0);     /* ...and stayed a C major tone */
    CHECK_EQ(s_bad, 0);
}

/* Hold: one roll per chord; a refresh (part edit) doesn't re-roll. */
static void test_hold_chance_per_chord(void)
{
    setup();
    chord_part_t p;
    chord_default_part(&p);
    p.chance = 50;
    set(1, &p);
    int played = 0;
    for (int i = 0; i < 200; i++) {
        int before = ons(1);
        key(1, C3);
        run_to(fake_now + 30);
        bool on = ons(1) > before;
        played += on;
        if (i == 0 || i == 1) {
            /* change the octave mid-chord: plays (moved) iff it played */
            p.octave = (int8_t)(i == 0 ? 1 : 0);
            set(1, &p);
            CHECK_EQ(sounding_total() > 0, on);
        }
        key(0, C3);
        run_to(fake_now + 10);
    }
    CHECK(played > 70 && played < 130);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

static void test_ensemble_and_echo_members(void)
{
    setup();
    chord_part_t m;
    chord_default_part(&m);
    m.rhythm = CHORD_RHYTHM_ENSEMBLE;
    set(1, &m);
    m.chance = 0; /* port 2 sits every step out */
    set(2, &m);
    chord_part_t echo;
    chord_default_part(&echo);
    echo.rhythm = CHORD_RHYTHM_ECHO;
    echo.follow = 1;
    echo.chance = 0;
    set(3, &echo);
    hold_chord_for(3000);
    CHECK(ons(1) > 8);
    CHECK_EQ(ons(2), 0);
    CHECK_EQ(ons(3), 0);
    CHECK_EQ(sounding_total(), 0);
}

/* Everything random at once, many chords: nothing ever hangs. */
static void test_soak(void)
{
    setup();
    static const uint8_t rhythms[3] = {CHORD_RHYTHM_RANDOM, CHORD_RHYTHM_CHORD, CHORD_RHYTHM_ENSEMBLE};
    for (uint8_t port = 1; port <= 3; port++) {
        chord_part_t p = arp(RATE_SIXTEENTH);
        p.rhythm = rhythms[port - 1];
        p.chance = 60;
        p.cond = port == 2 ? CHORD_COND_NOT_PRE : CHORD_COND_AB + 1;
        p.rand_oct = 30;
        p.rand_note = 30;
        p.ratchet = 40;
        p.ratchet_max = 4;
        p.humanize = 40;
        p.strum_ms = 10;
        p.lock = port == 3 ? 2 : 0;
        set(port, &p);
    }
    start_transport();
    static const uint8_t chords[][2] = {{C3, 0}, {50, 53}, {55, 0}, {57, 60}};
    for (int i = 0; i < 40; i++) {
        const uint8_t *c = chords[i % 4];
        key(1, c[0]);
        if (c[1]) key(1, c[1]);
        run_to(fake_now + 137 + (uint32_t)(i * 53) % 400);
        if (i % 7 == 3) app_set_fill(&fake_app, i % 2);
        key(0, c[0]);
        if (c[1]) key(0, c[1]);
        run_to(fake_now + (uint32_t)(i % 3) * 20);
    }
    run_to(fake_now + 500);
    CHECK_EQ(s_bad, 0);
    CHECK_EQ(sounding_total(), 0);
    CHECK(s_n > 100);
}

void run_chance_tests(void)
{
    printf("chance\n");
    RUN_TEST(test_chance_rate_and_extremes);
    RUN_TEST(test_a_b_and_first);
    RUN_TEST(test_fill);
    RUN_TEST(test_neighbour_call_and_response);
    RUN_TEST(test_lock_and_seed);
    RUN_TEST(test_streams_are_independent);
    RUN_TEST(test_ratchet);
    RUN_TEST(test_random_octave_and_note_stay_harmonic);
    RUN_TEST(test_hold_chance_per_chord);
    RUN_TEST(test_ensemble_and_echo_members);
    RUN_TEST(test_soak);
}
