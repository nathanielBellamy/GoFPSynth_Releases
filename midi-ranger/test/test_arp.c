/*
 * Arp / stepped-rhythm tests (M4), end to end through the router with the fake
 * HAL (1 ms clock). 120 BPM: a 1/16 step is 125 ms, 50% gate = 62.5 ms.
 */
#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "test.h"

enum { C3 = 48, E3 = 52, G3 = 55, C4 = 60, E4 = 64, G4 = 67 };

typedef struct {
    uint32_t ms;
    uint8_t status, note, vel;
} ev_t;

static ev_t s_ev[512];
static int s_n;
static uint8_t s_sounding[16][128]; /* tracked over the whole run, log or not */
static int s_bad;                   /* double note-ons / stray note-offs seen */

/* Move port-1 output into s_ev (while there's room), stamped with the current
 * time, and track what's sounding. */
static void collect(void)
{
    for (int i = 0; i + 2 < fake_out_len[1]; i += 3) {
        uint8_t st = fake_out[1][i], n = fake_out[1][i + 1], v = fake_out[1][i + 2];
        if (s_n < 512) s_ev[s_n++] = (ev_t){fake_now, st, n, v};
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

static void key(int on, uint8_t note)
{
    const uint8_t m[] = {(uint8_t)(on ? 0x90 : 0x80), note, (uint8_t)(on ? 100 : 0)};
    for (int i = 0; i < 3; i++) app_feed(&fake_app, 0, m[i]);
    collect();
}

/* Port 1 only (one part), with a rhythm. */
static chord_part_t setup_arp(uint8_t rhythm)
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
    part.rhythm = rhythm;
    app_set_part(&fake_app, 1, &part);
    collect();
    return part;
}

/* The note-ons in order */
static int ons(uint8_t *notes, uint32_t *times, int max)
{
    int k = 0;
    for (int i = 0; i < s_n && k < max; i++) {
        if ((s_ev[i].status & 0xF0) == 0x90 && s_ev[i].vel) {
            notes[k] = s_ev[i].note;
            if (times) times[k] = s_ev[i].ms;
            k++;
        }
    }
    return k;
}

/* Every note-on got exactly one note-off, and nothing is left sounding. */
static int balanced(void)
{
    if (s_bad) return 0;
    for (int ch = 0; ch < 16; ch++)
        for (int n = 0; n < 128; n++)
            if (s_sounding[ch][n]) return 0;
    return 1;
}

static int near(uint32_t got, uint32_t want) { return got + 1 >= want && got <= want + 1; }

static void test_up_steps_and_timing(void)
{
    setup_arp(CHORD_RHYTHM_UP);
    key(1, C3);
    run_to(530);
    uint8_t n[8];
    uint32_t t[8];
    int k = ons(n, t, 8);
    CHECK_EQ(k, 5);
    const uint8_t want[] = {C3, E3, G3, C3, E3};
    CHECK(memcmp(n, want, 5) == 0);
    /* first step when the chord settles (15 ms), then every 125 ms (1/16 at 120 BPM) */
    CHECK(near(t[0], 15));
    for (int i = 1; i < k; i++) CHECK(near(t[i] - t[i - 1], 125));
    /* 50% gate: each note-off ~62 ms after its note-on */
    CHECK_EQ(s_ev[1].status & 0xF0, 0x80);
    CHECK(near(s_ev[1].ms - s_ev[0].ms, 62));
    key(0, C3);
    run_to(800);
    CHECK(balanced());
}

static void test_patterns(void)
{
    struct {
        uint8_t rhythm, span;
        uint8_t want[8];
    } cases[] = {
        {CHORD_RHYTHM_DOWN, 1, {G3, E3, C3, G3, E3, C3, G3, E3}},
        {CHORD_RHYTHM_UPDOWN, 1, {C3, E3, G3, E3, C3, E3, G3, E3}},
        {CHORD_RHYTHM_UP, 2, {C3, E3, G3, C4, E4, G4, C3, E3}},
        {CHORD_RHYTHM_UPDOWN, 2, {C3, E3, G3, C4, E4, G4, E4, C4}},
    };
    for (unsigned c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        chord_part_t part = setup_arp(cases[c].rhythm);
        part.span = cases[c].span;
        app_set_part(&fake_app, 1, &part);
        key(1, C3);
        run_to(15 + 125 * 7 + 5);
        uint8_t n[8];
        CHECK_EQ(ons(n, NULL, 8), 8);
        CHECK(memcmp(n, cases[c].want, 8) == 0);
        key(0, C3);
        run_to(fake_now + 200);
        CHECK(balanced());
    }
}

static void test_chord_rhythm_with_strum(void)
{
    chord_part_t part = setup_arp(CHORD_RHYTHM_CHORD);
    part.strum_ms = 10;
    app_set_part(&fake_app, 1, &part);
    key(1, C3);
    run_to(200);
    uint8_t n[8];
    uint32_t t[8];
    CHECK_EQ(ons(n, t, 8), 6); /* two steps (15, 140 ms) x C E G */
    const uint8_t want[] = {C3, E3, G3, C3, E3, G3};
    CHECK(memcmp(n, want, 6) == 0);
    CHECK(near(t[1] - t[0], 10)); /* strummed low to high, 10 ms apart */
    CHECK(near(t[2] - t[1], 10));
    CHECK(near(t[3] - t[0], 125)); /* the chord repeats every step */
    key(0, C3);
    run_to(500);
    CHECK(balanced());

    /* span 2: the chord climbs an octave on alternate steps */
    part = setup_arp(CHORD_RHYTHM_CHORD);
    part.span = 2;
    app_set_part(&fake_app, 1, &part);
    key(1, C3);
    run_to(200);
    CHECK_EQ(ons(n, NULL, 8), 6);
    const uint8_t climb[] = {C3, E3, G3, C4, E4, G4};
    CHECK(memcmp(n, climb, 6) == 0);
}

static void test_release_stops_immediately(void)
{
    setup_arp(CHORD_RHYTHM_UP);
    key(1, C3);
    run_to(150); /* E3 sounding (step 2 at ~140 ms) */
    int before = s_n;
    key(0, C3);
    CHECK_EQ(s_n, before + 1); /* E3 off right away */
    CHECK_EQ(s_ev[before].status, 0x80);
    run_to(800);
    CHECK_EQ(s_n, before + 1); /* and nothing after */
    CHECK(balanced());
}

static void test_legato_gate(void)
{
    chord_part_t part = setup_arp(CHORD_RHYTHM_UP);
    part.gate = 100;
    app_set_part(&fake_app, 1, &part);
    key(1, C3);
    run_to(150);
    /* C3 on, then at the next step: C3 off and E3 on together (off first) */
    CHECK_EQ(s_n, 3);
    CHECK_EQ(s_ev[1].status, 0x80);
    CHECK_EQ(s_ev[1].note, C3);
    CHECK_EQ(s_ev[2].note, E3);
    CHECK_EQ(s_ev[1].ms, s_ev[2].ms);
    key(0, C3);
    CHECK(balanced());
}

static void test_locks_to_grid_while_playing(void)
{
    setup_arp(CHORD_RHYTHM_UP);
    app_locate(&fake_app, 0, 0, true); /* transport playing from tick 0 at t = 0 */
    fake_now = 50;
    key(1, C3); /* settles at 65 ms: off the grid */
    run_to(400);
    uint8_t n[4];
    uint32_t t[4];
    CHECK_EQ(ons(n, t, 4), 4);
    CHECK(near(t[0], 65));  /* first step right away */
    CHECK(near(t[1], 125)); /* then on the 1/16 grid */
    CHECK(near(t[2], 250));
    CHECK(near(t[3], 375));
    key(0, C3);
    CHECK(balanced());
}

static void test_switching_rhythm_mid_chord(void)
{
    chord_part_t part = setup_arp(CHORD_RHYTHM_HOLD);
    key(1, C3);
    run_to(50); /* held: C E G on */
    CHECK_EQ(s_n, 3);
    part.rhythm = CHORD_RHYTHM_UP;
    app_set_part(&fake_app, 1, &part); /* held notes off, arp starts with C3 */
    collect();
    CHECK_EQ(s_n, 3 + 3 + 1);
    CHECK_EQ(s_ev[6].note, C3);
    run_to(300);
    part.rhythm = CHORD_RHYTHM_HOLD;
    app_set_part(&fake_app, 1, &part); /* arp note off, chord held again */
    collect();
    run_to(400);
    key(0, C3);
    CHECK(balanced());
}

/* Pseudo-random presses, releases, rhythm changes and transport jumps; nothing may stick. */
static void test_no_stuck_notes_soak(void)
{
    chord_part_t part = setup_arp(CHORD_RHYTHM_UP);
    uint32_t rng = 12345;
    uint8_t down[4] = {0};
    for (int i = 0; i < 2000; i++) {
        rng = rng * 1103515245u + 12345u;
        uint32_t r = rng >> 16;
        int k = (int)(r % 4);
        if (r % 11 == 0) {
            app_locate(&fake_app, (r * 7u) % 20000u, (uint16_t)r, (r & 1u) != 0); /* host jumps / loops / stops */
        } else if (r % 7 == 0) {
            part.rhythm = (uint8_t)(r % CHORD_NUM_RHYTHMS);
            part.rate = (uint8_t)(r % CHORD_NUM_RATES);
            part.gate = (uint8_t)(10 + r % 91);
            part.span = (uint8_t)(1 + r % 3);
            part.strum_ms = (uint8_t)(r % 30);
            part.harmony = (uint8_t)(1 + (r >> 3) % CHORD_MAX_VOICES);
            part.harmony_mode = (uint8_t)((r >> 5) % CHORD_NUM_HARMONY_MODES);
            part.rand_note = (uint8_t)(((r >> 6) % 5) * 25);
            app_set_part(&fake_app, 1, &part);
            collect();
        } else {
            key(!down[k], (uint8_t)(C3 + k * 2));
            down[k] = !down[k];
        }
        run_to(fake_now + (r % 90));
    }
    for (int k = 0; k < 4; k++)
        if (down[k]) key(0, (uint8_t)(C3 + k * 2));
    run_to(fake_now + 500);
    CHECK(s_n > 300); /* it actually did something */
    CHECK(balanced());
}

static void test_next_due_tracks_steps(void)
{
    setup_arp(CHORD_RHYTHM_UP);
    key(1, C3);
    run_to(20); /* first step played at 15 ms */
    uint32_t due;
    CHECK(app_next_due(&fake_app, &due));
    CHECK(due > 77000 && due <= 78000); /* the gate end, ~77.1 ms */
    run_to(80);
    CHECK(app_next_due(&fake_app, &due));
    CHECK(due > 139000 && due <= 140000); /* the next step, ~139.6 ms */
}

/* As played: the arp follows the order the keys went down (Fingered mode keeps them). */
static void test_as_played(void)
{
    fake_reset();
    s_n = 0;
    s_bad = 0;
    memset(s_sounding, 0, sizeof s_sounding);
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.route[0].out_mask = 0x02;
    cfg.chord.mode = CHORD_MODE_FINGERED;
    app_init(&fake_app, &fake_hal, &cfg);
    chord_part_t part;
    chord_default_part(&part);
    part.rhythm = CHORD_RHYTHM_PLAYED;
    app_set_part(&fake_app, 1, &part);
    collect();
    key(1, G3); /* G, then C, then E: a C major chord, played in that order */
    key(1, C3);
    key(1, E3);
    run_to(15 + 125 * 5 + 5);
    uint8_t n[8];
    CHECK_EQ(ons(n, NULL, 8), 6);
    const uint8_t want[] = {G3, C3, E3, G3, C3, E3};
    CHECK(memcmp(n, want, 6) == 0);
    key(0, G3);
    key(0, C3);
    key(0, E3);
    CHECK(balanced());
}

/* Group note-ons within 20 ms of each other into steps (sorted ascending within each step). */
static int group_steps(uint8_t steps[][CHORD_MAX_VOICES], uint8_t counts[], int max_steps)
{
    int ns = 0;
    uint32_t last_ms = 0;
    for (int i = 0; i < s_n; i++) {
        if ((s_ev[i].status & 0xF0) != 0x90 || !s_ev[i].vel) continue;
        if (ns == 0 || s_ev[i].ms - last_ms > 20) {
            if (ns >= max_steps) break;
            counts[ns] = 0;
            ns++;
        }
        last_ms = s_ev[i].ms;
        if (counts[ns - 1] < CHORD_MAX_VOICES) {
            uint8_t c = counts[ns - 1]++;
            steps[ns - 1][c] = s_ev[i].note;
            for (uint8_t j = c; j > 0 && steps[ns - 1][j - 1] > steps[ns - 1][j]; j--) {
                uint8_t t = steps[ns - 1][j - 1];
                steps[ns - 1][j - 1] = steps[ns - 1][j];
                steps[ns - 1][j] = t;
            }
        }
    }
    return ns;
}

static void test_harmony_up_down_updown(void)
{
    /* UP, Harmony 2, Span 1 on C major: C+E, E+G, G+C', C+E */
    chord_part_t part = setup_arp(CHORD_RHYTHM_UP);
    part.harmony = 2;
    app_set_part(&fake_app, 1, &part);
    key(1, C3);
    run_to(15 + 125 * 3 + 5);
    uint8_t st[8][CHORD_MAX_VOICES], cnt[8];
    CHECK_EQ(group_steps(st, cnt, 8), 4);
    const uint8_t up_want[4][2] = {{C3, E3}, {E3, G3}, {G3, C4}, {C3, E3}};
    for (int i = 0; i < 4; i++) {
        CHECK_EQ(cnt[i], 2);
        CHECK(memcmp(st[i], up_want[i], 2) == 0);
    }
    key(0, C3);
    run_to(fake_now + 200);
    CHECK(balanced());

    /* DOWN, Harmony 2, Span 1: G+C', E+G, C+E, G+C' (top moves to bottom) */
    part = setup_arp(CHORD_RHYTHM_DOWN);
    part.harmony = 2;
    app_set_part(&fake_app, 1, &part);
    key(1, C3);
    run_to(15 + 125 * 3 + 5);
    CHECK_EQ(group_steps(st, cnt, 8), 4);
    const uint8_t dn_want[4][2] = {{G3, C4}, {E3, G3}, {C3, E3}, {G3, C4}};
    for (int i = 0; i < 4; i++) {
        CHECK_EQ(cnt[i], 2);
        CHECK(memcmp(st[i], dn_want[i], 2) == 0);
    }
    key(0, C3);
    run_to(fake_now + 200);
    CHECK(balanced());

    /* UP-DOWN, Harmony 2, Span 1: C+E, E+G, G+C', E+G, C+E */
    part = setup_arp(CHORD_RHYTHM_UPDOWN);
    part.harmony = 2;
    app_set_part(&fake_app, 1, &part);
    key(1, C3);
    run_to(15 + 125 * 4 + 5);
    CHECK_EQ(group_steps(st, cnt, 8), 5);
    const uint8_t ud_want[5][2] = {{C3, E3}, {E3, G3}, {G3, C4}, {E3, G3}, {C3, E3}};
    for (int i = 0; i < 5; i++) {
        CHECK_EQ(cnt[i], 2);
        CHECK(memcmp(st[i], ud_want[i], 2) == 0);
    }
    key(0, C3);
    run_to(fake_now + 200);
    CHECK(balanced());

    /* UP, Harmony 2, Span 2: climbs across two octaves cleanly */
    part = setup_arp(CHORD_RHYTHM_UP);
    part.harmony = 2;
    part.span = 2;
    app_set_part(&fake_app, 1, &part);
    key(1, C3);
    run_to(15 + 125 * 5 + 5);
    CHECK_EQ(group_steps(st, cnt, 8), 6);
    const uint8_t sp2_want[6][2] = {{C3, E3}, {E3, G3}, {G3, C4}, {C4, E4}, {E4, G4}, {G4, 72}};
    for (int i = 0; i < 6; i++) {
        CHECK_EQ(cnt[i], 2);
        CHECK(memcmp(st[i], sp2_want[i], 2) == 0);
    }
    key(0, C3);
    run_to(fake_now + 200);
    CHECK(balanced());

    /* UP, Harmony 3 on a triad: rolling inversions */
    part = setup_arp(CHORD_RHYTHM_UP);
    part.harmony = 3;
    app_set_part(&fake_app, 1, &part);
    key(1, C3);
    run_to(15 + 125 * 2 + 5);
    CHECK_EQ(group_steps(st, cnt, 8), 3);
    const uint8_t tri_want[3][3] = {{C3, E3, G3}, {E3, G3, C4}, {G3, C4, E4}};
    for (int i = 0; i < 3; i++) {
        CHECK_EQ(cnt[i], 3);
        CHECK(memcmp(st[i], tri_want[i], 3) == 0);
    }
    key(0, C3);
    run_to(fake_now + 200);
    CHECK(balanced());
}

static void test_harmony_extend_octaves(void)
{
    uint8_t st[8][CHORD_MAX_VOICES], cnt[8];

    /* Harmony 4 on a 3-note triad extends into the upper octave */
    chord_part_t part = setup_arp(CHORD_RHYTHM_UP);
    part.harmony = 4;
    app_set_part(&fake_app, 1, &part);
    key(1, C3);
    run_to(15 + 125 * 2 + 5);
    CHECK_EQ(group_steps(st, cnt, 8), 3);
    const uint8_t h4_want[3][4] = {
        {C3, E3, G3, C4},
        {E3, G3, C4, E4},
        {G3, C4, E4, G4},
    };
    for (int i = 0; i < 3; i++) {
        CHECK_EQ(cnt[i], 4);
        CHECK(memcmp(st[i], h4_want[i], 4) == 0);
    }
    key(0, C3);
    run_to(fake_now + 200);
    CHECK(balanced());

    /* Harmony 2 on 1-note Bass extends an octave up: C3 + C4 */
    part = setup_arp(CHORD_RHYTHM_UP);
    part.tones = CHORD_TONE_ROOT;
    part.harmony = 2;
    app_set_part(&fake_app, 1, &part);
    key(1, C3);
    run_to(15 + 125 + 5);
    CHECK_EQ(group_steps(st, cnt, 8), 2);
    CHECK(cnt[0] == 2 && st[0][0] == C3 && st[0][1] == C4);
    key(0, C3);
    run_to(fake_now + 200);
    CHECK(balanced());

    /* Near MIDI ceiling (C9=120 triad, Harmony 2): extends into lower octave instead of dropping */
    part = setup_arp(CHORD_RHYTHM_UP);
    part.harmony = 2;
    app_set_part(&fake_app, 1, &part);
    key(1, 120); /* C9, E9=124, G9=127 */
    run_to(15 + 125 * 2 + 5);
    CHECK_EQ(group_steps(st, cnt, 8), 3);
    const uint8_t hi_want[3][2] = {{115, 120}, {120, 124}, {124, 127}};
    for (int i = 0; i < 3; i++) {
        CHECK_EQ(cnt[i], 2);
        CHECK(memcmp(st[i], hi_want[i], 2) == 0);
    }
    key(0, 120);
    run_to(fake_now + 200);
    CHECK(balanced());
}

static void test_harmony_tie_leapfrog(void)
{
    /* Tie / Leapfrog with Gate 50%: common tones stay held without retriggering! */
    chord_part_t part = setup_arp(CHORD_RHYTHM_UP);
    part.harmony = 2;
    part.harmony_mode = CHORD_HARMONY_TIE;
    part.gate = 50;
    app_set_part(&fake_app, 1, &part);
    key(1, C3);
    /* Steps at 15, 140, 265, 390 ms: C+E -> E+G -> G+C' -> C+E */
    run_to(15 + 125 * 3 + 5);
    /* Step 0 (15 ms): C3 on, E3 on
     * Step 1 (140 ms): C3 off, G3 on (E3 untouched!)
     * Step 2 (265 ms): E3 off, C4 on (G3 untouched!)
     * Step 3 (390 ms): G3 off, C4 off, C3 on, E3 on */
    uint8_t n[16];
    uint32_t t[16];
    int k = ons(n, t, 16);
    CHECK_EQ(k, 6); /* C3, E3, G3, C4, C3, E3 — never retriggered E3 or G3! */
    const uint8_t want_on[] = {C3, E3, G3, C4, C3, E3};
    CHECK(memcmp(n, want_on, 6) == 0);
    CHECK(near(t[0], 15) && near(t[1], 15));
    CHECK(near(t[2], 140));
    CHECK(near(t[3], 265));
    CHECK(near(t[4], 390) && near(t[5], 390));

    /* Verify E3 stayed continuously held from 15 ms until 265 ms (no early gate-off) */
    int e_offs_early = 0;
    for (int i = 0; i < s_n; i++) {
        if ((s_ev[i].status & 0xF0) == 0x80 && s_ev[i].note == E3 && s_ev[i].ms < 260) e_offs_early++;
    }
    CHECK_EQ(e_offs_early, 0);
    key(0, C3);
    run_to(fake_now + 200);
    CHECK(balanced());

    /* Pattern clock with Tie/Leapfrog: holds common tones across pattern trigs */
    part = setup_arp(CHORD_RHYTHM_UP);
    part.harmony = 2;
    part.harmony_mode = CHORD_HARMONY_TIE;
    part.clock = CHORD_CLOCK_PATTERN;
    app_set_part(&fake_app, 1, &part);
    chord_pattern_t pat = {0};
    pat.steps[0].flags = CHORD_PAT_TRIG;
    pat.steps[0].vel = 100;
    pat.steps[2].flags = CHORD_PAT_TRIG;
    pat.steps[2].vel = 100;
    app_set_pattern(&fake_app, 1, &pat);
    key(1, C3);
    run_to(15 + 250 + 10); /* trig 0 at 15 ms (C3+E3), trig 2 at 265 ms (E3+G3) */
    k = ons(n, t, 16);
    CHECK_EQ(k, 3); /* C3, E3, G3 — E3 held across the gap */
    CHECK(n[0] == C3 && n[1] == E3 && n[2] == G3);
    key(0, C3);
    run_to(fake_now + 200);
    CHECK(balanced());
}

static void test_harmony_as_played(void)
{
    fake_reset();
    s_n = 0;
    s_bad = 0;
    memset(s_sounding, 0, sizeof s_sounding);
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.route[0].out_mask = 0x02;
    cfg.chord.mode = CHORD_MODE_FINGERED;
    app_init(&fake_app, &fake_hal, &cfg);
    chord_part_t part;
    chord_default_part(&part);
    part.rhythm = CHORD_RHYTHM_PLAYED;
    part.harmony = 2;
    app_set_part(&fake_app, 1, &part);
    collect();
    /* Press order: G3, C3, E3 -> windows: (G3,C3), (C3,E3), (E3,G4), (G3,C3) */
    key(1, G3);
    key(1, C3);
    key(1, E3);
    run_to(15 + 125 * 3 + 5);
    uint8_t st[8][CHORD_MAX_VOICES], cnt[8];
    CHECK_EQ(group_steps(st, cnt, 8), 4);
    const uint8_t want[4][2] = {{C3, G3}, {C3, E3}, {E3, G4}, {C3, G3}};
    for (int i = 0; i < 4; i++) {
        CHECK_EQ(cnt[i], 2);
        CHECK(memcmp(st[i], want[i], 2) == 0);
    }
    key(0, G3);
    key(0, C3);
    key(0, E3);
    run_to(fake_now + 200);
    CHECK(balanced());
}

static void test_harmony_random_leapfrog(void)
{
    chord_part_t part = setup_arp(CHORD_RHYTHM_RANDOM);
    part.harmony = 2;
    app_set_part(&fake_app, 1, &part);
    key(1, C3);
    run_to(15 + 125 * 19 + 5); /* 20 steps */
    uint8_t st[24][CHORD_MAX_VOICES], cnt[24];
    int ns = group_steps(st, cnt, 24);
    CHECK_EQ(ns, 20);
    for (int i = 0; i < ns; i++) {
        CHECK_EQ(cnt[i], 2);
        CHECK(st[i][0] < st[i][1]); /* distinct */
        for (int k = 0; k < 2; k++) {
            uint8_t n = st[i][k];
            CHECK(n == C3 || n == E3 || n == G3 || n == C4);
        }
        if (i > 0) {
            /* Random leapfrog: exactly 1 voice stayed and 1 voice moved */
            int shared = 0;
            for (int a = 0; a < 2; a++)
                for (int b = 0; b < 2; b++)
                    if (st[i][a] == st[i - 1][b]) shared++;
            CHECK_EQ(shared, 1);
        }
    }
    /* Switch chord mid-arp to D major (50, 54, 57, 62): next steps stay strictly in D major */
    key(0, C3);
    key(1, 50);
    s_n = 0;
    run_to(fake_now + 15 + 125 * 5 + 5);
    ns = group_steps(st, cnt, 24);
    CHECK(ns >= 5);
    for (int i = 0; i < ns; i++) {
        CHECK_EQ(cnt[i], 2);
        for (int k = 0; k < 2; k++) {
            uint8_t n = st[i][k];
            CHECK(n == 50 || n == 54 || n == 57 || n == 62);
        }
    }
    key(0, 50);
    run_to(fake_now + 200);
    CHECK(balanced());
}

static void test_harmony_strum_balance_and_rand_note(void)
{
    /* Strum + Balance on multi-note arp */
    chord_part_t part = setup_arp(CHORD_RHYTHM_UP);
    part.harmony = 2;
    part.strum_ms = 10;
    part.strum_dir = CHORD_STRUM_DOWN;
    part.vel_bass = 10;
    part.vel_top = -15;
    app_set_part(&fake_app, 1, &part);
    key(1, C3);
    run_to(50); /* first step: C3 + E3, strummed down -> E3 at 15 ms (vel 85), C3 at 25 ms (vel 110) */
    CHECK(s_n >= 2);
    CHECK(s_ev[0].note == E3 && s_ev[0].vel == 85 && near(s_ev[0].ms, 15));
    CHECK(s_ev[1].note == C3 && s_ev[1].vel == 110 && near(s_ev[1].ms, 25));
    key(0, C3);
    run_to(fake_now + 200);
    CHECK(balanced());

    /* Per-voice rand_note: distinct valid chord tones, varies from plain UP */
    part = setup_arp(CHORD_RHYTHM_UP);
    part.harmony = 2;
    part.rand_note = 100;
    app_set_part(&fake_app, 1, &part);
    key(1, C3);
    run_to(15 + 125 * 11 + 5);
    uint8_t st[16][CHORD_MAX_VOICES], cnt[16];
    int ns = group_steps(st, cnt, 16);
    CHECK_EQ(ns, 12);
    int differs = 0;
    const uint8_t plain[3][2] = {{C3, E3}, {E3, G3}, {G3, C4}};
    for (int i = 0; i < ns; i++) {
        CHECK_EQ(cnt[i], 2);
        CHECK(st[i][0] < st[i][1]);
        for (int k = 0; k < 2; k++) {
            uint8_t pc = st[i][k] % 12u;
            CHECK(pc == 0 || pc == 4 || pc == 7);
        }
        if (st[i][0] != plain[i % 3][0] || st[i][1] != plain[i % 3][1]) differs++;
    }
    CHECK(differs > 0);
    key(0, C3);
    run_to(fake_now + 200);
    CHECK(balanced());
}

void run_arp_tests(void)
{
    printf("arp\n");
    RUN_TEST(test_up_steps_and_timing);
    RUN_TEST(test_patterns);
    RUN_TEST(test_chord_rhythm_with_strum);
    RUN_TEST(test_release_stops_immediately);
    RUN_TEST(test_legato_gate);
    RUN_TEST(test_locks_to_grid_while_playing);
    RUN_TEST(test_switching_rhythm_mid_chord);
    RUN_TEST(test_no_stuck_notes_soak);
    RUN_TEST(test_next_due_tracks_steps);
    RUN_TEST(test_as_played);
    RUN_TEST(test_harmony_up_down_updown);
    RUN_TEST(test_harmony_extend_octaves);
    RUN_TEST(test_harmony_tie_leapfrog);
    RUN_TEST(test_harmony_as_played);
    RUN_TEST(test_harmony_random_leapfrog);
    RUN_TEST(test_harmony_strum_balance_and_rand_note);
}
