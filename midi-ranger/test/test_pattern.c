/*
 * Patterns (M13a): the pattern clock (an arp moving on recorded trigs), recording,
 * overdub, undo/clear, persistence (R9), through the router with the fake HAL
 * (1 ms clock). 120 BPM: a bar is 2000 ms, a 1/16 step 125 ms (240 ticks).
 */
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "mr_plugin.h"
#include "params.h"
#include "settings.h"
#include "test.h"

enum { C3 = 48, E3 = 52, G3 = 55, C4 = 60 };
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

static void key(int on, uint8_t note, uint8_t vel)
{
    const uint8_t m[] = {(uint8_t)(on ? 0x90 : 0x80), note, (uint8_t)(on ? vel : 0)};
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

/* Note-ons of `port` from `from_ms` on: times (relative) and notes/vels. */
static int ons(uint8_t port, uint32_t from_ms, uint32_t *at, uint8_t *note, uint8_t *vel, int max)
{
    int k = 0;
    for (int i = 0; i < s_n && k < max; i++) {
        if (s_ev[i].port != port || (s_ev[i].status & 0xF0) != 0x90 || !s_ev[i].vel || s_ev[i].ms < from_ms) continue;
        if (at) at[k] = s_ev[i].ms - from_ms;
        if (note) note[k] = s_ev[i].note;
        if (vel) vel[k] = s_ev[i].vel;
        k++;
    }
    return k;
}

static int count_ons(uint8_t port, uint32_t from_ms, uint32_t to_ms)
{
    int k = 0;
    for (int i = 0; i < s_n; i++)
        if (s_ev[i].port == port && (s_ev[i].status & 0xF0) == 0x90 && s_ev[i].vel && s_ev[i].ms >= from_ms &&
            s_ev[i].ms < to_ms) k++;
    return k;
}

static int count_offs(uint8_t port, uint32_t from_ms, uint32_t to_ms)
{
    int k = 0;
    for (int i = 0; i < s_n; i++)
        if (s_ev[i].port == port && ((s_ev[i].status & 0xF0) == 0x80 || !s_ev[i].vel) && s_ev[i].ms >= from_ms &&
            s_ev[i].ms < to_ms) k++;
    return k;
}

/* Ports 1-3 out, silent until a test sets them; port 1 an Up arp on the pattern clock. */
static void setup(void)
{
    fake_reset();
    s_n = 0;
    s_bad = 0;
    memset(s_sounding, 0, sizeof s_sounding);
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.route[0].out_mask = 0x0E;
    for (int p = 1; p <= 3; p++) cfg.chord.parts[p].tones = 0;
    chord_part_t *a = &cfg.chord.parts[1];
    a->tones = CHORD_TONES_ALL;
    a->rhythm = CHORD_RHYTHM_UP;
    a->clock = CHORD_CLOCK_PATTERN;
    a->gate = 50;
    app_init(&fake_app, &fake_hal, &cfg);
}

static void trig(chord_pattern_t *pat, int step, uint8_t vel, int8_t micro, uint16_t len)
{
    pat->steps[step].flags = CHORD_PAT_TRIG;
    pat->steps[step].vel = vel;
    pat->steps[step].micro = micro;
    pat->steps[step].len = len;
}

static void set_part(uint8_t port, const chord_part_t *p)
{
    app_set_part(&fake_app, port, p);
    collect();
}

static void test_plays_on_trigs(void)
{
    setup();
    chord_pattern_t pat = {0};
    trig(&pat, 0, 100, 0, 0);
    trig(&pat, 3, 100, 0, 0);
    trig(&pat, 8, 100, 0, 0);
    app_set_pattern(&fake_app, 1, &pat);
    run_to(100);
    key(1, C3, 100);
    uint32_t t0 = fake_now + 15; /* the settle */
    run_to(t0 + 4100);
    uint32_t at[16];
    uint8_t note[16], vel[16];
    int n = ons(1, t0, at, note, vel, 16);
    CHECK(n >= 6);
    static const uint32_t want[] = {0, 375, 1000, 2000, 2375, 3000};
    static const uint8_t notes[] = {C3, E3, G3, C3, E3, G3}; /* the arp moves one note per trig */
    for (int i = 0; i < 6 && i < n; i++) {
        CHECK(at[i] >= want[i] && at[i] <= want[i] + 1);
        CHECK_EQ(note[i], notes[i]);
        CHECK_EQ(vel[i], 100);
    }
    /* gate 50 % of a step: 62.5 ms */
    CHECK_EQ(count_offs(1, t0 + 1, t0 + 62), 0);
    CHECK_EQ(count_offs(1, t0 + 62, t0 + 64), 1);
    key(0, C3, 0);
    run_to(fake_now + 200);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

static void test_micro_accent_gate(void)
{
    setup();
    chord_pattern_t pat = {0};
    trig(&pat, 0, 127, 0, 0);
    trig(&pat, 4, 50, 32, 480);  /* a quarter step late (31.25 ms), two steps long */
    trig(&pat, 8, 100, -64, 0);  /* half a step early: 437.5 ms after step 4's grid */
    app_set_pattern(&fake_app, 1, &pat);
    run_to(100);
    key(1, C3, 100);
    uint32_t t0 = fake_now + 15;
    run_to(t0 + 1500);
    uint32_t at[8];
    uint8_t vel[8];
    int n = ons(1, t0, at, NULL, vel, 8);
    CHECK_EQ(n, 3);
    CHECK(at[0] <= 1);
    CHECK(at[1] >= 531 && at[1] <= 533);
    CHECK(at[2] >= 937 && at[2] <= 939);
    CHECK_EQ(vel[0], 127); /* 100 * 127 / 100 */
    CHECK_EQ(vel[1], 50);
    /* step 4's gate is its recorded length (250 ms), cut by step 8's trig at 937 */
    CHECK_EQ(count_offs(1, t0 + at[1] + 1, t0 + at[1] + 249), 0);
    CHECK_EQ(count_offs(1, t0 + at[1] + 249, t0 + at[1] + 252), 1);
    key(0, C3, 0);
    run_to(fake_now + 100);
    CHECK_EQ(sounding_total(), 0);
}

/* Transport rolling: patterns loop from Start; 3 vs 4 steps realign every 12. */
static void test_polymeter_on_transport(void)
{
    setup();
    chord_part_t p = fake_app.cfg.chord.parts[1];
    p.pat_length = 3;
    set_part(1, &p);
    p.pat_length = 4;
    set_part(2, &p);
    chord_pattern_t pat = {0};
    trig(&pat, 0, 100, 0, 0);
    app_set_pattern(&fake_app, 1, &pat);
    app_set_pattern(&fake_app, 2, &pat);
    key(1, C3, 100);
    run_to(100);
    app_locate(&fake_app, 0, 0, true);
    app_tick(&fake_app); /* like a host block starting on the downbeat */
    collect();
    uint32_t t0 = fake_now;
    run_to(t0 + 3000);
    uint32_t a1[32], a2[32];
    int n1 = ons(1, t0, a1, NULL, NULL, 32), n2 = ons(2, t0, a2, NULL, NULL, 32);
    CHECK(n1 >= 8 && n2 >= 6);
    for (int i = 0; i < 8 && i < n1; i++) CHECK(a1[i] >= (uint32_t)i * 375 && a1[i] <= (uint32_t)i * 375 + 1);
    for (int i = 0; i < 6 && i < n2; i++) CHECK(a2[i] >= (uint32_t)i * 500 && a2[i] <= (uint32_t)i * 500 + 1);
    key(0, C3, 0);
    run_to(fake_now + 200);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

static int trig_steps(uint8_t port, int *steps, int max)
{
    const chord_pattern_t *pat = app_pattern(&fake_app, port);
    int k = 0;
    for (int i = 0; i < CHORD_PAT_MAX_STEPS && k < max; i++)
        if (pat->steps[i].flags & CHORD_PAT_TRIG) steps[k++] = i;
    return k;
}

/* Tap at `ms` (absolute), hold `hold` ms. */
static void tap(uint32_t ms, uint32_t hold, uint8_t vel)
{
    run_to(ms);
    key(1, C4, vel);
    run_to(ms + hold);
    key(0, C4, 0);
}

static void test_record_stopped(void)
{
    setup();
    chord_part_t pad;
    chord_default_part(&pad);
    set_part(2, &pad); /* port 2 holds the chord */
    app_rec_arm(&fake_app, 1);
    key(1, C3, 100);
    run_to(500);
    key(0, C3, 0); /* chord released: the recording brings it back */
    run_to(600);
    CHECK_EQ(sounding_total(), 0);
    app_rec_press(&fake_app);
    collect();
    uint8_t armed;
    CHECK_EQ(app_rec_state(&fake_app, &armed), APP_REC_CUED);
    CHECK_EQ(armed, 1);
    CHECK_EQ(count_ons(2, 600, 601), 3); /* the pad plays the last chord again */

    uint32_t t1 = 1000; /* first key = step 1 */
    tap(t1, 50, 90);
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_RECORDING);
    CHECK_EQ(count_ons(1, t1, t1 + 1), 1); /* heard right away */
    tap(t1 + 250, 50, 110);
    tap(t1 + 520, 200, 60); /* 20 ms late: quantize 100 % snaps it to step 4 */
    run_to(t1 + 1999);
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_RECORDING);
    run_to(t1 + 2001);
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_IDLE); /* one pass, then it plays */

    int st[8];
    CHECK_EQ(trig_steps(1, st, 8), 3);
    CHECK(st[0] == 0 && st[1] == 2 && st[2] == 4);
    const chord_pattern_t *pat = app_pattern(&fake_app, 1);
    CHECK_EQ(pat->steps[0].vel, 90);
    CHECK_EQ(pat->steps[2].vel, 110);
    CHECK_EQ(pat->steps[4].micro, 0);
    CHECK(pat->steps[0].len >= 95 && pat->steps[0].len <= 97);   /* 50 ms = 96 ticks */
    CHECK(pat->steps[4].len >= 383 && pat->steps[4].len <= 385); /* 200 ms */
    /* during the pass: each tap played once (not again from the pattern) */
    CHECK_EQ(count_ons(1, t1, t1 + 2000), 3);
    /* the pad held the chord all along */
    CHECK_EQ(count_offs(2, 601, t1 + 2000), 0);
    /* and the next pass plays it back */
    run_to(t1 + 3999);
    uint32_t at[8];
    int n = ons(1, t1 + 2000, at, NULL, NULL, 8);
    CHECK_EQ(n, 3);
    if (n == 3) {
        CHECK(at[0] <= 1);
        CHECK(at[1] >= 250 && at[1] <= 251);
        CHECK(at[2] >= 500 && at[2] <= 501);
    }
    app_rec_arm(&fake_app, APP_NO_PART);
    key(1, C3, 100);
    key(0, C3, 0);
    run_to(fake_now + 300);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

static void test_quantize_off_keeps_feel(void)
{
    setup();
    chord_part_t p = fake_app.cfg.chord.parts[1];
    p.quantize = 0;
    set_part(1, &p);
    app_rec_arm(&fake_app, 1);
    key(1, C3, 100);
    run_to(100);
    key(0, C3, 0);
    app_rec_press(&fake_app);
    tap(1000, 30, 100);
    tap(1000 + 250 + 20, 30, 100); /* 20 ms late on step 3 */
    tap(1000 + 500 - 31, 30, 100); /* ~a quarter step early on step 5 */
    run_to(3600);
    const chord_pattern_t *pat = app_pattern(&fake_app, 1);
    CHECK(pat->steps[2].flags & CHORD_PAT_TRIG);
    CHECK(pat->steps[2].micro >= 19 && pat->steps[2].micro <= 21); /* 20 / 125 * 128 */
    CHECK(pat->steps[4].flags & CHORD_PAT_TRIG);
    CHECK(pat->steps[4].micro >= -33 && pat->steps[4].micro <= -30);
    uint32_t at[8];
    int n = ons(1, 3000, at, NULL, NULL, 8);
    CHECK(n >= 2);
    if (n >= 2) CHECK(at[1] >= 269 && at[1] <= 271);
}

static void test_record_on_transport_waits_for_bar(void)
{
    setup();
    app_rec_arm(&fake_app, 1);
    key(1, C3, 100);
    run_to(50);
    key(0, C3, 0);
    app_locate(&fake_app, 0, 0, true);
    uint32_t t0 = fake_now;
    run_to(t0 + 700);
    app_rec_press(&fake_app);
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_CUED);
    tap(t0 + 900, 30, 100); /* before the bar: not recorded */
    run_to(t0 + 1999);
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_CUED);
    run_to(t0 + 2001);
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_RECORDING);
    tap(t0 + 2000 + 375, 30, 100); /* step 4 */
    run_to(t0 + 4001);
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_IDLE);
    int st[4];
    CHECK_EQ(trig_steps(1, st, 4), 1);
    CHECK_EQ(st[0], 3);
    run_to(t0 + 6000);
    uint32_t at[4];
    CHECK_EQ(ons(1, t0 + 4000, at, NULL, NULL, 4), 1);
    CHECK(at[0] >= 375 && at[0] <= 376);
}

static void test_overdub_undo_clear(void)
{
    setup();
    app_rec_arm(&fake_app, 1);
    key(1, C3, 100);
    run_to(50);
    key(0, C3, 0);
    app_rec_press(&fake_app);
    tap(1000, 30, 100);
    tap(1250, 30, 100);
    run_to(3050);
    int st[8];
    CHECK_EQ(trig_steps(1, st, 8), 2);

    app_rec_press(&fake_app); /* not empty: overdub */
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_OVERDUB);
    tap(3000 + 1000, 30, 100); /* step 8 of the pass that began at 3000 */
    tap(5000 + 250, 30, 64);   /* step 2, next pass: replaces its trig (accent 64) */
    app_rec_press(&fake_app);
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_IDLE);
    CHECK_EQ(trig_steps(1, st, 8), 3);
    CHECK(st[0] == 0 && st[1] == 2 && st[2] == 8);
    CHECK_EQ(app_pattern(&fake_app, 1)->steps[2].vel, 64);

    app_rec_undo(&fake_app);
    CHECK_EQ(trig_steps(1, st, 8), 2);
    CHECK_EQ(app_pattern(&fake_app, 1)->steps[2].vel, 100);
    app_rec_undo(&fake_app); /* redo */
    CHECK_EQ(trig_steps(1, st, 8), 3);
    app_rec_clear(&fake_app);
    CHECK_EQ(trig_steps(1, st, 8), 0);
    app_rec_undo(&fake_app);
    CHECK_EQ(trig_steps(1, st, 8), 3);
    run_to(fake_now + 500);
    key(1, C3, 100); /* keys play chords again */
    key(0, C3, 0);
    run_to(fake_now + 300);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

static void test_patterns_survive_settings(void)
{
    setup();
    app_toggle_step(&fake_app, 1, 5);
    app_toggle_step(&fake_app, 1, 7);
    app_toggle_step(&fake_app, 1, 7); /* off again */
    int st[4];
    CHECK_EQ(trig_steps(1, st, 4), 1);
    CHECK_EQ(st[0], 5);
    uint32_t rev = app_pattern_rev(&fake_app);
    app_config_t cfg = fake_app.cfg;
    cfg.chord.parts[1].octave = 1;
    app_apply_settings(&fake_app, &cfg);
    CHECK_EQ(trig_steps(1, st, 4), 1);
    app_restart(&fake_app, &fake_hal, &fake_app.cfg);
    CHECK_EQ(trig_steps(1, st, 4), 1);
    CHECK_EQ(app_pattern_rev(&fake_app), rev);
    app_init(&fake_app, &fake_hal, &fake_app.cfg);
    CHECK_EQ(trig_steps(1, st, 4), 0);
}

static void test_serialize(void)
{
    chord_pattern_t a = {0}, b;
    uint8_t buf[SETTINGS_PATTERN_MAX_BYTES];
    CHECK_EQ(settings_write_pattern(&a, buf, sizeof buf), 3);
    trig(&a, 0, 100, -12, 0);
    trig(&a, 63, 127, 63, 0xFFFF);
    a.steps[9].count = 2; /* sequence notes (M13b) travel too */
    a.steps[9].flags = CHORD_PAT_TRIG;
    a.steps[9].notes[0] = (chord_pat_note_t){60, 90, 300};
    a.steps[9].notes[1] = (chord_pat_note_t){64, 80, 1000};
    size_t n = settings_write_pattern(&a, buf, sizeof buf);
    CHECK(n > 3);
    CHECK(settings_read_pattern(&b, buf, n));
    CHECK(memcmp(&a, &b, sizeof a) == 0);
    CHECK(!settings_read_pattern(&b, buf, n - 1)); /* truncated */
    CHECK_EQ(settings_write_pattern(&a, buf, 10), 0);
    /* full pattern fits the max */
    for (int i = 0; i < CHORD_PAT_MAX_STEPS; i++) {
        a.steps[i].flags = CHORD_PAT_TRIG;
        a.steps[i].count = CHORD_MAX_VOICES;
    }
    CHECK(settings_write_pattern(&a, buf, sizeof buf) > 0);
}

/* The plug-in: the edited out is armed; Rec button edges, at the start of the next block. */
static void test_plugin_buttons(void)
{
    static mr_plugin_t pl;
    static mr_plugin_event_t out[512];
    mr_plugin_init(&pl, 48000);
    const param_desc_t *clock = param_by_key("part.clock");
    mr_plugin_set_param(&pl, clock->id, CHORD_CLOCK_PATTERN); /* out 1 */
    mr_plugin_set_param(&pl, param_by_key("part.rhythm")->id, CHORD_RHYTHM_UP);
    int armed = -1;
    mr_plugin_rec_state(&pl, &armed);
    CHECK_EQ(armed, 0); /* editing part 1 from the start */
    mr_plugin_set_param(&pl, param_by_key("edit.part")->id, 12);
    mr_plugin_process(&pl, NULL, 0, 48, out, 512);
    mr_plugin_rec_state(&pl, &armed);
    CHECK_EQ(armed, 12); /* any part can be armed, with a destination or not */
    mr_plugin_set_param(&pl, param_by_key("edit.part")->id, 0);
    CHECK_EQ(mr_plugin_get_param(&pl, param_by_key("edit.part")->id), 0);
    mr_plugin_event_t on = {0, 3, {0x90, C3, 100}}, off = {0, 3, {0x80, C3, 0}};
    mr_plugin_process(&pl, &on, 1, 48, out, 512);
    mr_plugin_process(&pl, NULL, 0, 4800, out, 512);
    mr_plugin_process(&pl, &off, 1, 48, out, 512);
    CHECK_EQ(mr_plugin_rec_state(&pl, &armed), APP_REC_IDLE);
    CHECK_EQ(armed, 0);
    uint16_t rec = param_by_key("rec")->id;
    mr_plugin_set_param(&pl, rec, 1);
    mr_plugin_set_param(&pl, rec, 0);
    mr_plugin_set_param(&pl, rec, 0);
    mr_plugin_process(&pl, NULL, 0, 48, out, 512);
    CHECK_EQ(mr_plugin_rec_state(&pl, NULL), APP_REC_CUED);
    mr_plugin_event_t tap_on = {10, 3, {0x90, C4, 100}}, tap_off = {10, 3, {0x80, C4, 0}};
    uint32_t n = mr_plugin_process(&pl, &tap_on, 1, 2400, out, 512);
    bool heard = false;
    for (uint32_t i = 0; i < n; i++) heard |= out[i].data[0] == 0x90 && out[i].offset == 10;
    CHECK(heard);
    mr_plugin_process(&pl, &tap_off, 1, 2400, out, 512);
    CHECK_EQ(mr_plugin_rec_state(&pl, NULL), APP_REC_RECORDING);
    CHECK(mr_plugin_pattern(&pl, 0)->steps[0].flags & CHORD_PAT_TRIG);
    uint8_t step = 99;
    CHECK(mr_plugin_pattern_pos(&pl, 0, &step));
    CHECK_EQ(step, 0); /* 100 ms in, 1/16 = 125 ms */
    /* panic keeps the pattern */
    uint32_t rev = mr_plugin_pattern_rev(&pl);
    mr_plugin_panic(&pl);
    mr_plugin_process(&pl, NULL, 0, 48, out, 512);
    CHECK(mr_plugin_pattern(&pl, 0)->steps[0].flags & CHORD_PAT_TRIG);
    CHECK(mr_plugin_pattern_rev(&pl) >= rev);
    CHECK_EQ(mr_plugin_sounding_count(&pl), 0);
}

/* Patterns by SysEx (M13c): a full pattern goes out in chunks and comes back in through an
 * IN port, byte by byte, like a desktop sending a project to the board. */
static size_t feed_bytes(const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) app_feed(&fake_app, 0, b[i]);
    return n;
}

static chord_pattern_t full_pattern(void)
{
    chord_pattern_t a = {0};
    for (int i = 0; i < CHORD_PAT_MAX_STEPS; i++) {
        chord_pat_step_t *st = &a.steps[i];
        st->flags = CHORD_PAT_TRIG;
        st->vel = (uint8_t)(1 + i * 2);
        st->micro = (int8_t)(i % 2 ? -i / 2 : i / 2);
        st->len = (uint16_t)(100 + i * 37);
        st->count = CHORD_MAX_VOICES;
        for (int k = 0; k < CHORD_MAX_VOICES; k++)
            st->notes[k] = (chord_pat_note_t){(uint8_t)(36 + i + k), (uint8_t)(127 - i), (uint16_t)(1000 + i * 300 + k)};
    }
    a.has_ref = 1;
    a.ref_note = 50;
    a.ref_key = 2;
    a.ref_scale = 1;
    return a;
}

static void test_pattern_sysex(void)
{
    setup();
    chord_pattern_t a = full_pattern();
    static uint8_t msgs[SETTINGS_PATTERN_CHUNKS][SETTINGS_PATTERN_SYSEX_MAX];
    size_t lens[SETTINGS_PATTERN_CHUNKS] = {0};
    uint8_t count = 0;
    CHECK(settings_pattern_to_sysex(&a, 3, 0, msgs[0], sizeof msgs[0], &count) > 0);
    CHECK(count > 1 && count <= SETTINGS_PATTERN_CHUNKS); /* a full pattern needs several */
    for (uint8_t c = 0; c < count; c++) {
        lens[c] = settings_pattern_to_sysex(&a, 3, c, msgs[c], sizeof msgs[c], NULL);
        CHECK(lens[c] > 9 && lens[c] <= SETTINGS_PATTERN_SYSEX_MAX);
        int clean = 1;
        for (size_t i = 1; i + 1 < lens[c]; i++) clean &= msgs[c][i] < 0x80;
        CHECK(clean); /* 7-bit data only */
    }
    CHECK_EQ(settings_pattern_to_sysex(&a, 3, count, msgs[0], sizeof msgs[0], NULL), 0);

    /* in order: applied when the last chunk lands, byte for byte */
    uint32_t rev = app_pattern_rev(&fake_app);
    for (uint8_t c = 0; c < count; c++) {
        CHECK_EQ(fake_app.patterns_applied, 0);
        feed_bytes(msgs[c], lens[c]);
    }
    CHECK_EQ(fake_app.patterns_applied, 1);
    CHECK(app_pattern_rev(&fake_app) != rev);
    uint8_t x1[SETTINGS_PATTERN_MAX_BYTES], x2[SETTINGS_PATTERN_MAX_BYTES];
    size_t n1 = settings_write_pattern(&a, x1, sizeof x1), n2 = settings_write_pattern(app_pattern(&fake_app, 3), x2, sizeof x2);
    CHECK(n1 == n2 && memcmp(x1, x2, n1) == 0);
    CHECK_EQ(app_pattern(&fake_app, 1)->steps[0].flags, 0); /* other parts untouched */

    /* a chunk missing: nothing applied, counted; the next full transfer still works */
    chord_pattern_t empty = {0};
    app_set_pattern(&fake_app, 2, &empty);
    feed_bytes(msgs[0], lens[0]);
    feed_bytes(msgs[2], lens[2]);
    for (uint8_t c = 3; c < count; c++) feed_bytes(msgs[c], lens[c]);
    CHECK_EQ(fake_app.patterns_applied, 1);
    CHECK(app_stats(&fake_app)->patterns_dropped >= 1);
    CHECK_EQ(app_pattern(&fake_app, 2)->steps[0].flags, 0);
    for (uint8_t c = 0; c < count; c++) {
        msgs[c][5] = 2; /* to port 2 this time */
        feed_bytes(msgs[c], lens[c]);
    }
    CHECK_EQ(fake_app.patterns_applied, 2);
    CHECK(app_pattern(&fake_app, 2)->steps[63].count == CHORD_MAX_VOICES);

    /* settings SysEx never touches patterns (R9), and vice versa */
    uint8_t sx[SETTINGS_SYSEX_MAX];
    app_config_t cfg = *app_config(&fake_app);
    cfg.chord.parts[1].gate = 80;
    feed_bytes(sx, settings_to_sysex(&cfg, sx, sizeof sx));
    CHECK_EQ(app_config(&fake_app)->chord.parts[1].gate, 80);
    CHECK(app_pattern(&fake_app, 3)->steps[63].count == CHORD_MAX_VOICES);

    /* a short pattern is one message */
    chord_pattern_t small = {0};
    trig(&small, 4, 100, 0, 0);
    CHECK(settings_pattern_to_sysex(&small, 1, 0, msgs[0], sizeof msgs[0], &count) > 0);
    CHECK_EQ(count, 1);
    feed_bytes(msgs[0], settings_pattern_to_sysex(&small, 1, 0, msgs[0], sizeof msgs[0], NULL));
    CHECK(app_pattern(&fake_app, 1)->steps[4].flags & CHORD_PAT_TRIG);
    CHECK_EQ(s_bad, 0);
}

/* ---- M13d: per-step conditions, ties, feel on the pattern clock, ensemble, reset ---- */

static void setup_seq(uint8_t mode, uint8_t gate);

static int ev_index(uint8_t port, bool on, uint8_t note, uint32_t from_ms)
{
    for (int i = 0; i < s_n; i++) {
        bool is_on = (s_ev[i].status & 0xF0) == 0x90 && s_ev[i].vel;
        if (s_ev[i].port == port && is_on == on && s_ev[i].note == note && s_ev[i].ms >= from_ms) return i;
    }
    return -1;
}

static void pat_len(uint8_t port, uint8_t len)
{
    chord_part_t p = fake_app.cfg.chord.parts[port];
    p.pat_length = len;
    set_part(port, &p);
}

static void test_step_conditions(void)
{
    setup();
    pat_len(1, 4); /* 4 steps: a loop is 500 ms */
    chord_pattern_t pat = {0};
    trig(&pat, 0, 100, 0, 0);
    trig(&pat, 2, 100, 0, 0);
    pat.steps[2].cond = CHORD_COND_AB; /* 1:2: loops 0, 2, 4... */
    trig(&pat, 3, 100, 0, 0);
    pat.steps[3].cond = CHORD_COND_FILL;
    app_set_pattern(&fake_app, 1, &pat);
    run_to(100);
    key(1, C3, 100);
    uint32_t t0 = fake_now + 15;
    run_to(t0 + 2000 - 10);
    for (int loop = 0; loop < 4; loop++) {
        uint32_t l0 = t0 + (uint32_t)loop * 500;
        CHECK_EQ(count_ons(1, l0, l0 + 10), 1);                       /* step 1: always */
        CHECK_EQ(count_ons(1, l0 + 245, l0 + 260), loop % 2 == 0 ? 1 : 0); /* step 3: 1:2 */
        CHECK_EQ(count_ons(1, l0 + 370, l0 + 385), 0);                /* step 4: Fill, not held */
    }
    /* a step that doesn't play is a rest: the arp doesn't move (C E C E G...: step 1 + step 3) */
    uint8_t note[8];
    int n = ons(1, t0, NULL, note, NULL, 8);
    CHECK(n >= 5);
    CHECK(note[0] == C3 && note[1] == E3 && note[2] == G3 && note[3] == C3 && note[4] == E3);
    app_set_fill(&fake_app, true);
    uint32_t l4 = t0 + 2000;
    run_to(l4 + 490);
    CHECK_EQ(count_ons(1, l4 + 370, l4 + 385), 1); /* Fill held: step 4 plays */
    app_set_fill(&fake_app, false);
    key(0, C3, 0);
    run_to(fake_now + 300);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

/* TIE: an arp note holds into the next trig, which starts before it ends (legato). */
static void test_tie_arp_legato(void)
{
    setup();
    chord_pattern_t pat = {0};
    trig(&pat, 0, 100, 0, 0);
    pat.steps[0].flags |= CHORD_PAT_TIE;
    trig(&pat, 2, 100, 0, 0);
    app_set_pattern(&fake_app, 1, &pat);
    run_to(100);
    key(1, C3, 100);
    uint32_t t0 = fake_now + 15;
    run_to(t0 + 400);
    CHECK_EQ(count_offs(1, t0 + 1, t0 + 249), 0); /* no gap: C3 rings up to step 3 */
    int on_e = ev_index(1, true, E3, t0), off_c = ev_index(1, false, C3, t0);
    CHECK(on_e >= 0 && off_c >= 0 && on_e < off_c); /* E3 starts, then C3 ends */
    CHECK(s_ev[on_e].ms == s_ev[off_c].ms);
    CHECK(count_offs(1, t0 + 250 + 60, t0 + 250 + 64) == 1); /* step 3 isn't tied: its gate */
    key(0, C3, 0);
    run_to(fake_now + 300);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

static chord_pat_step_t seq_step(uint8_t note, uint16_t len)
{
    chord_pat_step_t s = {0};
    s.flags = CHORD_PAT_TRIG;
    s.count = 1;
    s.notes[0] = (chord_pat_note_t){note, 100, len};
    return s;
}

/* TIE on a sequence: the same pitch on the next trig goes on (one note-on), a different
 * one overlaps by a tick. */
static void test_tie_sequence(void)
{
    setup_seq(CHORD_SEQ_OFF, CHORD_SEQ_HELD);
    chord_pattern_t pat = {0};
    pat.steps[0] = seq_step(C4, 60);
    pat.steps[0].flags |= CHORD_PAT_TIE;
    pat.steps[1] = seq_step(C4, 120); /* tied into: C4 goes on to 125 + 62.5 ms */
    pat.steps[1].flags |= CHORD_PAT_TIE;
    pat.steps[2] = seq_step(64, 120); /* E4: C4 ends just after it starts */
    app_set_pattern(&fake_app, 1, &pat);
    run_to(100);
    key(1, C3, 100);
    uint32_t t0 = fake_now + 15;
    run_to(t0 + 400);
    CHECK_EQ(count_ons(1, t0, t0 + 240), 1); /* one C4 */
    CHECK_EQ(count_offs(1, t0 + 1, t0 + 250), 0);
    int on_e = ev_index(1, true, 64, t0), off_c = ev_index(1, false, C4, t0);
    CHECK(on_e >= 0 && off_c >= 0 && on_e < off_c);
    CHECK(s_ev[off_c].ms <= s_ev[on_e].ms + 1);
    key(0, C3, 0);
    run_to(fake_now + 300);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

/* Ratchet and swing on the pattern clock: arps and sequences. */
static void test_pattern_ratchet_swing(void)
{
    setup();
    chord_part_t p = fake_app.cfg.chord.parts[1];
    p.ratchet = 100;
    p.ratchet_max = 2; /* always 2 hits: 0 and 62.5 ms */
    set_part(1, &p);
    chord_pattern_t pat = {0};
    trig(&pat, 0, 100, 0, 0);
    app_set_pattern(&fake_app, 1, &pat);
    run_to(100);
    key(1, C3, 100);
    uint32_t t0 = fake_now + 15;
    run_to(t0 + 200);
    uint32_t at[4];
    CHECK_EQ(ons(1, t0, at, NULL, NULL, 4), 2);
    CHECK(at[1] >= 62 && at[1] <= 63);
    key(0, C3, 0);
    run_to(fake_now + 300);

    setup_seq(CHORD_SEQ_OFF, CHORD_SEQ_HELD);
    p = fake_app.cfg.chord.parts[1];
    p.ratchet = 100;
    p.ratchet_max = 2;
    set_part(1, &p);
    pat = (chord_pattern_t){0};
    pat.steps[0] = seq_step(C4, 200);
    app_set_pattern(&fake_app, 1, &pat);
    run_to(fake_now + 100);
    key(1, C3, 100);
    t0 = fake_now + 15;
    run_to(t0 + 200);
    CHECK_EQ(ons(1, t0, at, NULL, NULL, 4), 2); /* the recorded length gives way to the hits */
    CHECK(at[1] >= 62 && at[1] <= 63);
    key(0, C3, 0);
    run_to(fake_now + 300);
    CHECK_EQ(sounding_total(), 0);

    /* swing 75: every 2nd step half a step late */
    setup();
    p = fake_app.cfg.chord.parts[1];
    p.swing = 75;
    set_part(1, &p);
    pat = (chord_pattern_t){0};
    for (int i = 0; i < 4; i++) trig(&pat, i, 100, 0, 0);
    app_set_pattern(&fake_app, 1, &pat);
    run_to(100);
    key(1, C3, 100);
    t0 = fake_now + 15;
    run_to(t0 + 500);
    CHECK_EQ(ons(1, t0, at, NULL, NULL, 4), 4);
    CHECK(at[1] >= 187 && at[1] <= 188);
    CHECK(at[2] >= 250 && at[2] <= 251);
    CHECK(at[3] >= 437 && at[3] <= 438);
    key(0, C3, 0);
    run_to(fake_now + 300);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

/* Random octave / note on sequences: an octave away; a tone of the chord. */
static void test_sequence_random(void)
{
    setup_seq(CHORD_SEQ_OFF, CHORD_SEQ_HELD);
    chord_part_t p = fake_app.cfg.chord.parts[1];
    p.rand_note = 100;
    set_part(1, &p);
    chord_pattern_t pat = {0};
    for (int i = 0; i < 8; i++) pat.steps[i] = seq_step(62, 60); /* D4 over a C chord */
    app_set_pattern(&fake_app, 1, &pat);
    run_to(100);
    key(1, C3, 100);
    uint32_t t0 = fake_now + 15;
    run_to(t0 + 1000);
    uint8_t note[8];
    int n = ons(1, t0, NULL, note, NULL, 8);
    CHECK_EQ(n, 8);
    for (int i = 0; i < n; i++) CHECK(note[i] == 60 || note[i] == 52 || note[i] == 55); /* C4 / E3 / G3 */
    key(0, C3, 0);
    run_to(fake_now + 300);

    setup_seq(CHORD_SEQ_OFF, CHORD_SEQ_HELD);
    p = fake_app.cfg.chord.parts[1];
    p.rand_oct = 100;
    set_part(1, &p);
    app_set_pattern(&fake_app, 1, &pat);
    run_to(100);
    key(1, C3, 100);
    t0 = fake_now + 15;
    run_to(t0 + 1000);
    n = ons(1, t0, NULL, note, NULL, 8);
    CHECK_EQ(n, 8);
    for (int i = 0; i < n; i++) CHECK(note[i] == 50 || note[i] == 74);
    key(0, C3, 0);
    run_to(fake_now + 300);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

/* Ensemble members on the pattern clock join the deal only on their trigs, accented. */
static void test_ensemble_pattern_member(void)
{
    setup();
    for (uint8_t port = 1; port <= 2; port++) {
        chord_part_t p = fake_app.cfg.chord.parts[port];
        p.tones = CHORD_TONES_ALL;
        p.rhythm = CHORD_RHYTHM_ENSEMBLE;
        p.clock = port == 2 ? CHORD_CLOCK_PATTERN : CHORD_CLOCK_RATE;
        p.pat_length = 4;
        set_part(port, &p);
    }
    chord_ensemble_t ens;
    chord_default_ensemble(&ens);
    ens.density = 2; /* both members, whenever both are open */
    app_set_ensemble(&fake_app, &ens);
    chord_pattern_t pat = {0};
    trig(&pat, 0, 50, 0, 0); /* out 2: the first of every 4 steps, at half velocity */
    app_set_pattern(&fake_app, 2, &pat);
    run_to(100);
    key(1, C3, 100);
    uint32_t t0 = fake_now + 15;
    run_to(t0 + 2000 - 10);
    CHECK_EQ(count_ons(1, t0, t0 + 1990), 16);
    uint32_t at[8];
    uint8_t vel[8];
    CHECK_EQ(ons(2, t0, at, NULL, vel, 8), 4);
    for (int i = 0; i < 4; i++) {
        CHECK(at[i] >= (uint32_t)i * 500 && at[i] <= (uint32_t)i * 500 + 1);
        CHECK_EQ(vel[i], 50);
    }
    key(0, C3, 0);
    run_to(fake_now + 300);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

/* Pattern reset: every bar, a 3-step pattern starts over on the downbeat. */
static void test_pattern_reset(void)
{
    setup();
    pat_len(1, 3);
    chord_pattern_t pat = {0};
    trig(&pat, 0, 100, 0, 0);
    app_set_pattern(&fake_app, 1, &pat);
    fake_app.cfg.chord.pat_reset = 1; /* 1 bar (live: the engines read the config) */
    key(1, C3, 100);
    run_to(100);
    app_locate(&fake_app, 0, 0, true);
    app_tick(&fake_app);
    collect();
    uint32_t t0 = fake_now;
    uint8_t step = 99;
    run_to(t0 + 2000 + 130);
    CHECK(app_pattern_pos(&fake_app, 1, &step));
    CHECK_EQ(step, 1); /* the playhead restarted with it (3 steps would say 17 % 3 = 2) */
    run_to(t0 + 4000 - 10);
    uint32_t at[32];
    int n = ons(1, t0, at, NULL, NULL, 32);
    /* per bar (16 steps): 0 3 6 9 12 15, then the next bar starts at 0 again */
    static const int k_steps[] = {0, 3, 6, 9, 12, 15};
    CHECK_EQ(n, 12);
    for (int i = 0; i < n && i < 12; i++) {
        uint32_t want = (uint32_t)(i / 6) * 2000 + (uint32_t)k_steps[i % 6] * 125;
        CHECK(at[i] >= want && at[i] <= want + 1);
    }
    fake_app.cfg.chord.pat_reset = 0;
    key(0, C3, 0);
    run_to(fake_now + 300);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

/* ---- M13e: auto length, record sources, seq shift, fit to chord ------------------- */

/* Auto length: the first take runs until Rec, its length rounded to bars. */
static void test_auto_length(void)
{
    setup();
    pat_len(1, 8); /* so 16 is a change */
    fake_app.cfg.rec_auto = 1;
    uint8_t rev = fake_app.cfg_rev;
    app_rec_arm(&fake_app, 1);
    key(1, C3, 100);
    run_to(fake_now + 50);
    key(0, C3, 0);
    app_rec_press(&fake_app);
    uint32_t t1 = fake_now + 100;
    tap(t1, 50, 100);
    tap(t1 + 500, 50, 90);  /* step 5 */
    tap(t1 + 1000, 50, 80); /* step 9 */
    run_to(t1 + 2100);      /* past where a fixed 16 steps would have closed */
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_RECORDING);
    app_rec_press(&fake_app); /* ~1 bar: 16 steps */
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_IDLE);
    CHECK_EQ(app_config(&fake_app)->chord.parts[1].pat_length, 16);
    int st[8];
    CHECK_EQ(trig_steps(1, st, 8), 3);
    CHECK(st[0] == 0 && st[1] == 4 && st[2] == 8);
    CHECK(fake_app.cfg_rev != rev);

    /* a 2.2-bar take: 2 bars; the tap at 2.5 s is step 21 */
    app_rec_clear(&fake_app);
    app_rec_press(&fake_app);
    t1 = fake_now + 100;
    tap(t1, 50, 100);
    tap(t1 + 2500, 50, 100);
    run_to(t1 + 4400);
    app_rec_press(&fake_app);
    CHECK_EQ(app_config(&fake_app)->chord.parts[1].pat_length, 32);
    CHECK_EQ(trig_steps(1, st, 8), 2);
    CHECK(st[0] == 0 && st[1] == 20);

    /* nobody presses Rec: it closes itself at 64 steps (4 bars) */
    app_rec_clear(&fake_app);
    app_rec_press(&fake_app);
    t1 = fake_now + 100;
    tap(t1, 50, 100);
    run_to(t1 + 8100);
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_IDLE);
    CHECK_EQ(app_config(&fake_app)->chord.parts[1].pat_length, 64);
    run_to(fake_now + 300);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

/* Above split: the left hand plays chords live while the right records the line; a note
 * over another chord is stored as it would be over the reference. */
static void test_record_split(void)
{
    setup_seq(CHORD_SEQ_IN_KEY, CHORD_SEQ_FREE);
    chord_part_t pad;
    chord_default_part(&pad); /* out 2 holds the chord: it shows what the harmony is */
    set_part(2, &pad);
    fake_app.cfg.rec_source = APP_REC_SPLIT;
    fake_app.cfg.rec_split = C4;
    app_rec_arm(&fake_app, 1);
    app_rec_press(&fake_app);
    run_to(100);
    key(1, C3, 100); /* below the split: a C chord, live */
    run_to(150);
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_CUED);
    uint32_t t1 = fake_now;
    key(1, 64, 100); /* E4: starts the take (step 1) */
    run_to(t1 + 100);
    key(0, 64, 0);
    key(0, C3, 0);
    key(1, 53, 100); /* F3: an F chord, live */
    run_to(t1 + 500);
    key(1, 69, 100); /* A4 over F (its 3rd) -> stored as E4, the 3rd over the C reference */
    run_to(t1 + 600);
    key(0, 69, 0);
    key(0, 53, 0);
    run_to(t1 + 2100);
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_IDLE);
    const chord_pattern_t *pat = app_pattern(&fake_app, 1);
    CHECK(pat->has_ref && pat->ref_note == C3);
    CHECK(pat->steps[0].count == 1 && pat->steps[0].notes[0].note == 64);
    CHECK(pat->steps[4].count == 1 && pat->steps[4].notes[0].note == 64);
    /* out 2 followed the left hand (C, then F) and never heard the right */
    CHECK(count_ons(2, t1 + 100, t1 + 500) >= 3);
    CHECK(ev_index(2, true, 53, t1) >= 0);
    CHECK(ev_index(2, true, 64, 0) < 0 && ev_index(2, true, 69, 0) < 0 && ev_index(2, true, 68, 0) < 0);
    app_set_playing(&fake_app, false);
    run_to(fake_now + 300);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

/* Part output ("freeze"): an arp's own notes become its Sequence. */
static void test_record_freeze(void)
{
    setup();
    chord_part_t p = fake_app.cfg.chord.parts[1];
    p.clock = CHORD_CLOCK_RATE; /* an ordinary arp, on its rate */
    p.pat_length = 4;
    set_part(1, &p);
    fake_app.cfg.rec_source = APP_REC_PART;
    uint8_t rev = fake_app.cfg_rev;
    app_rec_arm(&fake_app, 1);
    run_to(100);
    key(1, C3, 100);
    run_to(160);
    app_rec_press(&fake_app); /* the arp's next note starts the take */
    run_to(800);
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_IDLE);
    CHECK_EQ(app_config(&fake_app)->chord.parts[1].rhythm, CHORD_RHYTHM_SEQ);
    CHECK(fake_app.cfg_rev != rev);
    const chord_pattern_t *pat = app_pattern(&fake_app, 1);
    CHECK(pat->has_ref && pat->ref_note == C3);
    for (int i = 0; i < 4; i++) {
        CHECK_EQ(pat->steps[i].count, 1);
        uint8_t n = pat->steps[i].notes[0].note;
        CHECK(n == C3 || n == E3 || n == G3);
    }
    /* and it goes on playing them: the same notes the arp played */
    uint32_t t = fake_now;
    run_to(t + 1000);
    uint8_t note[8];
    int n = ons(1, t, NULL, note, NULL, 8);
    CHECK(n >= 6);
    for (int i = 0; i < n; i++) CHECK(note[i] == C3 || note[i] == E3 || note[i] == G3);
    key(0, C3, 0);
    run_to(fake_now + 300);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

static void test_seq_shift_and_fit(void)
{
    enum { MAJ = CHORD_SCALE_MAJOR };
    CHECK_EQ(chord_seq_shift(CHORD_SEQ_IN_KEY, 60, 2, 0, MAJ), 64);  /* C +2 steps = E */
    CHECK_EQ(chord_seq_shift(CHORD_SEQ_IN_KEY, 71, 1, 0, MAJ), 72);  /* B +1 = C */
    CHECK_EQ(chord_seq_shift(CHORD_SEQ_IN_KEY, 61, 1, 0, MAJ), 63);  /* C# +1 = D# */
    CHECK_EQ(chord_seq_shift(CHORD_SEQ_IN_KEY, 60, -1, 0, MAJ), 59); /* C -1 = B */
    CHECK_EQ(chord_seq_shift(CHORD_SEQ_CHROMATIC, 60, 2, 0, MAJ), 62);
    CHECK_EQ(chord_seq_shift(CHORD_SEQ_OFF, 60, -24, 0, MAJ), 36);
    CHECK_EQ(chord_seq_shift(CHORD_SEQ_OFF, 10, -24, 0, MAJ), -1);
    chord_harmony_t c = {3, C3, {0, 4, 7, 0}, 100, 0, 0};
    CHECK_EQ(chord_seq_fit(62, &c), 60); /* D: C and E as near, down wins */
    CHECK_EQ(chord_seq_fit(65, &c), 64); /* F -> E */
    CHECK_EQ(chord_seq_fit(66, &c), 67); /* F# -> G */
    CHECK_EQ(chord_seq_fit(59, &c), 60); /* B -> C */
    CHECK_EQ(chord_seq_fit(67, &c), 67);

    /* in the engine: recorded D4, Chord mode over C plays C4; In key + 2 steps plays F4 */
    setup_seq(CHORD_SEQ_CHORD, CHORD_SEQ_HELD);
    chord_pattern_t pat = {0};
    pat.steps[0] = seq_step(62, 60);
    pat.has_ref = 1;
    pat.ref_note = C3;
    app_set_pattern(&fake_app, 1, &pat);
    run_to(100);
    key(1, C3, 100);
    uint32_t t0 = fake_now + 15;
    run_to(t0 + 100);
    uint8_t note[4];
    CHECK_EQ(ons(1, t0, NULL, note, NULL, 4), 1);
    CHECK_EQ(note[0], 60);
    key(0, C3, 0);
    run_to(fake_now + 200);
    chord_part_t p = fake_app.cfg.chord.parts[1];
    p.seq_mode = CHORD_SEQ_IN_KEY;
    p.seq_shift = 2;
    set_part(1, &p);
    key(1, C3, 100);
    t0 = fake_now + 15;
    run_to(t0 + 100);
    CHECK_EQ(ons(1, t0, NULL, note, NULL, 4), 1);
    CHECK_EQ(note[0], 65);
    key(0, C3, 0);
    run_to(fake_now + 200);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

/* The plug-in picks up settings the core changed (auto length) and says so. */
static void test_plugin_core_changes(void)
{
    static mr_plugin_t pl;
    static mr_plugin_event_t out[64];
    mr_plugin_init(&pl, 48000);
    uint16_t len1 = param_by_key("part.pat_length")->id;
    pl.app.cfg.chord.parts[0].pat_length = 24; /* as rec_finish_scratch does (Part 1) */
    pl.app.cfg_rev++;
    mr_plugin_process(&pl, NULL, 0, 64, out, 64);
    CHECK(pl.params_changed);
    CHECK_EQ(mr_plugin_get_param(&pl, len1), 23);
    CHECK_EQ(mr_plugin_part(&pl, 0)->pat_length, 24);
}

/* ---- M13f: step fields (the panel's knobs on a selected step) ------------------ */

static void test_step_fields(void)
{
    char buf[16];
    chord_pat_step_t s = {0};
    const uint32_t rate = 240; /* 1/16 */
    CHECK_EQ(step_field_get(&s, STEP_F_TRIG, rate), 0);
    step_field_set(&s, STEP_F_ACCENT, 79, rate); /* editing an empty step makes it a trig */
    CHECK(s.flags & CHORD_PAT_TRIG);
    CHECK_EQ(s.vel, 80);
    CHECK_EQ(step_field_get(&s, STEP_F_ACCENT, rate), 79);
    step_field_set(&s, STEP_F_LENGTH, 6, rate); /* 1.5 steps */
    CHECK_EQ(s.len, 360);
    CHECK_EQ(step_field_get(&s, STEP_F_LENGTH, rate), 6);
    step_field_format(STEP_F_LENGTH, 6, buf, sizeof buf);
    CHECK(strcmp(buf, "1.5 st") == 0);
    step_field_format(STEP_F_LENGTH, 0, buf, sizeof buf);
    CHECK(strcmp(buf, "Gate %") == 0);
    step_field_set(&s, STEP_F_MICRO, 64 + 32, rate);
    CHECK_EQ(s.micro, 32);
    step_field_format(STEP_F_MICRO, 64 + 32, buf, sizeof buf);
    CHECK(strcmp(buf, "+25%") == 0);
    step_field_set(&s, STEP_F_COND, CHORD_COND_FILL, rate);
    CHECK_EQ(s.cond, CHORD_COND_FILL);
    step_field_format(STEP_F_COND, CHORD_COND_FILL, buf, sizeof buf);
    CHECK(strcmp(buf, "Fill") == 0);
    step_field_set(&s, STEP_F_TIE, 1, rate);
    CHECK(s.flags & CHORD_PAT_TIE);
    /* notes: added after the others, removed with the rest moving up, no duplicates */
    step_field_set(&s, STEP_F_NOTE3, 61, rate); /* C4 (index = note + 1) */
    CHECK(s.count == 1 && s.notes[0].note == 60 && s.notes[0].vel == 100);
    step_field_set(&s, STEP_F_NOTE2, 65, rate);
    step_field_set(&s, STEP_F_NOTE3, 68, rate);
    CHECK(s.count == 3 && s.notes[1].note == 64 && s.notes[2].note == 67);
    step_field_set(&s, STEP_F_NOTE3, 61, rate); /* C4 is note 1 already */
    CHECK_EQ(s.notes[2].note, 67);
    step_field_set(&s, STEP_F_NOTE1, 0, rate);
    CHECK(s.count == 2 && s.notes[0].note == 64 && s.notes[1].note == 67);
    CHECK_EQ(step_field_get(&s, STEP_F_NOTE3, rate), 0);
    step_field_format(STEP_F_NOTE1, 61, buf, sizeof buf);
    CHECK(strcmp(buf, "C4") == 0);
    step_field_set(&s, STEP_F_TRIG, 0, rate); /* off clears it */
    CHECK(s.flags == 0 && s.count == 0 && s.vel == 0);
    for (uint8_t f = 0; f < STEP_NUM_FIELDS; f++) CHECK(strlen(step_field_name(f)) <= 8 && step_field_count(f) >= 2);

    /* on a running app: a note on an empty sequence pattern plays (with a reference) */
    setup_seq(CHORD_SEQ_IN_KEY, CHORD_SEQ_HELD);
    uint32_t rev = app_pattern_rev(&fake_app);
    app_set_step_field(&fake_app, 1, 2, STEP_F_NOTE1, 65); /* E4 on step 3 */
    CHECK(app_pattern_rev(&fake_app) != rev);
    CHECK(app_pattern(&fake_app, 1)->has_ref && app_pattern(&fake_app, 1)->ref_note == C3);
    CHECK_EQ(app_step_field(&fake_app, 1, 2, STEP_F_NOTE1), 65);
    run_to(100);
    key(1, 50, 100); /* D3: In key, the line moves a scale step up: E4 -> F4 */
    uint32_t t0 = fake_now + 15;
    run_to(t0 + 400);
    uint8_t note[4];
    CHECK_EQ(ons(1, t0, NULL, note, NULL, 4), 1);
    CHECK_EQ(note[0], 65);
    key(0, 50, 0);
    run_to(fake_now + 300);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

/* Everything at once, at random: no stuck notes, no double note-ons. */
static void test_soak(void)
{
    setup();
    const char *seed = getenv("MR_SOAK_SEED"); /* try others: MR_SOAK_SEED=n ctest --preset host */
    uint32_t r = seed ? (uint32_t)strtoul(seed, NULL, 10) | 1u : 12345;
    chord_part_t pad;
    chord_default_part(&pad);
    pad.clock = CHORD_CLOCK_PATTERN;
    pad.rhythm = CHORD_RHYTHM_CHORD;
    set_part(2, &pad);
    static const uint8_t keys[] = {C3, E3, G3, C4, 50, 57};
    bool down[128] = {false};
    for (int i = 0; i < 4000; i++) {
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        uint32_t op = r % 100;
        if (op < 30) {
            uint8_t k = keys[(r >> 9) % 6];
            bool on = (r >> 8) & 1;
            if (on != down[k]) key(on, k, (uint8_t)(1 + (r >> 12) % 127)); /* only release what's down */
            down[k] = on;
        } else if (op < 45) {
            app_toggle_step(&fake_app, (uint8_t)(1 + (r >> 8) % 2), (uint8_t)((r >> 10) % 20));
        } else if (op < 50) {
            chord_part_t p = fake_app.cfg.chord.parts[1 + (r >> 8) % 2];
            switch ((r >> 10) % 9) {
            case 6: p.ratchet = (uint8_t)((r >> 12) % 3 * 50); p.ratchet_max = (uint8_t)(2 + (r >> 14) % 3); break;
            case 7: p.swing = (uint8_t)(50 + (r >> 12) % 6 * 5); p.rand_oct = p.rand_note = (uint8_t)((r >> 15) % 2 * 50); break;
            case 8: p.rhythm = p.rhythm == CHORD_RHYTHM_ENSEMBLE ? CHORD_RHYTHM_UP : CHORD_RHYTHM_ENSEMBLE; break;
            case 4: p.rhythm = p.rhythm == CHORD_RHYTHM_SEQ ? CHORD_RHYTHM_UP : CHORD_RHYTHM_SEQ; break;
            case 5: p.seq_gate ^= 1; p.seq_mode = (uint8_t)((r >> 12) % CHORD_NUM_SEQ_MODES); break;
            case 0: p.clock ^= 1; break;
            case 1: p.pat_length = (uint8_t)(1 + (r >> 12) % 64); break;
            case 2: p.rate = (uint8_t)((r >> 12) % CHORD_NUM_RATES); break;
            default: p.gate = (uint8_t)(5 + (r >> 12) % 96); break;
            }
            set_part((uint8_t)(1 + (r >> 8) % 2), &p);
        } else if (op < 53) {
            app_rec_arm(&fake_app, (uint8_t)((r >> 8) % 3));
        } else if (op < 57) {
            app_rec_press(&fake_app);
        } else if (op < 58) {
            app_rec_undo(&fake_app);
        } else if (op < 59) {
            app_rec_clear(&fake_app);
        } else if (op < 61) {
            app_locate(&fake_app, (r >> 8) % 20000, 0, (r >> 7) & 1);
        } else if (op < 64) {
            /* M13d: ties and step conditions on a random step, the pattern reset */
            uint8_t port = (uint8_t)(1 + (r >> 8) % 2);
            chord_pattern_t pat = *app_pattern(&fake_app, port);
            chord_pat_step_t *st = &pat.steps[(r >> 10) % 20];
            st->flags ^= CHORD_PAT_TIE;
            st->cond = (uint8_t)((r >> 16) % 4 == 0 ? (r >> 18) % CHORD_NUM_CONDS : 0);
            app_set_pattern(&fake_app, port, &pat);
            if ((r >> 24) % 8 == 0) fake_app.cfg.chord.pat_reset = (uint8_t)((r >> 27) % CHORD_NUM_PAT_RESETS);
            if ((r >> 24) % 8 == 1) { /* M13e: record sources, auto length, split, shift */
                fake_app.cfg.rec_source = (uint8_t)((r >> 27) % APP_REC_NUM_SOURCES);
                fake_app.cfg.rec_auto = (uint8_t)((r >> 29) & 1u);
                fake_app.cfg.rec_split = (uint8_t)(48 + (r >> 20) % 24);
                chord_part_t pp = fake_app.cfg.chord.parts[port];
                pp.seq_shift = (int8_t)((int)((r >> 12) % 9) - 4);
                set_part(port, &pp);
            }
        } else if (op < 66) {
            const uint8_t m[] = {0xB0, 123, 0}; /* all notes off */
            for (int k = 0; k < 3; k++) app_feed(&fake_app, 0, m[k]);
            memset(down, 0, sizeof down); /* the engine forgot its keys */
        }
        collect();
        run_to(fake_now + 1 + (r >> 20) % 60);
    }
    CHECK_EQ(s_bad, 0);
    app_rec_arm(&fake_app, APP_NO_PART);
    app_set_playing(&fake_app, false); /* Free sequences play on while it rolls */
    const uint8_t m[] = {0xB0, 123, 0};
    for (int k = 0; k < 3; k++) app_feed(&fake_app, 0, m[k]);
    collect();
    run_to(fake_now + 3000);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

/* ---- sequences (M13b) ---------------------------------------------------------- */

static void test_transpose(void)
{
    enum { MAJ = CHORD_SCALE_MAJOR, CH = CHORD_SEQ_CHROMATIC, IK = CHORD_SEQ_IN_KEY };
    /* C major, recorded C E G against C3: on E -> E G B; on D -> D F A; on G -> G B D */
    static const struct { uint8_t root, want[3]; } k_ik[] = {
        {48, {60, 64, 67}}, {52, {64, 67, 71}}, {50, {62, 65, 69}}, {55, {67, 71, 74}},
        {60, {72, 76, 79}}, /* the root an octave up: the sequence too */
        {45, {57, 60, 64}}, /* A2: below the reference */
    };
    static const uint8_t ceg[] = {60, 64, 67};
    for (size_t i = 0; i < sizeof k_ik / sizeof k_ik[0]; i++)
        for (int n = 0; n < 3; n++) CHECK_EQ(chord_seq_transpose(IK, ceg[n], 48, 0, MAJ, k_ik[i].root, 0, MAJ), k_ik[i].want[n]);
    /* chromatic: on E, C E G -> E G# B */
    CHECK_EQ(chord_seq_transpose(CH, 64, 48, 0, MAJ, 52, 0, MAJ), 68);
    CHECK_EQ(chord_seq_transpose(CHORD_SEQ_OFF, 64, 48, 0, MAJ, 52, 0, MAJ), 64);
    /* off-scale notes keep their alteration: Eb on E (in C major) -> Gb (= F#) */
    CHECK_EQ(chord_seq_transpose(IK, 63, 48, 0, MAJ, 52, 0, MAJ), 66);
    /* every scale, every root on the scale: in-scale notes stay in the scale, and the
     * reference itself plays as recorded */
    for (uint8_t sc = 0; sc < CHORD_NUM_SCALES; sc++) {
        for (uint8_t key = 0; key < 12; key++) {
            uint8_t ref = (uint8_t)(48 + key);
            for (uint8_t root = 36; root < 72; root++) {
                for (uint8_t note = 48; note < 72; note++) {
                    int16_t same = chord_seq_transpose(IK, note, ref, key, sc, ref, key, sc);
                    CHECK_EQ(same, note);
                    int16_t out = chord_seq_transpose(IK, note, ref, key, sc, root, key, sc);
                    int16_t in_n = chord_seq_transpose(IK, note, ref, key, sc, note, key, sc); (void)in_n;
                    /* scale membership: transposing an in-scale note by an in-scale root */
                    static const uint8_t k_sc[CHORD_NUM_SCALES][7] = {
                        {0, 2, 4, 5, 7, 9, 11}, {0, 2, 3, 5, 7, 8, 10}, {0, 2, 3, 5, 7, 9, 10},
                        {0, 2, 4, 5, 7, 9, 10}, {0, 2, 3, 5, 7, 8, 11}};
                    bool note_in = false, root_in = false, out_in = false;
                    for (int d = 0; d < 7; d++) {
                        note_in |= (note - key + 120) % 12 == k_sc[sc][d];
                        root_in |= (root - key + 120) % 12 == k_sc[sc][d];
                        out_in |= out >= 0 && (out - key + 120) % 12 == k_sc[sc][d];
                    }
                    if (note_in && root_in) CHECK(out_in);
                }
            }
        }
    }
}

/* Port 1 a Sequence part. */
static void setup_seq(uint8_t mode, uint8_t gate)
{
    setup();
    chord_part_t p = fake_app.cfg.chord.parts[1];
    p.rhythm = CHORD_RHYTHM_SEQ;
    p.seq_mode = mode;
    p.seq_gate = gate;
    set_part(1, &p);
}

/* Record C4 on step 1, E4 + G4 together on step 5 (held 300 ms), over a C3 chord. */
static uint32_t record_ceg(void)
{
    app_rec_arm(&fake_app, 1);
    key(1, C3, 100);
    run_to(fake_now + 50);
    key(0, C3, 0);
    app_rec_press(&fake_app);
    uint32_t t1 = fake_now + 100;
    tap(t1, 100, 90);
    run_to(t1 + 500);
    key(1, 64, 80);
    key(1, 67, 70);
    run_to(t1 + 800);
    key(0, 64, 0);
    key(0, 67, 0);
    run_to(t1 + 2001);
    return t1;
}

static void test_sequence_record_and_transpose(void)
{
    setup_seq(CHORD_SEQ_IN_KEY, CHORD_SEQ_HELD);
    uint32_t t1 = record_ceg();
    CHECK_EQ(app_rec_state(&fake_app, NULL), APP_REC_IDLE);
    const chord_pattern_t *pat = app_pattern(&fake_app, 1);
    CHECK(pat->has_ref && pat->ref_note == C3);
    CHECK_EQ(pat->steps[0].count, 1);
    CHECK_EQ(pat->steps[0].notes[0].note, C4);
    CHECK_EQ(pat->steps[0].notes[0].vel, 90);
    CHECK_EQ(pat->steps[4].count, 2);
    CHECK(pat->steps[4].notes[0].len >= 575 && pat->steps[4].notes[0].len <= 577); /* 300 ms */
    /* heard while recording: C4, then E4 + G4 */
    uint8_t note[8];
    CHECK_EQ(count_ons(1, t1, t1 + 2000), 3);
    /* Held: the recording's chord is still held right after it; then keys off = quiet */
    key(1, C3, 100);
    key(0, C3, 0);
    run_to(fake_now + 500);
    int s0 = s_n;
    run_to(fake_now + 2000);
    CHECK_EQ(s_n, s0);

    /* play E3: In key, C E G -> E G B; starting at step 1 right away (Held) */
    run_to(fake_now + 100);
    key(1, E3, 100);
    uint32_t t2 = fake_now + 15;
    run_to(t2 + 1000);
    uint32_t at[8];
    int n = ons(1, t2, at, note, NULL, 8);
    CHECK_EQ(n, 3);
    if (n == 3) {
        CHECK(at[0] <= 1 && note[0] == 64);
        CHECK(at[1] >= 500 && at[1] <= 501 && note[1] == 67 && note[2] == 71);
    }
    /* per-note lengths, as recorded: C4 100 ms, E4/G4 300 ms */
    CHECK_EQ(count_offs(1, t2 + 1, t2 + 99), 0);
    CHECK_EQ(count_offs(1, t2 + 99, t2 + 102), 1);
    CHECK_EQ(count_offs(1, t2 + 501, t2 + 799), 0);
    CHECK_EQ(count_offs(1, t2 + 799, t2 + 802), 2);
    /* a new chord restarts it (Held): D3 at a random point plays D right away */
    run_to(t2 + 1300);
    key(0, E3, 0);
    key(1, 50, 100);
    run_to(fake_now + 20);
    n = ons(1, fake_now - 20, NULL, note, NULL, 8);
    CHECK(n >= 1 && note[0] == 62);
    key(0, 50, 0);
    run_to(fake_now + 1000);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(s_bad, 0);
}

static void test_sequence_chromatic_and_octave(void)
{
    setup_seq(CHORD_SEQ_CHROMATIC, CHORD_SEQ_HELD);
    record_ceg();
    run_to(fake_now + 3000);
    key(1, E3, 100); /* +4: C4 -> E4, E4 G4 -> G#4 B4 */
    uint32_t t2 = fake_now + 15;
    run_to(t2 + 700);
    uint8_t note[8];
    CHECK_EQ(ons(1, t2, NULL, note, NULL, 8), 3);
    CHECK(note[0] == 64 && note[1] == 68 && note[2] == 71);
    key(0, E3, 0);
    run_to(fake_now + 500);
    key(1, C4, 100); /* the root an octave up: the sequence too */
    t2 = fake_now + 15;
    run_to(t2 + 10);
    CHECK_EQ(ons(1, t2, NULL, note, NULL, 8), 1);
    CHECK_EQ(note[0], 72);
    key(0, C4, 0);
    run_to(fake_now + 1000);
    CHECK_EQ(sounding_total(), 0);
}

/* Free: with the transport rolling it plays on without keys (last transposition);
 * the transport stopping stops it. */
static void test_sequence_free_with_transport(void)
{
    setup_seq(CHORD_SEQ_IN_KEY, CHORD_SEQ_FREE);
    record_ceg();
    key(1, 50, 100); /* D3 */
    run_to(fake_now + 30);
    key(0, 50, 0);
    run_to(fake_now + 100);
    app_locate(&fake_app, 0, 0, true);
    app_tick(&fake_app);
    collect();
    uint32_t t0 = fake_now;
    run_to(t0 + 3999); /* two bars, no keys down */
    uint8_t note[16];
    uint32_t at[16];
    int n = ons(1, t0, at, note, NULL, 16);
    CHECK_EQ(n, 6);
    CHECK(note[0] == 62 && at[0] <= 1); /* D: the last chord played */
    CHECK(at[3] >= 2000 && at[3] <= 2001);
    app_set_playing(&fake_app, false);
    run_to(fake_now + 10);
    run_to(fake_now + 3000);
    CHECK_EQ(sounding_total(), 0);
    CHECK_EQ(count_ons(1, t0 + 4011, fake_now + 1), 0);
    CHECK_EQ(s_bad, 0);
}

/* More notes at once than the part has voices: the oldest give way, nothing sticks. */
static void test_sequence_voices_and_full_step(void)
{
    setup_seq(CHORD_SEQ_OFF, CHORD_SEQ_HELD);
    chord_pattern_t pat = {0};
    for (int st = 0; st < 3; st++) {
        pat.steps[st].flags = CHORD_PAT_TRIG;
        pat.steps[st].count = 2;
        pat.steps[st].notes[0] = (chord_pat_note_t){(uint8_t)(60 + st * 2), 100, 2000}; /* long notes */
        pat.steps[st].notes[1] = (chord_pat_note_t){(uint8_t)(61 + st * 2), 100, 2000};
    }
    app_set_pattern(&fake_app, 1, &pat);
    key(1, C3, 100);
    run_to(fake_now + 400);
    int on = 0;
    for (int k = 0; k < 128; k++) on += s_sounding[1][0][k];
    CHECK_EQ(on, CHORD_MAX_VOICES);
    CHECK_EQ(s_bad, 0);
    key(0, C3, 0);
    run_to(fake_now + 100);
    CHECK_EQ(sounding_total(), 0);

    /* recording a 5th note onto a full step drops it (counted) */
    setup_seq(CHORD_SEQ_OFF, CHORD_SEQ_HELD);
    app_rec_arm(&fake_app, 1);
    key(1, C3, 100);
    key(0, C3, 0);
    app_rec_press(&fake_app);
    run_to(fake_now + 100);
    for (int k = 0; k < 5; k++) key(1, (uint8_t)(60 + k), 100);
    run_to(fake_now + 50);
    for (int k = 0; k < 5; k++) key(0, (uint8_t)(60 + k), 0);
    CHECK_EQ(app_pattern(&fake_app, 1)->steps[0].count, CHORD_MAX_VOICES);
    CHECK_EQ(app_stats(&fake_app)->rec_notes_dropped, 1);
    run_to(fake_now + 3000);
    CHECK_EQ(s_bad, 0);
}

static void test_sequence_toggle_and_serialize(void)
{
    setup_seq(CHORD_SEQ_IN_KEY, CHORD_SEQ_HELD);
    app_toggle_step(&fake_app, 1, 2);
    const chord_pattern_t *pat = app_pattern(&fake_app, 1);
    CHECK(pat->has_ref);
    CHECK_EQ(pat->steps[2].count, 1);
    CHECK_EQ(pat->steps[2].notes[0].note, pat->ref_note);
    key(1, 55, 100); /* G3: the step plays G (the reference moved to G) */
    run_to(fake_now + 400);
    uint8_t note[4];
    CHECK_EQ(ons(1, 0, NULL, note, NULL, 4), 1);
    CHECK_EQ(note[0], 55);
    key(0, 55, 0);
    uint8_t buf[SETTINGS_PATTERN_MAX_BYTES];
    chord_pattern_t back;
    size_t n = settings_write_pattern(pat, buf, sizeof buf);
    CHECK(settings_read_pattern(&back, buf, n));
    CHECK(memcmp(&back, pat, sizeof back) == 0);
}

void run_pattern_tests(void)
{
    printf("patterns:\n");
    RUN_TEST(test_plays_on_trigs);
    RUN_TEST(test_micro_accent_gate);
    RUN_TEST(test_polymeter_on_transport);
    RUN_TEST(test_record_stopped);
    RUN_TEST(test_quantize_off_keeps_feel);
    RUN_TEST(test_record_on_transport_waits_for_bar);
    RUN_TEST(test_overdub_undo_clear);
    RUN_TEST(test_patterns_survive_settings);
    RUN_TEST(test_serialize);
    RUN_TEST(test_plugin_buttons);
    RUN_TEST(test_transpose);
    RUN_TEST(test_sequence_record_and_transpose);
    RUN_TEST(test_sequence_chromatic_and_octave);
    RUN_TEST(test_sequence_free_with_transport);
    RUN_TEST(test_sequence_voices_and_full_step);
    RUN_TEST(test_sequence_toggle_and_serialize);
    RUN_TEST(test_pattern_sysex);
    RUN_TEST(test_step_conditions);
    RUN_TEST(test_tie_arp_legato);
    RUN_TEST(test_tie_sequence);
    RUN_TEST(test_pattern_ratchet_swing);
    RUN_TEST(test_sequence_random);
    RUN_TEST(test_ensemble_pattern_member);
    RUN_TEST(test_pattern_reset);
    RUN_TEST(test_auto_length);
    RUN_TEST(test_record_split);
    RUN_TEST(test_record_freeze);
    RUN_TEST(test_seq_shift_and_fit);
    RUN_TEST(test_plugin_core_changes);
    RUN_TEST(test_step_fields);
    RUN_TEST(test_soak);
}
