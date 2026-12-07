/* test_voices.c - S3: the chain pool, stereo voices, stealing, sustain, mono modes, all off. */
#include <math.h>
#include <string.h>

#include "fb_test_util.h"
#include "test.h"

static float L[48000 * 2], R[48000 * 2];

static gf_engine_status_t status(void *st)
{
    gf_engine_status_t s;
    fb_engine.status(st, &s);
    return s;
}

/* These tests fill the pool: a board's 16 chains (the desktop's 256 would run past note 127). */
#define POOL 16
static void *pool_new(void)
{
    void *st = fbt_new();
    fb_set_chain_limit(st, POOL);
    return st;
}

static void run(void *st, double secs) { fbt_render(st, L, R, (uint32_t)(secs * FBT_RATE)); }

static void test_pool_mono(void)
{
    void *st = pool_new();
    fbt_set(st, "voice.mode", 0, FB_VOICE_MONO);
    for (int i = 0; i < POOL; i++) fb_engine.note_on(st, 0, (uint8_t)(40 + i), 100);
    run(st, 0.01);
    CHECK_EQ(status(st).chains_used, POOL);
    CHECK_EQ(status(st).steals, 0);
    fb_engine.note_on(st, 0, 90, 100);
    run(st, 0.01);
    gf_engine_status_t s = status(st);
    CHECK_EQ(s.chains_used, POOL); /* never more than the pool */
    CHECK_EQ(s.steals, 1);
    fbt_free(st);
}

static void test_pool_stereo(void)
{
    void *st = pool_new(); /* default voice mode: stereo, 2 chains a voice */
    fb_engine.note_on(st, 0, 60, 100);
    run(st, 0.01);
    CHECK_EQ(status(st).chains_used, 2);
    for (int i = 1; i < POOL / 2; i++) fb_engine.note_on(st, 0, (uint8_t)(60 + i), 100);
    run(st, 0.01);
    CHECK_EQ(status(st).chains_used, POOL);
    CHECK_EQ(status(st).steals, 0);
    fb_engine.note_on(st, 0, 100, 100); /* 9th stereo voice: steals one whole voice */
    run(st, 0.01);
    gf_engine_status_t s = status(st);
    CHECK_EQ(s.chains_used, POOL);
    CHECK_EQ(s.steals, 1);
    /* mono and stereo voices mix in one pool */
    fbt_set(st, "voice.mode", 1, FB_VOICE_MONO);
    fb_engine.all_off(st, true);
    for (int i = 0; i < 4; i++) fb_engine.note_on(st, 0, (uint8_t)(50 + i), 100); /* 8 chains */
    for (int i = 0; i < 8; i++) fb_engine.note_on(st, 1, (uint8_t)(50 + i), 100); /* 8 chains */
    run(st, 0.01);
    s = status(st);
    CHECK_EQ(s.chains_used, POOL);
    CHECK_EQ(s.part_voices[0], 8);
    CHECK_EQ(s.part_voices[1], 8);
    CHECK_EQ(s.steals, 1); /* still just the one from before */
    fbt_free(st);
}

/* A part short of chains steals from itself first, so another part's voices survive. */
static void test_steal_same_part(void)
{
    void *st = pool_new();
    fbt_set(st, "voice.mode", 0, FB_VOICE_MONO);
    fbt_set(st, "voice.mode", 1, FB_VOICE_MONO);
    for (int i = 0; i < POOL / 2; i++) fb_engine.note_on(st, 0, (uint8_t)(40 + i), 100);
    for (int i = 0; i < POOL / 2; i++) fb_engine.note_on(st, 1, (uint8_t)(60 + i), 100);
    run(st, 0.01);
    for (int i = 0; i < 3; i++) fb_engine.note_on(st, 1, (uint8_t)(80 + i), 100);
    run(st, 0.01);
    gf_engine_status_t s = status(st);
    CHECK_EQ(s.part_voices[0], POOL / 2);
    CHECK_EQ(s.part_voices[1], POOL / 2);
    /* a part with nothing to give takes the oldest voice anywhere */
    fbt_set(st, "part.on", 2, 1);
    fb_engine.note_on(st, 2, 30, 100);
    run(st, 0.01);
    s = status(st);
    CHECK_EQ(s.part_voices[2], 2); /* stereo by default */
    CHECK_EQ(s.chains_used, POOL);
    fbt_free(st);
}

static void test_release_frees(void)
{
    void *st = fbt_new();
    fbt_set(st, "amp.release", 0, 0.05f);
    fb_engine.note_on(st, 0, 60, 100);
    run(st, 0.1);
    fb_engine.note_off(st, 0, 60);
    run(st, 0.01);
    CHECK_EQ(status(st).chains_used, 2); /* releasing */
    run(st, 0.5);
    CHECK_EQ(status(st).chains_used, 0);
    /* a note-off for a note that isn't playing does nothing */
    fb_engine.note_off(st, 5, 33);
    fb_engine.note_off(st, 0, 60);
    run(st, 0.01);
    CHECK_EQ(status(st).chains_used, 0);
    fbt_free(st);
}

static void test_sustain(void)
{
    void *st = fbt_new();
    fbt_set(st, "amp.release", 0, 0.02f);
    fb_engine.cc(st, 0, 64, 127);
    fb_engine.note_on(st, 0, 60, 100);
    fb_engine.note_on(st, 0, 64, 100);
    run(st, 0.05);
    fb_engine.note_off(st, 0, 60);
    fb_engine.note_off(st, 0, 64);
    run(st, 0.3);
    CHECK_EQ(status(st).chains_used, 4); /* held by the pedal */
    fb_engine.cc(st, 0, 64, 0);
    run(st, 0.3);
    CHECK_EQ(status(st).chains_used, 0);
    /* other parts' pedals are their own */
    fb_engine.cc(st, 1, 64, 127);
    fb_engine.note_on(st, 0, 60, 100);
    run(st, 0.01);
    fb_engine.note_off(st, 0, 60);
    run(st, 0.3);
    CHECK_EQ(status(st).chains_used, 0);
    fbt_free(st);
}

static double pitch_now(void *st)
{
    run(st, 0.4);
    return fbt_peak_hz(L + 4800, 14400, 100, 600, FBT_RATE);
}

static void test_mono_modes(void)
{
    void *st = fbt_new();
    fbt_clean(st, 0);
    fbt_dry(st);
    fbt_set(st, "play.mode", 0, FB_PLAY_LEGATO);
    fb_engine.note_on(st, 0, 57, 100); /* A3 220 */
    CHECK_NEAR(pitch_now(st), 220.0, 1.0);
    fb_engine.note_on(st, 0, 69, 100); /* A4 440: same voice moves */
    CHECK_NEAR(pitch_now(st), 440.0, 1.0);
    CHECK_EQ(status(st).chains_used, 1);
    fb_engine.note_off(st, 0, 69); /* back to the held A3 */
    CHECK_NEAR(pitch_now(st), 220.0, 1.0);
    CHECK_EQ(status(st).chains_used, 1);
    fb_engine.note_off(st, 0, 57);
    run(st, 1.5);
    CHECK_EQ(status(st).chains_used, 0);
    /* Mono with stereo voices: still one voice (two chains) */
    fbt_set(st, "play.mode", 0, FB_PLAY_MONO);
    fbt_set(st, "voice.mode", 0, FB_VOICE_STEREO);
    fb_engine.note_on(st, 0, 60, 100);
    fb_engine.note_on(st, 0, 62, 100);
    fb_engine.note_on(st, 0, 64, 100);
    run(st, 0.01);
    CHECK_EQ(status(st).chains_used, 2);
    fbt_free(st);
}

static void test_all_off(void)
{
    void *st = fbt_new();
    for (int i = 0; i < 4; i++) fb_engine.note_on(st, (uint8_t)i, (uint8_t)(60 + i), 100);
    run(st, 0.05);
    fb_engine.all_off(st, true);
    CHECK_EQ(status(st).chains_used, 0);
    run(st, 0.05);
    CHECK(fbt_peak(L, 2400) < 1e-6);
    for (int i = 0; i < 4; i++) fb_engine.note_on(st, (uint8_t)i, (uint8_t)(60 + i), 100);
    run(st, 0.05);
    fb_engine.all_off(st, false); /* soft: releases */
    run(st, 0.01);
    CHECK(status(st).chains_used > 0);
    run(st, 1.0);
    CHECK_EQ(status(st).chains_used, 0);
    /* CC 123 (all notes off) on one part only */
    fb_engine.note_on(st, 0, 60, 100);
    fb_engine.note_on(st, 1, 60, 100);
    fb_engine.cc(st, 0, 123, 0);
    run(st, 1.0);
    gf_engine_status_t s = status(st);
    CHECK_EQ(s.part_voices[0], 0);
    CHECK_EQ(s.part_voices[1], 2);
    fbt_free(st);
}

/* The desktop pool: 128 binaural voices (256 chains), all at once, nothing stolen; the
 * "voices" setting caps it (CPU per project), and back. */
static void test_pool_128_binaural(void)
{
#if FB_CHAINS >= 256
    void *st = fbt_new(); /* stereo voices by default; Parts 1, 2 enabled */
    for (int i = 0; i < 64; i++) {
        fb_engine.note_on(st, 0, (uint8_t)(32 + i), 100);
        fb_engine.note_on(st, 1, (uint8_t)(32 + i), 100);
    }
    fbt_render(st, L, R, 512);
    gf_engine_status_t s = status(st);
    CHECK_EQ(s.chains_used, 256);
    CHECK_EQ(s.chains_total, 256);
    CHECK_EQ(s.part_voices[0], 128);
    CHECK_EQ(s.steals, 0);
    CHECK(fbt_all_finite(L, 512) && fbt_all_finite(R, 512));
    fb_engine.note_on(st, 0, 100, 100); /* voice 129: steals one */
    fbt_render(st, L, R, 512);
    CHECK_EQ(status(st).steals, 1);
    /* "voices" 8: the pool is 16 chains; the rest fade out, new notes stay inside it */
    fbt_set(st, "voices", 0, 0);
    fbt_render(st, L, R, 512);
    s = status(st);
    CHECK_EQ(s.chains_total, 16);
    CHECK(s.chains_used <= 16);
    fb_engine.note_on(st, 1, 110, 100);
    fbt_render(st, L, R, 512);
    CHECK(status(st).chains_used <= 16);
    fbt_set(st, "voices", 0, FB_NUM_VOICE_CAPS - 1); /* 128 again */
    CHECK_EQ(status(st).chains_total, 256);
    fbt_free(st);
#endif
}

/* One part can't take more than its share (the boards: 8 chains = 4 binaural voices a part):
 * past it, it steals from itself and the other part keeps its voices. */
static void test_part_chain_limit(void)
{
    void *st = pool_new();
    fb_set_part_chain_limit(st, 8);
    for (int i = 0; i < 4; i++) fb_engine.note_on(st, 1, (uint8_t)(70 + i), 100); /* 8 chains */
    for (int i = 0; i < 6; i++) fb_engine.note_on(st, 0, (uint8_t)(40 + i), 100); /* wants 12 */
    run(st, 0.05);
    gf_engine_status_t s = status(st);
    CHECK_EQ(s.part_voices[0], 8);
    CHECK_EQ(s.part_voices[1], 8);
    CHECK_EQ(s.steals, 2); /* Part 1's 5th and 6th voices took its 1st and 2nd */
    /* with the pool free, a part still stops at its share */
    fb_engine.all_off(st, true);
    for (int i = 0; i < 8; i++) fb_engine.note_on(st, 0, (uint8_t)(40 + i), 100);
    run(st, 0.05);
    CHECK_EQ(status(st).part_voices[0], 8);
    fbt_free(st);
}

void run_voices_tests(void)
{
    RUN_TEST(test_pool_128_binaural);
    RUN_TEST(test_part_chain_limit);
    RUN_TEST(test_pool_mono);
    RUN_TEST(test_pool_stereo);
    RUN_TEST(test_steal_same_part);
    RUN_TEST(test_release_frees);
    RUN_TEST(test_sustain);
    RUN_TEST(test_mono_modes);
    RUN_TEST(test_all_off);
}
