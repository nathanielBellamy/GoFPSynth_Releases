/* test_sound.c - S2-S4: what the controls do to the sound, and every factory patch renders sanely. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "fb_patches.h"
#include "fb_test_util.h"
#include "test.h"

#define N (FBT_RATE * 2)
static float L[N], R[N];

/* Stereo voices: the two chains drift apart (L != R), but stay phase-sane summed to mono. */
static void test_stereo_voice(void)
{
    void *st = fbt_new();
    fbt_dry(st);
    fbt_set(st, "stereo.width", 0, 0.5f);
    fbt_set(st, "stereo.motion", 0, 0.6f);
    fb_engine.note_on(st, 0, 48, 100);
    fbt_render(st, L, R, N);
    double c = fbt_corr(L + N / 4, R + N / 4, N / 2);
    static float mono[N];
    for (int i = 0; i < N; i++) mono[i] = 0.5f * (L[i] + R[i]);
    double ratio = fbt_rms(mono + N / 4, N / 2) / (0.5 * (fbt_rms(L + N / 4, N / 2) + fbt_rms(R + N / 4, N / 2)));
    printf("        stereo voice: L/R correlation %.3f, mono sum keeps %.2f of the level\n", c, ratio);
    CHECK(c < 0.95);
    CHECK(c > -0.2);
    CHECK(ratio > 0.6);
    fbt_wav("stereo_voice", L, R, N);
    /* a mono voice in the centre: L == R */
    fbt_set(st, "voice.mode", 1, FB_VOICE_MONO);
    fbt_set(st, "stereo.motion", 1, 0); /* motion pans mono voices around too */
    fb_engine.all_off(st, true);
    fb_engine.note_on(st, 1, 48, 100);
    fbt_render(st, L, R, N / 4);
    CHECK(fbt_corr(L + 4800, R + 4800, N / 4 - 4800) > 0.9999);
    fbt_free(st);
}

/* Parts are separate instruments: different cutoffs give different spectra on the same note. */
static void test_multitimbral(void)
{
    void *st = fbt_new();
    fbt_dry(st);
    fbt_set(st, "filter.cutoff", 0, 300);
    fbt_set(st, "filter.cutoff", 1, 6000);
    fb_engine.note_on(st, 0, 48, 100);
    fbt_render(st, L, R, N / 2);
    double dark = fbt_centroid(L + 4800, N / 2 - 4800, 12000, FBT_RATE);
    fb_engine.all_off(st, true);
    fbt_render(st, L, R, 4800);
    fb_engine.note_on(st, 1, 48, 100);
    fbt_render(st, L, R, N / 2);
    double bright = fbt_centroid(L + 4800, N / 2 - 4800, 12000, FBT_RATE);
    printf("        centroid: part 1 (300 Hz) %.0f Hz, part 2 (6 kHz) %.0f Hz\n", dark, bright);
    CHECK(bright > dark * 2);
    fbt_free(st);
}

static void *dirt_engine(void)
{
    void *st = fbt_new();
    fbt_dry(st);
    fbt_clean(st, 0);
    fbt_set(st, "osc.saws", 0, 3);
    fbt_set(st, "osc.detune", 0, 0.3f);
    return st;
}

static double crest_with(float drive)
{
    void *st = dirt_engine();
    fbt_set(st, "voice.drive", 0, drive);
    fb_engine.note_on(st, 0, 45, 100);
    fbt_render(st, L, R, N / 2);
    double c = fbt_peak(L + 4800, N / 2 - 4800) / fbt_rms(L + 4800, N / 2 - 4800);
    fbt_free(st);
    return c;
}

static double fuzz_centroid(float mix)
{
    void *st = dirt_engine();
    fbt_set(st, "filter.mode", 0, FB_FILTER_LP24);
    fbt_set(st, "filter.cutoff", 0, 1200);
    fbt_set(st, "fuzz.drive", 0, 0.8f);
    fbt_set(st, "fuzz.tone", 0, 1);
    fbt_set(st, "fuzz.mix", 0, mix);
    fb_engine.note_on(st, 0, 45, 100);
    fbt_render(st, L, R, N / 2);
    double c = fbt_centroid(L + 4800, N / 2 - 4800, 16000, FBT_RATE);
    fbt_free(st);
    return c;
}

/* Drive (before the filter) squashes the stack: a lower crest factor. Fuzz (after the filter)
 * puts back the harmonics the filter took: brighter. */
static void test_dirt(void)
{
    double clean = crest_with(0), driven = crest_with(1);
    printf("        crest factor: clean %.2f, drive 100%% %.2f\n", clean, driven);
    CHECK(driven < clean * 0.8);
    double fz0 = fuzz_centroid(0), fz = fuzz_centroid(1);
    printf("        centroid behind a 1.2 kHz LP24: dry %.0f Hz, fuzz wet %.0f Hz\n", fz0, fz);
    CHECK(fz > fz0 * 1.3);
}

/* Detune spreads the saws: with the same random phases, detuned output differs from in-tune. */
static void test_detune(void)
{
    void *a = fbt_new(), *b = fbt_new();
    fbt_set(a, "osc.detune", 0, 0);
    fbt_set(b, "osc.detune", 0, 0.8f);
    fbt_set(a, "voice.mode", 0, FB_VOICE_MONO);
    fbt_set(b, "voice.mode", 0, FB_VOICE_MONO);
    fb_engine.note_on(a, 0, 48, 100);
    fb_engine.note_on(b, 0, 48, 100);
    static float L2[N], R2[N];
    fbt_render(a, L, R, N / 2);
    fbt_render(b, L2, R2, N / 2);
    double c = fbt_corr(L + N / 4, L2 + N / 4, N / 4);
    CHECK(fabs(c) < 0.8);
    fbt_free(a);
    fbt_free(b);
}

/* Glitch sits before the filter (user, 2026-11-22): it stutters the voice (the level jumps
 * around), but the filter smooths its edges: behind a dark LP24, no step is sharper than clean
 * playing makes. */
static void glitch_render(float amount, float *x, uint32_t n)
{
    void *st = fbt_new();
    fbt_dry(st);
    fbt_set(st, "fuzz.mix", 0, 0);
    fbt_set(st, "voice.mode", 0, FB_VOICE_MONO);
    fbt_set(st, "filter.mode", 0, FB_FILTER_LP24);
    fbt_set(st, "filter.cutoff", 0, 300);
    fbt_set(st, "filter.env", 0, 0);
    fbt_set(st, "filter.reso", 0, 0);
    fbt_set(st, "fuzz.glitch", 0, amount);
    fb_engine.note_on(st, 0, 45, 120);
    static float r[N];
    fbt_render(st, x, r, n);
    fbt_free(st);
}

static void test_glitch_before_filter(void)
{
    static float clean[N], gl[N];
    glitch_render(0, clean, N);
    glitch_render(1, gl, N);
    double step_c = 0, step_g = 0;
    for (int i = 4800; i < N; i++) {
        step_c = fmax(step_c, fabs(clean[i] - clean[i - 1]));
        step_g = fmax(step_g, fabs(gl[i] - gl[i - 1]));
    }
    /* how much the level moves, 10 ms windows */
    double lo = 1e9, hi = 0;
    for (int w = 1; w < N / 480; w++) {
        double r = fbt_rms(gl + w * 480, 480);
        lo = fmin(lo, r), hi = fmax(hi, r);
    }
    printf("        glitch: max step %.4f (clean %.4f), 10 ms level %.3f..%.3f\n", step_g, step_c, lo, hi);
    CHECK(step_g < step_c * 1.6 + 1e-4);
    CHECK(lo < hi * 0.3); /* dropouts: some windows nearly silent */
    CHECK(fbt_all_finite(gl, N));
}

static void apply(void *ctx, const struct gf_param *p, float v)
{
    fb_engine.set_param(ctx, gf_param_edit_id(p, 0), v);
}

/* Every factory patch: a chord for 1.5 s, then the release. Finite, under full scale, audible,
 * not a wall of clipping. Levels printed so patches can be balanced. */
static void test_patches(void)
{
    static float pl[FBT_RATE * 3], pr[FBT_RATE * 3];
    uint32_t n = FBT_RATE * 3;
    for (uint8_t i = 0; i < FB_PATCH_COUNT; i++) {
        void *st = fbt_new();
        fb_patch_values(i, apply, st);
        fb_engine.note_on(st, 0, 48, 100);
        fb_engine.note_on(st, 0, 55, 100);
        fb_engine.note_on(st, 0, 64, 100);
        fbt_render(st, pl, pr, FBT_RATE * 3 / 2);
        fb_engine.note_off(st, 0, 48);
        fb_engine.note_off(st, 0, 55);
        fb_engine.note_off(st, 0, 64);
        fbt_render(st, pl + n / 2, pr + n / 2, n / 2);
        double rms = fbt_rms(pl, n / 2), peak = fbt_peak(pl, n);
        uint32_t hot = 0;
        for (uint32_t k = 0; k < n; k++) hot += fabsf(pl[k]) > 0.88f;
        printf("        %-14s rms %.3f (%5.1f dB) peak %.2f limited %4.1f %%\n", fb_patches[i].name, rms,
               20 * log10(rms + 1e-9), peak, 100.0 * hot / n);
        CHECK(fbt_all_finite(pl, n) && fbt_all_finite(pr, n));
        CHECK(peak <= 1.0);
        CHECK(rms > 0.01);
        CHECK(hot < n / 5);
        char name[64];
        snprintf(name, sizeof name, "patch_%02d_%s", i, fb_patches[i].name);
        fbt_wav(name, pl, pr, n);
        fbt_free(st);
    }
}

/* The LFO's phase, from its tremolo: the envelope's component at `hz` over [t0, t0 + secs)
 * (whole periods). Tremolo is deepest where the LFO is +1, so a sine LFO at phase p gives an
 * envelope ~ -sin(2 pi (hz t) + 2 pi p0): returns p0 (0..1) and the component's size. */
static double trem_phase(const float *x, double t0, double secs, double hz, double *mag)
{
    const uint32_t win = 96; /* 2 ms */
    double a = 0, b = 0;
    uint32_t i0 = (uint32_t)(t0 * FBT_RATE), n = (uint32_t)(secs * FBT_RATE);
    for (uint32_t i = i0; i + win <= i0 + n; i += win) {
        double env = fbt_rms(x + i, win), t = (i + win / 2.0) / FBT_RATE;
        a += env * sin(2 * M_PI * hz * t);
        b += env * cos(2 * M_PI * hz * t);
    }
    if (mag) *mag = sqrt(a * a + b * b) / (n / win);
    double p = atan2(-b, -a) / (2 * M_PI);
    return p < 0 ? p + 1 : p;
}

static double circ(double a, double b)
{
    double d = fabs(a - b);
    d -= floor(d);
    return d > 0.5 ? 1 - d : d;
}

/* A part's LFO, latched to the beat (lfo.sync Beat): a quarter note per cycle at the host's
 * tempo, phase 0 on every quarter of the song, whatever moment the note starts. */
static void beat_lfo(void *st, float div)
{
    fbt_clean(st, 0);
    fbt_dry(st);
    fbt_set(st, "lfo.sync", 0, FB_LSYNC_BEAT);
    fbt_set(st, "lfo.division", 0, div);
    fbt_set(st, "lfo.shape", 0, FB_LFO_SINE);
    fbt_set(st, "lfo.amp", 0, 1);
    fbt_set(st, "amp.attack", 0, 0.001f);
}

static void test_lfo_beat(void)
{
    static float l[FBT_RATE * 2], r[FBT_RATE * 2];
    const double starts[3] = {0.0, 0.25, 0.6};
    for (int k = 0; k < 3; k++) {
        void *st = fbt_new();
        beat_lfo(st, 6); /* 1/4 */
        fb_engine.clock(st, (float)starts[k], 2.f); /* 120 BPM, the song at beat 0, 0.25, 0.6 */
        fb_engine.note_on(st, 0, 57, 100);
        fbt_render(st, l, r, FBT_RATE * 2);
        double mag = 0, p = trem_phase(l, 0.5, 1.5, 2.0, &mag);
        printf("        song at beat %.2f: LFO phase %.3f (want %.3f), depth %.3f\n", starts[k], p, starts[k], mag);
        CHECK(circ(p, starts[k]) < 0.02);
        CHECK(mag > 0.008);
        fbt_free(st);
    }
    /* 1/8 at 150 BPM: 5 Hz */
    void *st = fbt_new();
    beat_lfo(st, 9);
    fb_engine.clock(st, 0.f, 2.5f);
    fb_engine.note_on(st, 0, 57, 100);
    fbt_render(st, l, r, FBT_RATE * 2);
    double m5 = 0, m4 = 0;
    trem_phase(l, 0.0, 2.0, 5.0, &m5); /* whole periods of both */
    trem_phase(l, 0.0, 2.0, 4.0, &m4);
    printf("        1/8 at 150 BPM: at 5 Hz %.4f, at 4 Hz %.4f\n", m5, m4);
    CHECK(m5 > 5 * m4);
    /* Free ignores the clock */
    fbt_set(st, "lfo.sync", 0, FB_LSYNC_FREE);
    fbt_set(st, "lfo.rate", 0, 3.f);
    fbt_render(st, l, r, FBT_RATE * 2);
    double m3 = 0;
    trem_phase(l, 0.0, 2.0, 3.0, &m3);
    printf("        free at 3 Hz: %.4f\n", m3);
    CHECK(m3 > 0.008);
    fbt_free(st);
}

/* High-frequency share: the first difference's energy over the signal's. */
static double hf_share(const float *x, uint32_t n)
{
    double d = 0, e = 0;
    for (uint32_t i = 1; i < n; i++) {
        d += (double)(x[i] - x[i - 1]) * (x[i] - x[i - 1]);
        e += (double)x[i] * x[i];
    }
    return e > 0 ? sqrt(d / e) : 0;
}

/* Crush lowers the rate and the bits, but its steps are band-limited: it gets darker and
 * grittier, not a hiss on top of the mix (user, 2026-11-24: "way too sibilant"). */
static void test_crush_not_sibilant(void)
{
    static float l[FBT_RATE], r[FBT_RATE];
    double share[4];
    const float crush[4] = {0, 0.35f, 0.75f, 1};
    for (int k = 0; k < 4; k++) {
        void *st = fbt_new();
        fbt_dry(st);
        fbt_set(st, "fuzz.mix", 0, 1);
        fbt_set(st, "fuzz.drive", 0, 0.5f);
        fbt_set(st, "fuzz.tone", 0, 0.6f);
        fbt_set(st, "fuzz.crush", 0, crush[k]);
        fb_engine.note_on(st, 0, 48, 100);
        fb_engine.note_on(st, 0, 55, 100);
        fb_engine.note_on(st, 0, 63, 100);
        fbt_render(st, l, r, FBT_RATE);
        share[k] = hf_share(l + FBT_RATE / 4, FBT_RATE * 3 / 4);
        printf("        crush %.2f: hf share %.4f, rms %.3f\n", crush[k], share[k], fbt_rms(l + FBT_RATE / 4, FBT_RATE * 3 / 4));
        CHECK(fbt_all_finite(l, FBT_RATE));
        fbt_free(st);
    }
    for (int k = 1; k < 4; k++) CHECK(share[k] < share[0] * 1.25); /* no brighter than no crush */
    /* Tone, after the crush, darkens it further */
    void *st = fbt_new();
    fbt_dry(st);
    fbt_set(st, "fuzz.mix", 0, 1);
    fbt_set(st, "fuzz.drive", 0, 0.5f);
    fbt_set(st, "fuzz.crush", 0, 0.35f);
    fbt_set(st, "fuzz.tone", 0, 0.1f);
    fb_engine.note_on(st, 0, 48, 100);
    fbt_render(st, l, r, FBT_RATE);
    CHECK(hf_share(l + FBT_RATE / 4, FBT_RATE * 3 / 4) < share[1] * 0.7);
    fbt_free(st);
}

/* Vintage: voices go out of tune with each other (each chain its own "components"), the
 * highs soften; at 0 nothing changes. */
static void test_vintage(void)
{
    static float l[FBT_RATE], r[FBT_RATE];
    double dev[2][2], cen[2];
    for (int v = 0; v < 2; v++) {
        void *st = fbt_new();
        fbt_clean(st, 0);
        fbt_dry(st);
        fbt_set(st, "vintage", 0, (float)v);
        fb_engine.note_on(st, 0, 57, 100); /* chain 0: 220 Hz */
        fb_engine.note_on(st, 0, 64, 100); /* chain 1: 329.6 Hz */
        fbt_render(st, l, r, FBT_RATE);
        dev[v][0] = 1200 * log2(fbt_peak_hz(l + FBT_RATE / 4, FBT_RATE * 3 / 4, 200, 240, FBT_RATE) / 220.0);
        dev[v][1] = 1200 * log2(fbt_peak_hz(l + FBT_RATE / 4, FBT_RATE * 3 / 4, 310, 350, FBT_RATE) / 329.6276);
        cen[v] = fbt_centroid(l + FBT_RATE / 4, FBT_RATE / 2, 16000, FBT_RATE);
        CHECK(fbt_all_finite(l, FBT_RATE));
        fbt_free(st);
    }
    printf("        tuning (cents): vintage 0: %+.2f %+.2f; vintage 1: %+.2f %+.2f; centroid %.0f -> %.0f Hz\n",
           dev[0][0], dev[0][1], dev[1][0], dev[1][1], cen[0], cen[1]);
    CHECK(fabs(dev[0][0]) < 1 && fabs(dev[0][1]) < 1);
    CHECK(fabs(dev[1][0] - dev[1][1]) > 2);
    CHECK(cen[1] < cen[0]);
}

void run_sound_tests(void)
{
    RUN_TEST(test_lfo_beat);
    RUN_TEST(test_crush_not_sibilant);
    RUN_TEST(test_vintage);
    RUN_TEST(test_stereo_voice);
    RUN_TEST(test_multitimbral);
    RUN_TEST(test_dirt);
    RUN_TEST(test_detune);
    RUN_TEST(test_glitch_before_filter);
    RUN_TEST(test_patches);
}
