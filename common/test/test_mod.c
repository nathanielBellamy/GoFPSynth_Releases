/* test_mod.c - Audio-reactive modulation (gf_mod.h): the core on its own (bands, threshold,
 * hits, values), then through the engines: ducking on an input, a boost, block sizes, a muted
 * "ghost" part as the source, cycles, Formula Drum's hit sources. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "fb_engine.h"
#include "fb_test_util.h"
#include "fd_engine.h"
#include "gf_mod.h"
#include "gn_engine.h"
#include "test.h"

#define RATE 48000
#define SEC(x) ((uint32_t)((x) * RATE))

static float L[SEC(4)], R[SEC(4)], K[SEC(4)];

static void *eng_new(const synth_engine_t *e)
{
    void *st = aligned_alloc(64, (e->state_size + 63u) & ~(size_t)63u);
    e->init(st, RATE);
    return st;
}

static void set(const synth_engine_t *e, void *st, const char *key, int inst, float plain)
{
    const gf_param_t *p = gf_param_by_key(e->params, key);
    CHECK(p != NULL);
    if (p) e->set_param(st, (uint16_t)(p->id + (p->scope == GF_SCOPE_PART ? inst : 0)), plain);
}

/* Slot k (1-based) of part `inst` (or the master: inst < 0). */
static void slot(const synth_engine_t *e, void *st, int inst, int k, int src, int band, int dest, float amt, float att,
                 float rel, float thr)
{
    char key[40];
    const char *pfx = inst < 0 ? "master.mod" : "mod";
    int i = inst < 0 ? 0 : inst;
    snprintf(key, sizeof key, "%s%d.source", pfx, k), set(e, st, key, i, (float)src);
    snprintf(key, sizeof key, "%s%d.band", pfx, k), set(e, st, key, i, (float)band);
    snprintf(key, sizeof key, "%s%d.dest", pfx, k), set(e, st, key, i, (float)dest);
    snprintf(key, sizeof key, "%s%d.amount", pfx, k), set(e, st, key, i, amt);
    snprintf(key, sizeof key, "%s%d.attack", pfx, k), set(e, st, key, i, att);
    snprintf(key, sizeof key, "%s%d.release", pfx, k), set(e, st, key, i, rel);
    snprintf(key, sizeof key, "%s%d.thresh", pfx, k), set(e, st, key, i, thr);
}

/* A kick every 0.5 s: 60 ms of 60 Hz, decaying, then nothing. */
static void make_kick(float *x, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t t = i % SEC(0.5);
        x[i] = t < SEC(0.06) ? 0.9f * expf(-(float)t / SEC(0.03)) * sinf(6.2831853f * 60.f * (float)t / RATE) : 0.f;
    }
}

/* Renders n frames in blocks of `block`, In 1 = in (or none), through engine->audio_in like a host. */
static void render(const synth_engine_t *e, void *st, const float *in, uint32_t n, uint32_t block)
{
    for (uint32_t pos = 0; pos < n; pos += block) {
        uint32_t m = n - pos < block ? n - pos : block;
        if (in) {
            const float *ptr[2 * GF_MOD_INS] = {in + pos, in + pos};
            e->audio_in(st, ptr, m);
        }
        /* two render calls a block, like gf_host splitting at an event */
        uint32_t half = m / 3;
        e->render(st, L + pos, R + pos, half);
        e->render(st, L + pos + half, R + pos + half, m - half);
        if (in) e->audio_in(st, NULL, 0);
    }
}

static double rms_at(const float *x, double from, double len) { return fbt_rms(x + SEC(from), SEC(len)); }

static int dest_index(const char *const *names, int n, const char *name)
{
    for (int i = 0; i < n; i++)
        if (strcmp(names[i], name) == 0) return i;
    CHECK(0);
    return 0;
}

/* ---- the core ---- */
static gf_mod_t M;
static float ROWS[GF_PARTS + 1][GF_MOD_NROWS];

static void core_slot(int part, int k, int src, int band, int dest, float amt, float att, float rel, float thr)
{
    float *s = ROWS[part] + k * GF_MOD_ROWS;
    s[GF_MOD_R_SOURCE] = (float)src, s[GF_MOD_R_BAND] = (float)band, s[GF_MOD_R_DEST] = (float)dest;
    s[GF_MOD_R_AMOUNT] = amt, s[GF_MOD_R_ATTACK] = att, s[GF_MOD_R_RELEASE] = rel, s[GF_MOD_R_THRESH] = thr;
}

static void core_new(void)
{
    memset(ROWS, 0, sizeof ROWS);
    gf_mod_init(&M, RATE, 32, &fd_params, fd_mod_dest_keys, FD_MOD_NDEST, fd_mod_mdest_keys, FD_MOD_NMDEST);
}

static void core_tick(void)
{
    const float *rp[GF_PARTS + 1];
    for (int p = 0; p <= GF_PARTS; p++) rp[p] = ROWS[p];
    gf_mod_tick(&M, rp);
}

/* Runs `in` (In 1) through in control periods; returns part 0 slot 0's last envelope. */
static float core_run(const float *in, uint32_t n)
{
    const float *ptr[2 * GF_MOD_INS] = {in, in};
    gf_mod_audio_in(&M, ptr, n);
    for (uint32_t pos = 0; pos + 32 <= n; pos += 32) {
        core_tick();
        gf_mod_advance(&M, 32);
    }
    gf_mod_audio_in(&M, NULL, 0);
    return M.env[0][0].env;
}

static void sine(float *x, uint32_t n, float hz, float amp)
{
    for (uint32_t i = 0; i < n; i++) x[i] = amp * sinf(6.2831853f * hz * (float)i / RATE);
}

static void test_mod_bands(void)
{
    sine(K, SEC(0.5), 60.f, 0.9f);
    core_new();
    core_slot(0, 0, GF_MOD_SRC_IN, GF_MOD_BAND_LOW, 0, -1.f, 0.001f, 0.05f, -30.f);
    CHECK(core_run(K, SEC(0.5)) > 0.9f); /* the kick's thump: low band */
    core_new();
    core_slot(0, 0, GF_MOD_SRC_IN, GF_MOD_BAND_HIGH, 0, -1.f, 0.001f, 0.05f, -30.f);
    CHECK(core_run(K, SEC(0.5)) < 0.05f); /* ... not in the highs */
    sine(K, SEC(0.5), 9000.f, 0.9f);
    core_new();
    core_slot(0, 0, GF_MOD_SRC_IN, GF_MOD_BAND_LOW, 0, -1.f, 0.001f, 0.05f, -30.f);
    CHECK(core_run(K, SEC(0.5)) < 0.05f); /* a hat: not in the lows */
    core_new();
    core_slot(0, 0, GF_MOD_SRC_IN, GF_MOD_BAND_HIGH, 0, -1.f, 0.001f, 0.05f, -30.f);
    CHECK(core_run(K, SEC(0.5)) > 0.9f);
    CHECK(M.meter[0] > 0.8f && M.meter[1] == 0.f); /* the input meter sees it */
}

static void test_mod_threshold(void)
{
    sine(K, SEC(0.3), 1000.f, 0.01f); /* -40 dB */
    core_new();
    core_slot(0, 0, GF_MOD_SRC_IN, GF_MOD_BAND_FULL, 0, -1.f, 0.001f, 0.05f, -30.f);
    CHECK(core_run(K, SEC(0.3)) == 0.f);
    CHECK(!gf_mod_on(&M, 0));
    sine(K, SEC(0.3), 1000.f, 0.5f); /* -6 dB: threshold + 24 */
    CHECK(core_run(K, SEC(0.3)) > 0.95f);
    CHECK(gf_mod_on(&M, 0));
    CHECK_NEAR(M.off[0][0], -M.env[0][0].env, 1e-6);
    /* garbage in: ignored */
    for (uint32_t i = 0; i < SEC(0.1); i++) K[i] = (i & 1) ? NAN : INFINITY;
    core_new();
    core_slot(0, 0, GF_MOD_SRC_IN, GF_MOD_BAND_FULL, 0, -1.f, 0.001f, 0.05f, -30.f);
    float env = core_run(K, SEC(0.1));
    CHECK(env == env && env == 0.f);
}

static void test_mod_release_and_hits(void)
{
    core_new();
    /* a hit: held at its velocity for the attack, then released */
    core_slot(3, 1, GF_MOD_SRC_HIT + 2, 0, 0, -1.f, 0.005f, 0.1f, -30.f);
    gf_mod_hit(&M, 2, 0.8f);
    float top = 0.f;
    for (int i = 0; i < (int)(0.006f * RATE / 32); i++) {
        core_tick();
        if (M.env[3][1].env > top) top = M.env[3][1].env;
    }
    CHECK(top > 0.75f && top <= 0.8f + 1e-6f);
    for (int i = 0; i < (int)(0.1f * RATE / 32); i++) core_tick();
    CHECK(M.env[3][1].env < 0.06f); /* ~95 % down after the release time */
    for (int i = 0; i < (int)(0.5f * RATE / 32); i++) core_tick();
    CHECK(M.env[3][1].env == 0.f && !gf_mod_on(&M, 3));
    /* a source switched off lets go at once */
    gf_mod_hit(&M, 2, 1.f);
    core_tick();
    CHECK(gf_mod_on(&M, 3));
    core_slot(3, 1, GF_MOD_SRC_OFF, 0, 0, -1.f, 0.005f, 0.1f, -30.f);
    core_tick();
    CHECK(!gf_mod_on(&M, 3) && M.env[3][1].env == 0.f);
}

static void test_mod_values(void)
{
    const gf_param_t *lev = gf_param_by_key(&fd_params, "part.level");
    const gf_param_t *cut = gf_param_by_key(&fd_params, "track.cutoff");
    const gf_param_t *pan = gf_param_by_key(&fd_params, "part.pan");
    CHECK_NEAR(gf_mod_apply(lev, 0.f, -1.f), lev->min, 1e-6);      /* cut to silence */
    CHECK_NEAR(gf_mod_apply(lev, 0.f, -0.5f), -6.0206, 1e-3);      /* half the gain */
    CHECK_NEAR(gf_mod_apply(lev, 0.f, 1.f), 6.0206, 1e-3);         /* twice */
    CHECK_NEAR(gf_mod_apply(lev, 6.f, 1.f), 12.0206, 1e-3);        /* past the fader's top */
    CHECK_NEAR(gf_mod_apply(lev, lev->min, 1.f), lev->min, 1e-6);  /* silence stays silent */
    CHECK_NEAR(gf_mod_apply(cut, 18000.f, -1.f), 30.f, 1e-2);      /* along its curve */
    CHECK_NEAR(gf_mod_apply(cut, 30.f, 0.5f), sqrtf(30.f * 18000.f), 1.f);
    CHECK_NEAR(gf_mod_apply(pan, 0.f, 0.5f), 1.f, 1e-5);           /* normalized: half the travel */
    CHECK_NEAR(gf_mod_apply(pan, 0.f, -2.f), -1.f, 1e-6);          /* clamped */
    CHECK_NEAR(gf_mod_apply(pan, 0.3f, 0.f), 0.3f, 1e-9);
}

/* ---- through the engines ---- */

/* Fuzz Buck, a held pad on Part 1; In 1 = the kick. */
static void *pad(int dest, float amt, float rel)
{
    void *st = fbt_new();
    fbt_dry(st);
    fbt_set(st, "amp.attack", 0, 0.001f);
    fbt_set(st, "amp.sustain", 0, 1.f);
    fbt_set(st, "lfo.amp", 0, 0.f);
    fbt_set(st, "stereo.motion", 0, 0.f);
    fbt_set(st, "drift", 0, 0.f);
    slot(&fb_engine, st, 0, 1, GF_MOD_SRC_IN, GF_MOD_BAND_LOW, dest, amt, 0.001f, rel, -30.f);
    fb_engine.note_on(st, 0, 48, 100);
    return st;
}

static void test_mod_duck(void)
{
    int level = dest_index(fb_mod_dest_names, FB_MOD_NDEST, "Level");
    static float A[SEC(2)]; /* the unmodulated sound, to compare in the same window */
    make_kick(K, SEC(2));
    void *st = pad(level, 0.f, 0.05f);
    fbt_set(st, "part.level", 0, -12.f); /* room to boost under the limiter */
    render(&fb_engine, st, K, SEC(2), 256);
    memcpy(A, L, sizeof A);
    double base = rms_at(A, 1.004, 0.016);
    fbt_free(st);

    st = pad(level, -1.f, 0.05f);
    fbt_set(st, "part.level", 0, -12.f);
    render(&fb_engine, st, K, SEC(2), 256);
    double hit = rms_at(L, 1.004, 0.016);
    printf("        duck -100 %%: %.4f on the kick (%.4f unmodulated)\n", hit, base);
    CHECK(base > 0.01 && hit < base * 0.1);
    CHECK(fabs(rms_at(L, 1.3, 0.15) - rms_at(A, 1.3, 0.15)) < 0.02 * rms_at(A, 1.3, 0.15)); /* back between kicks */
    fbt_free(st);

    st = pad(level, 1.f, 0.05f); /* +100 %: twice as loud */
    fbt_set(st, "part.level", 0, -12.f);
    render(&fb_engine, st, K, SEC(2), 256);
    hit = rms_at(L, 1.004, 0.016);
    printf("        boost +100 %%: %.4f on the kick (%.4f unmodulated)\n", hit, base);
    CHECK(hit > base * 1.8 && hit < base * 2.05);
    CHECK(fbt_peak(L, SEC(2)) <= 1.0);
    fbt_free(st);

    st = pad(level, -1.f, 0.05f); /* no input: exactly the unmodulated sound */
    fbt_set(st, "part.level", 0, -12.f);
    render(&fb_engine, st, NULL, SEC(2), 256);
    CHECK(memcmp(A, L, sizeof A) == 0);
    fbt_free(st);

    st = pad(dest_index(fb_mod_dest_names, FB_MOD_NDEST, "Cutoff"), -1.f, 0.05f); /* darker on the kick */
    fbt_set(st, "part.level", 0, -12.f);
    render(&fb_engine, st, K, SEC(2), 256);
    double c_hit = fbt_centroid(L + SEC(1.004), SEC(0.016), 20000, RATE), c_base = fbt_centroid(A + SEC(1.004), SEC(0.016), 20000, RATE);
    printf("        cutoff -100 %%: centroid %.0f Hz on the kick (%.0f unmodulated)\n", c_hit, c_base);
    CHECK(c_hit < c_base * 0.7);
    fbt_free(st);
}

/* Any block size renders the same samples (inputs are read as they're rendered). */
static void test_mod_block_sizes(void)
{
    static float A[SEC(1)];
    make_kick(K, SEC(1));
    int level = dest_index(fb_mod_dest_names, FB_MOD_NDEST, "Level");
    void *st = pad(level, -0.7f, 0.1f);
    render(&fb_engine, st, K, SEC(1), 4096);
    memcpy(A, L, sizeof A);
    fbt_free(st);
    st = pad(level, -0.7f, 0.1f);
    render(&fb_engine, st, K, SEC(1), 37);
    CHECK(memcmp(A, L, sizeof A) == 0);
    fbt_free(st);
}

/* A muted part ducks another (the ghost kick), and two parts ducking each other stay finite. */
static void test_mod_part_source(void)
{
    int level = dest_index(fb_mod_dest_names, FB_MOD_NDEST, "Level");
    void *st = fbt_new();
    fbt_dry(st);
    fbt_set(st, "part.on", 1, 1.f);
    fbt_set(st, "part.mute", 1, 1.f); /* Part 2: the ghost kick, muted */
    for (int p = 0; p < 2; p++) {
        fbt_set(st, "amp.sustain", p, 1.f), fbt_set(st, "lfo.amp", p, 0.f);
        fbt_set(st, "stereo.motion", p, 0.f), fbt_set(st, "drift", p, 0.f);
    }
    fbt_set(st, "amp.release", 1, 0.01f);
    fbt_set(st, "osc.octave", 1, -2.f);
    slot(&fb_engine, st, 0, 1, GF_MOD_SRC_PART + 1, GF_MOD_BAND_FULL, level, -1.f, 0.001f, 0.05f, -50.f);
    fb_engine.note_on(st, 0, 60, 100);
    fb_engine.render(st, L, R, SEC(1));
    double before = fbt_rms(L + SEC(0.8), SEC(0.2));
    fb_engine.note_on(st, 1, 36, 127);
    fb_engine.render(st, L, R, SEC(0.2));
    double during = fbt_rms(L + SEC(0.05), SEC(0.1));
    fb_engine.note_off(st, 1, 36);
    fb_engine.render(st, L, R, SEC(1));
    double after = fbt_rms(L + SEC(0.8), SEC(0.2));
    printf("        ghost kick: %.4f before, %.4f during, %.4f after\n", before, during, after);
    CHECK(during < before * 0.1);
    CHECK(after > before * 0.8);
    /* the cycle: Part 2 ducks on Part 1 as well, both unmuted */
    fbt_set(st, "part.mute", 1, 0.f);
    slot(&fb_engine, st, 1, 1, GF_MOD_SRC_PART + 0, GF_MOD_BAND_FULL, level, -1.f, 0.001f, 0.05f, -40.f);
    fb_engine.note_on(st, 1, 36, 127);
    fb_engine.render(st, L, R, SEC(1));
    CHECK(fbt_all_finite(L, SEC(1)) && fbt_subnormals(L, SEC(1)) == 0);
    fbt_free(st);
}

/* The master's slots, and Gnomerheim: In 1 -> master volume ducks the whole mix. */
static void test_mod_master(void)
{
    make_kick(K, SEC(2));
    void *st = eng_new(&gn_engine);
    set(&gn_engine, st, "amp.attack", 0, 0.001f);
    set(&gn_engine, st, "amp.sustain", 0, 1.f);
    slot(&gn_engine, st, -1, 2, GF_MOD_SRC_IN, GF_MOD_BAND_FULL, 0, -1.f, 0.001f, 0.05f, -30.f);
    gn_engine.note_on(st, 0, 48, 100);
    render(&gn_engine, st, K, SEC(2), 512);
    double hit = rms_at(L, 1.004, 0.016), gap = rms_at(L, 1.3, 0.15);
    printf("        master duck: %.4f on the kick, %.4f between\n", hit, gap);
    CHECK(gap > 0.01 && hit < gap * 0.1);
    float ex[GF_MOD_EX_COUNT];
    CHECK_EQ(gn_engine.status_ex(st, ex, GF_MOD_EX_COUNT), GF_MOD_EX_COUNT);
    CHECK(ex[GF_MOD_EX_IN] > 0.f || ex[GF_MOD_EX_IN] == 0.f); /* a level, decaying */
    free(st);
}

/* Formula Drum: track 2 ducks on track 1's hits (a muted ghost kick still hits). */
static void test_mod_fd_hits(void)
{
    double out[2];
    for (int k = 0; k < 2; k++) {
        void *st = eng_new(&fd_engine);
        set(&fd_engine, st, "part.mute", 0, 1.f);
        if (k) slot(&fd_engine, st, 1, 1, GF_MOD_SRC_HIT + 0, 0, 0, -1.f, 0.003f, 0.2f, -30.f);
        fd_engine.note_on(st, 0, 60, 127);
        fd_engine.render(st, L, R, 64); /* the hit lands; the next period ducks */
        fd_engine.note_on(st, 1, 60, 127);
        fd_engine.render(st, L, R, SEC(0.1));
        out[k] = fbt_rms(L, SEC(0.03));
        float ex[FD_EX_COUNT];
        fd_engine.status_ex(st, ex, FD_EX_COUNT);
        if (k) CHECK(ex[FD_EX_MOD + GF_MOD_EX_ENV + 1 * GF_MOD_SLOTS + 0] > 0.f);
        free(st);
    }
    printf("        hit duck: %.4f plain, %.4f ducked\n", out[0], out[1]);
    CHECK(out[0] > 0.01 && out[1] < out[0] * 0.25);
}


/* ---- copy outputs ("part.output": a pre-fader copy to Out 2..8, the part stays in Main) ---- */
static float O[2 * GF_AUX_OUTS][SEC(1)];

static void render_outs(const synth_engine_t *e, void *st, uint32_t n, uint32_t block)
{
    for (uint32_t pos = 0; pos < n; pos += block) {
        uint32_t m = n - pos < block ? n - pos : block;
        float *ptr[2 * GF_AUX_OUTS];
        for (int k = 0; k < 2 * GF_AUX_OUTS; k++) ptr[k] = O[k] + pos;
        ptr[2 * 3 + 1] = NULL; /* Out 5 R: not connected */
        e->audio_out(st, ptr, m);
        uint32_t half = m / 3;
        e->render(st, L + pos, R + pos, half);
        e->render(st, L + pos + half, R + pos + half, m - half);
        e->audio_out(st, NULL, 0);
    }
}

static void *two_parts(int copy1, bool mute1)
{
    void *st = fbt_new();
    fbt_dry(st);
    for (int p = 0; p < 2; p++) {
        fbt_set(st, "amp.sustain", p, 1.f), fbt_set(st, "stereo.motion", p, 0.f), fbt_set(st, "drift", p, 0.f);
        fbt_set(st, "part.on", p, 1.f);
    }
    fbt_set(st, "part.output", 1, (float)copy1);
    fbt_set(st, "part.mute", 1, mute1 ? 1.f : 0.f);
    fbt_set(st, "part.level", 1, -20.f); /* the copy is pre-fader: not this quiet */
    fb_engine.note_on(st, 0, 60, 100);
    fb_engine.note_on(st, 1, 40, 100);
    return st;
}

static void test_out_copy(void)
{
    static float A[SEC(1)];
    void *st = two_parts(0, false); /* no copy: Main as always, the outputs silent */
    render_outs(&fb_engine, st, SEC(1), 512);
    memcpy(A, L, sizeof A);
    CHECK(fbt_peak(O[0], SEC(1)) == 0.0 && fbt_peak(O[2], SEC(1)) == 0.0);
    fbt_free(st);

    st = two_parts(1, false); /* Part 2 -> Out 2: Main unchanged, Out 2 has Part 2 */
    render_outs(&fb_engine, st, SEC(1), 512);
    CHECK(memcmp(A, L, sizeof A) == 0);
    double copy = fbt_rms(O[0] + SEC(0.5), SEC(0.4)), mainr = fbt_rms(L + SEC(0.5), SEC(0.4));
    printf("        copy out: Out 2 rms %.4f (Main %.4f)\n", copy, mainr);
    CHECK(copy > 0.02 && fbt_rms(O[1] + SEC(0.5), SEC(0.4)) > 0.02);
    for (int k = 2; k < 2 * GF_AUX_OUTS; k++) CHECK(fbt_peak(O[k], SEC(1)) == 0.0); /* nothing elsewhere */
    /* pre-fader: Part 2 alone in Main at 0 dB would be the copy */
    void *solo = two_parts(1, false);
    fbt_set(solo, "part.level", 1, 0.f);
    fbt_set(solo, "part.on", 0, 0.f);
    render_outs(&fb_engine, solo, SEC(1), 512);
    CHECK(fabs(fbt_rms(O[0] + SEC(0.5), SEC(0.4)) - copy) < copy * 0.01);
    CHECK(fabs(fbt_rms(L + SEC(0.5), SEC(0.4)) - copy) < copy * 0.05);
    fbt_free(solo);
    fbt_free(st);

    st = two_parts(1, true); /* muted: still copied (a ghost kick keys another instance) */
    render_outs(&fb_engine, st, SEC(1), 512);
    CHECK(fabs(fbt_rms(O[0] + SEC(0.5), SEC(0.4)) - copy) < copy * 0.01);
    fbt_free(st);

    static float B[SEC(1)]; /* any block size: the same copy */
    st = two_parts(4, false);
    render_outs(&fb_engine, st, SEC(1), 4096);
    memcpy(B, O[6], sizeof B);
    fbt_free(st);
    st = two_parts(4, false);
    render_outs(&fb_engine, st, SEC(1), 37);
    CHECK(memcmp(B, O[6], sizeof B) == 0 && fbt_rms(B, SEC(1)) > 0.01);
    fbt_free(st);
}

/* Formula Drum: the kick's track to Out 2 (and Gnomerheim's engine answers too). */
static void test_out_copy_engines(void)
{
    void *st = eng_new(&fd_engine);
    set(&fd_engine, st, "part.output", 0, 1.f);
    fd_engine.note_on(st, 0, 60, 127);
    render_outs(&fd_engine, st, SEC(0.2), 256);
    double kick = fbt_rms(O[0], SEC(0.2));
    fd_engine.note_on(st, 1, 60, 127); /* the snare: Main only */
    render_outs(&fd_engine, st, SEC(0.2), 256);
    printf("        Formula Drum Out 2: kick %.4f, then %.5f while the snare plays\n", kick, fbt_rms(O[0], SEC(0.2)));
    CHECK(kick > 0.02 && fbt_rms(O[0], SEC(0.2)) < kick * 0.2 && fbt_rms(L, SEC(0.2)) > 0.02);
    free(st);
    st = eng_new(&gn_engine);
    set(&gn_engine, st, "part.output", 0, 7.f); /* Out 8 */
    gn_engine.note_on(st, 0, 48, 100);
    render_outs(&gn_engine, st, SEC(0.5), 512);
    CHECK(fbt_rms(O[12], SEC(0.5)) > 0.01 && fbt_peak(O[0], SEC(0.5)) == 0.0);
    free(st);
}

void run_mod_tests(void)
{
    RUN_TEST(test_mod_bands);
    RUN_TEST(test_mod_threshold);
    RUN_TEST(test_mod_release_and_hits);
    RUN_TEST(test_mod_values);
    RUN_TEST(test_mod_duck);
    RUN_TEST(test_mod_block_sizes);
    RUN_TEST(test_mod_part_source);
    RUN_TEST(test_mod_master);
    RUN_TEST(test_mod_fd_hits);
    RUN_TEST(test_out_copy);
    RUN_TEST(test_out_copy_engines);
}
