/* test_engine.c - S1: pitch, aliasing, NaN / denormal / click checks, block-size independence. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "fb_test_util.h"
#include "gf_dsp.h"
#include "test.h"

#define SECS(x) ((uint32_t)((x) * FBT_RATE))

static float L[SECS(12)], R[SECS(12)];

/* Plays `note`, returns the strongest frequency near `want` Hz (defaults to the note's own). */
static double pitch_near(void *st, int note, int part, double want)
{
    fb_engine.note_on(st, (uint8_t)part, (uint8_t)note, 100);
    uint32_t n = SECS(0.6);
    fbt_render(st, L, R, n);
    fb_engine.all_off(st, true);
    return fbt_peak_hz(L + SECS(0.1), n - SECS(0.1), want * 0.8, want * 1.25, FBT_RATE);
}

static double pitch_of(void *st, int note, int part) { return pitch_near(st, note, part, 440.0 * pow(2.0, (note - 69) / 12.0)); }

static void test_pitch(void)
{
    void *st = fbt_new();
    fbt_clean(st, 0);
    fbt_dry(st);
    CHECK_NEAR(pitch_of(st, 69, 0), 440.0, 0.3);
    CHECK_NEAR(pitch_of(st, 60, 0), 261.626, 0.3);
    CHECK_NEAR(pitch_of(st, 45, 0), 110.0, 0.2);
    CHECK_NEAR(pitch_of(st, 93, 0), 1760.0, 1.0);
    /* transpose, octave and fine tune move it */
    fbt_set(st, "osc.tune", 0, 7);
    CHECK_NEAR(pitch_near(st, 62, 0, 440.0), 440.0, 0.3);
    fbt_set(st, "osc.tune", 0, 0);
    fbt_set(st, "osc.octave", 0, -1);
    CHECK_NEAR(pitch_near(st, 81, 0, 440.0), 440.0, 0.3);
    fbt_set(st, "osc.octave", 0, 0);
    fbt_set(st, "osc.fine", 0, 50);
    CHECK_NEAR(pitch_of(st, 69, 0), 440.0 * pow(2.0, 0.5 / 12.0), 0.4);
    fbt_set(st, "osc.fine", 0, 0);
    /* bend: +full = bend range (2 st) */
    fb_engine.bend(st, 0, 8191);
    CHECK_NEAR(pitch_near(st, 67, 0, 440.0), 440.0, 0.5);
    fb_engine.bend(st, 0, 0);
    /* the 7-saw stack still centres on the note */
    fbt_set(st, "osc.saws", 0, 3);
    fbt_set(st, "osc.detune", 0, 0.3f);
    CHECK_NEAR(pitch_of(st, 57, 0), 220.0, 1.0);
    fbt_free(st);
}

/* Partials that aren't harmonics of f0 are aliases: the loudest, relative to the fundamental. */
static double worst_alias_db(const float *x, uint32_t n, double f0, double hi)
{
    double fund = fbt_goertzel(x, n, f0, FBT_RATE), worst = 0;
    for (double f = 60; f < hi; f += 7) {
        double k = f / f0;
        if (fabs(k - floor(k + 0.5)) * f0 < 60) continue; /* near a harmonic */
        double m = fbt_goertzel(x, n, f, FBT_RATE);
        if (m > worst) worst = m;
    }
    return 20 * log10(worst / fund);
}

static void test_aliasing(void)
{
    void *st = fbt_new();
    fbt_clean(st, 0);
    fbt_dry(st);
    fbt_set(st, "master.volume", 0, -12);
    /* C7 (2093 Hz): harmonics fold back from 24 kHz. PolyBLEP keeps the folded ones quiet in the
     * range that matters (below 12 kHz, where they aren't masked). */
    fb_engine.note_on(st, 0, 96, 100);
    uint32_t n = SECS(0.5);
    fbt_render(st, L, R, n);
    double low = worst_alias_db(L + SECS(0.1), SECS(0.3), 2093.0, 12000);
    double all = worst_alias_db(L + SECS(0.1), SECS(0.3), 2093.0, 20000);
    printf("        alias (C7, one saw): worst below 12 kHz %.1f dB, below 20 kHz %.1f dB\n", low, all);
    CHECK(low < -40.0);
    CHECK(all < -26.0);
    fbt_free(st);
}

/* Everything at once, with settings jumping around: never NaN, never louder than full scale, no
 * subnormals, and after it all a long silence that decays to exactly nothing. */
static void test_stress(void)
{
    void *st = fbt_new();
    uint32_t rng = 1234;
    uint32_t pos = 0, total = SECS(6);
    while (pos < total) {
        for (int k = 0; k < 6; k++) {
            uint8_t part = (uint8_t)(gf_rng_next(&rng) % 16), note = (uint8_t)(gf_rng_next(&rng) % 128);
            if (gf_rng_next(&rng) & 1) fb_engine.note_on(st, part, note, (uint8_t)(1 + gf_rng_next(&rng) % 127));
            else fb_engine.note_off(st, part, note);
        }
        for (int k = 0; k < 30; k++) {
            const gf_param_t *p = &fb_params.params[gf_rng_next(&rng) % fb_params.count];
            uint8_t inst = (uint8_t)(gf_rng_next(&rng) % gf_param_instances(p));
            float v = gf_param_to_plain(p, (gf_rng_next(&rng) & 3) == 0 ? (gf_rng_next(&rng) & 1) : gf_rng_uni(&rng));
            fb_engine.set_param(st, (uint16_t)(p->id + inst), v);
        }
        fb_engine.cc(st, (uint8_t)(gf_rng_next(&rng) % 16), 1, (uint8_t)(gf_rng_next(&rng) % 128));
        fb_engine.bend(st, (uint8_t)(gf_rng_next(&rng) % 16), (int16_t)((int)(gf_rng_next(&rng) % 16384) - 8192));
        fb_engine.pressure(st, (uint8_t)(gf_rng_next(&rng) % 16), (uint8_t)(gf_rng_next(&rng) % 128));
        uint32_t n = 1 + gf_rng_next(&rng) % 3000;
        if (pos + n > total) n = total - pos;
        fbt_render(st, L + pos, R + pos, n);
        pos += n;
    }
    CHECK(fbt_all_finite(L, total) && fbt_all_finite(R, total));
    CHECK(fbt_peak(L, total) <= 1.0 && fbt_peak(R, total) <= 1.0);
    CHECK_EQ(fbt_subnormals(L, total) + fbt_subnormals(R, total), 0);
    CHECK(fbt_rms(L, total) > 0.01); /* it did make noise */
    /* the longest tail there is: reverb at full size, then silence */
    fb_engine.all_off(st, false);
    fbt_set(st, "reverb.size", 0, 1);
    fbt_set(st, "reverb.level", 0, 1);
    fbt_render(st, L, R, SECS(12));
    fbt_render(st, L, R, SECS(12));
    fbt_render(st, L, R, SECS(12));
    fbt_render(st, L, R, SECS(12));
    CHECK(fbt_all_finite(L, SECS(12)));
    CHECK_EQ(fbt_subnormals(L, SECS(12)) + fbt_subnormals(R, SECS(12)), 0);
    CHECK(fbt_peak(L + SECS(11), SECS(1)) < 1e-6);
    fbt_free(st);
}

/* The same notes rendered in any block sizes give the same samples (control rate is internal). */
static void test_block_sizes(void)
{
    static float a[2][SECS(1)], b[2][SECS(1)];
    void *s1 = fbt_new(), *s2 = fbt_new();
    for (int i = 0; i < 2; i++) {
        void *st = i ? s2 : s1;
        fb_engine.note_on(st, 0, 48, 100);
        fb_engine.note_on(st, 0, 55, 90);
        fb_engine.note_on(st, 3, 72, 120);
        fbt_set(st, "fuzz.crush", 3, 0.4f);
        fbt_set(st, "fuzz.glitch", 0, 0.6f);
    }
    fbt_render(s1, a[0], a[1], SECS(1));
    uint32_t pos = 0, sizes[] = {1, 7, 64, 333, 32, 5, 1000};
    for (int k = 0; pos < SECS(1); k++) {
        uint32_t n = sizes[k % 7];
        if (pos + n > SECS(1)) n = SECS(1) - pos;
        fbt_render(s2, b[0] + pos, b[1] + pos, n);
        pos += n;
    }
    CHECK(memcmp(a, b, sizeof a) == 0);
    fbt_free(s1);
    fbt_free(s2);
}

/* Stealing a voice fades it (2 control periods) instead of cutting it: no jump bigger than
 * what the music itself does. Dark, slow saws so a cut would stand out. */
static void test_steal_no_click(void)
{
    void *st = fbt_new();
    fbt_dry(st);
    for (int p = 0; p < 2; p++) {
        fbt_set(st, "voice.mode", p, FB_VOICE_MONO);
        fbt_set(st, "filter.cutoff", p, 300);
        fbt_set(st, "filter.reso", p, 0);
        fbt_set(st, "filter.env", p, 0);
        fbt_set(st, "fuzz.mix", p, 0);
        fbt_set(st, "voice.drive", p, 0);
        fbt_set(st, "amp.attack", p, 0.08f);
        fbt_set(st, "amp.sustain", p, 1);
    }
    fb_set_chain_limit(st, 16); /* a board's pool: full after 16 notes */
    for (int i = 0; i < 16; i++) fb_engine.note_on(st, 0, (uint8_t)(36 + i), 127);
    fbt_render(st, L, R, SECS(0.5));
    double steady = 0;
    for (uint32_t i = SECS(0.3); i < SECS(0.5); i++) steady = fmax(steady, fabs(L[i] - L[i - 1]));
    fb_engine.note_on(st, 1, 30, 127); /* the pool is full: steals part 0's oldest */
    fbt_render(st, L, R, SECS(0.05));
    double jump = 0;
    for (uint32_t i = 1; i < SECS(0.05); i++) jump = fmax(jump, fabs(L[i] - L[i - 1]));
    printf("        steal: max step %.5f vs steady %.5f\n", jump, steady);
    CHECK(jump < steady * 1.5 + 1e-4);
    gf_engine_status_t s;
    fb_engine.status(st, &s);
    CHECK_EQ(s.steals, 1);
    CHECK_EQ(s.part_voices[1], 1);
    CHECK_EQ(s.chains_used, 16);
    fbt_free(st);
}

/* A note-on must start silent (attack from 0), not click. */
static void test_note_on_no_click(void)
{
    void *st = fbt_new();
    fbt_dry(st);
    fbt_set(st, "amp.attack", 0, 0.002f);
    fb_engine.note_on(st, 0, 60, 127);
    fbt_render(st, L, R, 16);
    CHECK(fabs(L[0]) < 1e-3 && fabs(R[0]) < 1e-3);
    fbt_free(st);
}

void run_engine_tests(void)
{
    RUN_TEST(test_pitch);
    RUN_TEST(test_aliasing);
    RUN_TEST(test_stress);
    RUN_TEST(test_block_sizes);
    RUN_TEST(test_steal_no_click);
    RUN_TEST(test_note_on_no_click);
}
