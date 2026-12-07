/* test_gnomerheim.c - the Oberheim-style poly: pitch, the SEM filter's modes, sync, unison, voices. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fb_test_util.h" /* analysis helpers (engine-agnostic ones) */
#include "gn_engine.h"
#include "test.h"

#define N 48000
static float L[N], R[N];

static void *mk(void)
{
    void *st = aligned_alloc(16, (gn_engine.state_size + 15u) & ~(size_t)15u);
    gn_engine.init(st, 48000.f);
    return st;
}

static void set(void *st, const char *key, int part, float v)
{
    gn_engine.set_param(st, gf_param_edit_id(gf_param_by_key(&gn_params, key), (uint8_t)part), v);
}

static void clean(void *st)
{
    set(st, "osc1.wave", 0, GN_WAVE_SAW);
    set(st, "osc.mix", 0, 0); /* osc 1 only */
    set(st, "voice.slop", 0, 0);
    set(st, "filter.cutoff", 0, 20000);
    set(st, "filter.env", 0, 0);
    set(st, "filter.reso", 0, 0);
    set(st, "voice.mode", 0, GN_VOICE_MONO); /* one chain, still (like fbt_clean) */
    set(st, "stereo.motion", 0, 0);
}

static void test_gnomerheim_pitch(void)
{
    void *st = mk();
    clean(st);
    gn_engine.note_on(st, 0, 69, 100);
    gn_engine.render(st, L, R, N);
    CHECK_NEAR(fbt_peak_hz(L + 4800, N - 4800, 300, 600, 48000), 440.0, 0.4);
    gn_engine.all_off(st, true);
    set(st, "osc.mix", 0, 1); /* osc 2 only, a fifth up */
    set(st, "osc2.semi", 0, 7);
    set(st, "osc2.detune", 0, 0);
    gn_engine.note_on(st, 0, 62, 100);
    gn_engine.render(st, L, R, N);
    CHECK_NEAR(fbt_peak_hz(L + 4800, N - 4800, 300, 600, 48000), 440.0, 0.6);
    free(st);
}

static double tone_at(void *st, double hz)
{
    gn_engine.all_off(st, true);
    set(st, "osc1.wave", 0, GN_WAVE_SAW);
    set(st, "filter.cutoff", 0, 1000);
    set(st, "filter.reso", 0, 0);
    set(st, "filter.key", 0, 0); /* the cutoff stays at 1 kHz */
    gn_engine.note_on(st, 0, 33, 127); /* 55 Hz: harmonics every 55 Hz */
    gn_engine.render(st, L, R, N);
    return fbt_goertzel(L + 4800, N - 4800, hz, 48000);
}

/* The SEM's mode knob: LP keeps the lows, HP the highs, the middle notches the cutoff. */
static void test_gnomerheim_filter_modes(void)
{
    void *st = mk();
    clean(st);
    set(st, "filter.mode", 0, 0);
    double lp_lo = tone_at(st, 110), lp_hi = tone_at(st, 4400), lp_fc = tone_at(st, 990), lp_side = tone_at(st, 330);
    set(st, "filter.mode", 0, 1);
    double hp_lo = tone_at(st, 110), hp_hi = tone_at(st, 4400);
    set(st, "filter.mode", 0, 0.5f);
    double n_fc = tone_at(st, 990), n_side = tone_at(st, 330);
    printf("        HP vs LP: lows %.3fx, highs %.0fx; notch vs LP: at fc %.3fx, at fc/3 %.2fx\n", hp_lo / lp_lo,
           hp_hi / (lp_hi + 1e-12), n_fc / lp_fc, n_side / lp_side);
    CHECK(hp_lo < lp_lo * 0.2);   /* HP cuts the lows LP keeps */
    CHECK(hp_hi > lp_hi * 10);    /* and keeps the highs LP cuts */
    CHECK(n_fc < lp_fc * 0.3);    /* the notch digs at the cutoff */
    CHECK(n_side > lp_side * 0.5); /* not a third below it */
    free(st);
}

static void test_gnomerheim_unison_and_pool(void)
{
    void *st = mk();
    gf_engine_status_t s;
    gn_engine.set_param(st, gf_param_by_key(&gn_params, "voices")->id, 0); /* 8 binaural voices = 16 chains */
    set(st, "play.mode", 0, GN_PLAY_UNISON);
    gn_engine.note_on(st, 0, 48, 100); /* 4 stereo voices: 8 chains */
    gn_engine.render(st, L, R, 256);
    gn_engine.status(st, &s);
    CHECK_EQ(s.chains_used, 8);
    CHECK_EQ(s.chains_total, 16);
    for (int i = 0; i < 6; i++) gn_engine.note_on(st, 0, (uint8_t)(50 + i), 100);
    gn_engine.render(st, L, R, 512);
    gn_engine.status(st, &s);
    CHECK_EQ(s.chains_used, 16);
    CHECK(s.steals > 0);
    CHECK_EQ(s.chains_used % 2, 0); /* stereo voices are stolen as pairs: no half voices */
    /* the whole pool (256 chains = 128 binaural voices) holds far more */
    gn_engine.init(st, 48000.f);
    for (int i = 0; i < 40; i++) gn_engine.note_on(st, 0, (uint8_t)(30 + i), 100);
    gn_engine.render(st, L, R, 256);
    gn_engine.status(st, &s);
    CHECK_EQ(s.chains_total, GN_CHAINS);
    CHECK_EQ(s.chains_used, 80);
    CHECK_EQ(s.steals, 0u);
    /* lowering the cap fades the chains above it */
    gn_engine.set_param(st, gf_param_by_key(&gn_params, "voices")->id, 1); /* 16 voices: 32 chains */
    gn_engine.render(st, L, R, 512);
    gn_engine.status(st, &s);
    CHECK(s.chains_used <= 32);
    CHECK(fbt_all_finite(L, 512));
    free(st);
}

/* A part over its share steals from itself, not from its neighbours. */
static void test_gnomerheim_part_limit(void)
{
    void *st = mk();
    gf_engine_status_t s;
    gn_set_part_chain_limit(st, 8); /* 4 stereo voices */
    gn_engine.note_on(st, 1, 40, 100);
    gn_engine.note_on(st, 1, 43, 100);
    for (int i = 0; i < 7; i++) gn_engine.note_on(st, 0, (uint8_t)(60 + i), 100);
    gn_engine.render(st, L, R, 1024);
    gn_engine.status(st, &s);
    CHECK_EQ(s.part_voices[0], 8);
    CHECK_EQ(s.part_voices[1], 4);
    CHECK(s.steals >= 3);
    free(st);
}

/* Binaural voices (Fuzz Buck's S3 test): a stereo voice takes two chains whose sides differ
 * (correlation well below 1) yet stay phase-sane summed to mono; a mono voice at the centre is
 * the same on both sides; more motion moves the sides further apart. */
static double stereo_corr(float width, float motion, int mode, double *mono_ratio, int *chains)
{
    void *st = mk();
    set(st, "voice.mode", 0, (float)mode);
    set(st, "stereo.width", 0, width);
    set(st, "stereo.motion", 0, motion);
    set(st, "voice.slop", 0, 0);
    set(st, "voice.spread", 0, 0);
    set(st, "filter.env", 0, 0);
    set(st, "filter.cutoff", 0, 3000);
    gn_engine.note_on(st, 0, 57, 100);
    gn_engine.render(st, L, R, N);
    gf_engine_status_t s;
    gn_engine.status(st, &s);
    *chains = s.chains_used;
    const uint32_t o = 9600, n = N - o;
    static float M[N];
    for (uint32_t i = 0; i < n; i++) M[i] = 0.5f * (L[o + i] + R[o + i]);
    *mono_ratio = fbt_rms(M, n) / (0.5 * (fbt_rms(L + o, n) + fbt_rms(R + o, n)));
    double c = fbt_corr(L + o, R + o, n);
    free(st);
    return c;
}

static void test_gnomerheim_stereo(void)
{
    double ratio = 0, ratio_m = 0, ratio_wide = 0;
    int chains = 0, chains_m = 0, chains_w = 0;
    double mono = stereo_corr(0.7f, 0.35f, GN_VOICE_MONO, &ratio_m, &chains_m);
    double st = stereo_corr(0.7f, 0.35f, GN_VOICE_STEREO, &ratio, &chains);
    double wide = stereo_corr(1.f, 1.f, GN_VOICE_STEREO, &ratio_wide, &chains_w);
    CHECK_EQ(chains_m, 1);
    CHECK_EQ(chains, 2);
    CHECK(mono > 0.99);          /* one chain, centred (motion nudges its pan a little) */
    CHECK(st < 0.9);              /* two sides, drifting apart */
    CHECK(wide < st);            /* more motion and width: further apart */
    CHECK(ratio > 0.6);           /* summed to mono, nothing cancels away */
    CHECK(ratio_wide > 0.55);
    printf("        stereo: corr mono %.3f, stereo %.3f, wide %.3f; mono-sum ratio %.2f / %.2f\n", mono, st, wide,
           ratio, ratio_wide);
}

/* Square LFO to pitch, an octave: high in the first half of its division, low in the second. */
static double lfo_pitch_at(float beat, int sync)
{
    void *st = mk();
    clean(st);
    set(st, "lfo.shape", 0, GN_LFO_SQUARE);
    set(st, "lfo.pitch", 0, 12);
    set(st, "lfo.sync", 0, (float)sync);
    set(st, "lfo.division", 0, 2); /* 1 bar */
    gn_engine.clock(st, beat, 2.f);
    gn_engine.note_on(st, 0, 57, 100); /* 220 Hz */
    gn_engine.render(st, L, R, 4800);   /* 0.2 beats */
    double hz = fbt_peak_hz(L + 1200, 3600, 80, 1000, 48000);
    free(st);
    return hz;
}

static void test_gnomerheim_lfo_beat(void)
{
    double early = lfo_pitch_at(0.5f, GN_LSYNC_BEAT), late = lfo_pitch_at(2.5f, GN_LSYNC_BEAT),
           next = lfo_pitch_at(4.5f, GN_LSYNC_BEAT);
    printf("        beat 0.5: %.0f Hz, beat 2.5: %.0f Hz, beat 4.5: %.0f Hz\n", early, late, next);
    CHECK_NEAR(early, 440.0, 8);
    CHECK_NEAR(late, 110.0, 3);
    CHECK_NEAR(next, 440.0, 8);
    CHECK_NEAR(lfo_pitch_at(2.5f, GN_LSYNC_FREE), 440.0, 8); /* free: the song position doesn't matter */
}

/* lfo.delay: the LFO fades in from the first key. */
static void test_gnomerheim_lfo_fade(void)
{
    void *st = mk();
    clean(st);
    set(st, "lfo.shape", 0, GN_LFO_SQUARE);
    set(st, "lfo.rate", 0, 0.05f); /* +1 for the first 10 s */
    set(st, "lfo.pitch", 0, 12);
    set(st, "lfo.delay", 0, 1.f);
    gn_engine.note_on(st, 0, 57, 100);
    gn_engine.render(st, L, R, N);
    double start = fbt_peak_hz(L + 240, 2400, 80, 1000, 48000);
    gn_engine.render(st, L, R, N / 2);
    double later = fbt_peak_hz(L, N / 2, 80, 1000, 48000);
    printf("        fade-in: %.0f Hz at the start, %.0f Hz after 1 s\n", start, later);
    CHECK(start < 240);
    CHECK_NEAR(later, 440.0, 4);
    /* the destination switch gates it */
    set(st, "lfo.dest.pitch", 0, 0);
    gn_engine.render(st, L, R, N / 2);
    CHECK_NEAR(fbt_peak_hz(L + 4800, N / 2 - 4800, 80, 1000, 48000), 220.0, 2);
    free(st);
}

static double centroid_with(const char *key, float v, int pressure, float cutoff)
{
    void *st = mk();
    clean(st);
    set(st, "filter.cutoff", 0, cutoff);
    set(st, "filter.key", 0, 0);
    set(st, key, 0, v);
    if (pressure >= 0) gn_engine.pressure(st, 0, (uint8_t)pressure);
    gn_engine.note_on(st, 0, 45, 100);
    gn_engine.render(st, L, R, N / 2);
    double c = fbt_centroid(L + 4800, N / 2 - 4800, 8000, 48000);
    free(st);
    return c;
}

/* Osc 2 a fifth up (3:2) cross-modulating osc 1: the sound repeats every 2 periods of osc 1, so
 * energy appears halfway between its harmonics. Returns that energy over the harmonics'. */
static double xmod_halves(float xmod)
{
    void *st = mk();
    clean(st); /* osc 1 only is heard */
    set(st, "osc2.semi", 0, 7);
    set(st, "osc2.detune", 0, 1.955f); /* exactly 3:2 */
    set(st, "osc.xmod", 0, xmod);
    gn_engine.note_on(st, 0, 45, 100);
    gn_engine.render(st, L, R, N);
    double on = 0, off = 0;
    for (int k = 1; k < 20; k++) {
        double a = fbt_goertzel(L + 4800, N - 4800, k * 110.0, 48000), b = fbt_goertzel(L + 4800, N - 4800, (k - 0.5) * 110.0, 48000);
        on += a * a, off += b * b;
    }
    free(st);
    return off / on;
}

static void test_gnomerheim_xmod_pressure(void)
{
    double none = xmod_halves(0), xm = xmod_halves(0.7f);
    double plain = centroid_with("osc.xmod", 0, -1, 500), pr = centroid_with("osc.xmod", 0, 127, 500);
    printf("        x-mod sidebands: %.2e off, %.2e at 70 %%; centroid %.0f Hz, full pressure %.0f Hz\n", none, xm,
           plain, pr);
    CHECK(none < 1e-4);
    CHECK(xm > 0.05); /* cross mod puts sidebands between the harmonics */
    CHECK(pr > plain * 1.3);                /* pressure opens the filter */
}

/* Energy where harmonics past Nyquist fold back to (k + r and k + 1 - r times f1, r = frac(rate / f1);
 * nothing real lives there) over the energy on the harmonics. */
static double alias_ratio(const float *x, uint32_t n, double f1)
{
    double r = 48000 / f1 - floor(48000 / f1), on = 0, off = 0;
    for (int k = 1; (k + 1) * f1 < 20000; k++) {
        double a = fbt_goertzel(x, n, k * f1, 48000), b = fbt_goertzel(x, n, (k + r) * f1, 48000),
               c = fbt_goertzel(x, n, (k + 1 - r) * f1, 48000);
        on += a * a, off += b * b + c * c;
    }
    return off / on;
}

/* Hard sync is band-limited: far fewer aliases than resetting the phase outright. */
static void test_gnomerheim_sync_aliasing(void)
{
    void *st = mk();
    clean(st);
    set(st, "osc.mix", 0, 1);
    set(st, "osc2.wave", 0, GN_WAVE_SAW);
    set(st, "osc2.sync", 0, 1);
    set(st, "osc2.semi", 0, 7);
    set(st, "osc2.detune", 0, 30);
    gn_engine.note_on(st, 0, 84, 100);
    gn_engine.render(st, L, R, N);
    double f1 = 440.0 * pow(2.0, (84 - 69) / 12.0), f2 = f1 * pow(2.0, 7.3 / 12.0);
    double ours = alias_ratio(L + 4800, N - 4800, f1);
    /* the naive way, same frequencies */
    static float X[N];
    double p1 = 0, p2 = 0;
    for (int i = 0; i < N; i++) {
        p1 += f1 / 48000, p2 += f2 / 48000;
        if (p1 >= 1) p1 -= 1, p2 = p1 * f2 / f1;
        if (p2 >= 1) p2 -= 1;
        X[i] = (float)(2 * p2 - 1);
    }
    double naive = alias_ratio(X + 4800, N - 4800, f1);
    printf("        sync aliases: %.2e (naive reset %.2e, %.0fx less)\n", ours, naive, naive / ours);
    CHECK(ours < naive * 0.1);
    free(st);
}

/* Vintage wanders the pitch over time; at 0 it stays put. */
static void test_gnomerheim_vintage(void)
{
    for (int k = 0; k < 2; k++) {
        void *st = mk();
        clean(st);
        set(st, "vintage", 0, (float)k);
        set(st, "filter.cutoff", 0, 20000);
        gn_engine.note_on(st, 0, 69, 100);
        double lo = 1e9, hi = 0;
        for (int w = 0; w < 8; w++) {
            gn_engine.render(st, L, R, N / 4);
            double hz = fbt_peak_hz(L, N / 4, 380, 500, 48000);
            lo = hz < lo ? hz : lo, hi = hz > hi ? hz : hi;
        }
        CHECK(fbt_all_finite(L, N / 4));
        printf("        vintage %d: pitch %.2f..%.2f Hz\n", k, lo, hi);
        if (k) CHECK(hi - lo > 0.8);
        else CHECK(hi - lo < 0.05);
        free(st);
    }
}

/* The chorus widens a centred part, and rings out a little past its voices, then stops. */
static void test_gnomerheim_chorus(void)
{
    double corr[2];
    for (int k = 0; k < 2; k++) {
        void *st = mk();
        clean(st);
        set(st, "voice.spread", 0, 0);
        set(st, "chorus.mode", 0, k ? GN_CHORUS_I : GN_CHORUS_OFF);
        gn_engine.note_on(st, 0, 57, 100);
        gn_engine.note_on(st, 0, 64, 100);
        gn_engine.render(st, L, R, N);
        corr[k] = fbt_corr(L + 4800, R + 4800, N - 4800);
        if (k) {
            gn_engine.note_off(st, 0, 57);
            gn_engine.note_off(st, 0, 64);
            gf_engine_status_t s;
            gn_engine.render(st, L, R, N);
            gn_engine.status(st, &s);
            CHECK_EQ(s.chains_used, 0);
            gn_engine.render(st, L, R, 4800);
            CHECK(fbt_peak(L, 4800) == 0 && fbt_peak(R, 4800) == 0);
        }
        free(st);
    }
    printf("        L/R correlation: dry %.3f, chorus I %.3f\n", corr[0], corr[1]);
    CHECK(corr[0] > 0.999);
    CHECK(corr[1] < 0.9);
}

/* Every factory patch plays: finite, audible, and ends. */
typedef struct {
    void *st;
} pctx_t;
static void patch_set(void *ctx, const struct gf_param *p, float plain)
{
    gn_engine.set_param(((pctx_t *)ctx)->st, gf_param_edit_id(p, 0), plain);
}

static void test_gnomerheim_patches(void)
{
    static float PL[N * 2], PR[N * 2];
    void *st = mk();
    for (uint8_t i = 0; i < GN_PATCH_COUNT; i++) {
        gn_engine.init(st, 48000.f);
        pctx_t c = {st};
        gn_patch_values(i, patch_set, &c);
        static const uint8_t chord[4] = {48, 55, 60, 64};
        for (int k = 0; k < 4; k++) gn_engine.note_on(st, 0, chord[k], 100);
        gn_engine.render(st, PL, PR, N);
        for (int k = 0; k < 4; k++) gn_engine.note_off(st, 0, chord[k]);
        gn_engine.render(st, PL + N, PR + N, N);
        bool ok = fbt_all_finite(PL, 2 * N) && fbt_all_finite(PR, 2 * N) && fbt_rms(PL, N) > 0.005;
        if (!ok) printf("        %s: rms %.4f\n", gn_patch_names[i], fbt_rms(PL, N));
        CHECK(ok);
        char name[64];
        snprintf(name, sizeof name, "gn_%s", gn_patch_names[i]);
        fbt_wav(name, PL, PR, 2 * N);
    }
    free(st);
}

static void test_gnomerheim_sync(void)
{
    void *a = mk(), *b = mk();
    for (int i = 0; i < 2; i++) {
        void *st = i ? b : a;
        clean(st);
        set(st, "osc.mix", 0, 1);
        set(st, "osc2.semi", 0, 7);
        set(st, "osc2.detune", 0, 0);
        set(st, "osc2.wave", 0, GN_WAVE_SAW);
        set(st, "osc2.sync", 0, (float)i);
        gn_engine.note_on(st, 0, 45, 100);
    }
    static float L2[N], R2[N];
    gn_engine.render(a, L, R, N);
    gn_engine.render(b, L2, R2, N);
    /* synced, osc 2 repeats at osc 1's period: energy at 110 Hz (osc 1's fundamental) */
    double free_f = fbt_goertzel(L + 4800, N - 4800, 110, 48000), sync_f = fbt_goertzel(L2 + 4800, N - 4800, 110, 48000);
    printf("        110 Hz: free %.4f, synced %.4f\n", free_f, sync_f);
    CHECK(sync_f > free_f * 4);
    free(a);
    free(b);
}

void run_gnomerheim_tests(void)
{
    RUN_TEST(test_gnomerheim_pitch);
    RUN_TEST(test_gnomerheim_filter_modes);
    RUN_TEST(test_gnomerheim_unison_and_pool);
    RUN_TEST(test_gnomerheim_sync);
    RUN_TEST(test_gnomerheim_part_limit);
    RUN_TEST(test_gnomerheim_stereo);
    RUN_TEST(test_gnomerheim_lfo_beat);
    RUN_TEST(test_gnomerheim_lfo_fade);
    RUN_TEST(test_gnomerheim_xmod_pressure);
    RUN_TEST(test_gnomerheim_sync_aliasing);
    RUN_TEST(test_gnomerheim_vintage);
    RUN_TEST(test_gnomerheim_chorus);
    RUN_TEST(test_gnomerheim_patches);
}
