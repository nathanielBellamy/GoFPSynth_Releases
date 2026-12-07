/* test_conformance.c - What every family engine must do (gf_engine.h's contract), run on each:
 * its table is valid, every setting stores what it's given, random settings and notes never make
 * NaN / denormals / overs, a hard all-off is silence, voices end after release, any block sizes
 * give the same samples, a re-init at another rate keeps working, enable / mute / solo / solo safe
 * follow the mixer rules (gf_mix.h), part nudge delays a part's MIDI to the sample (gf_nudge.h). */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "fb_engine.h"
#include "fd_engine.h"
#include "gf_dsp.h"
#include "gf_nudge.h"
#include "gn_engine.h"
#include "test.h"

#define RATE 48000
#define N (RATE * 2)
static float L[N], R[N], L2[N], R2[N];

static void *make(const synth_engine_t *e, float rate)
{
    void *st = aligned_alloc(16, (e->state_size + 15u) & ~(size_t)15u);
    e->init(st, rate);
    return st;
}

static bool finite_ok(const float *x, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        if (!isfinite(x[i]) || fabsf(x[i]) > 1.f || fpclassify(x[i]) == FP_SUBNORMAL) return false;
    return true;
}

static double rms(const float *x, uint32_t n)
{
    double s = 0;
    for (uint32_t i = 0; i < n; i++) s += (double)x[i] * x[i];
    return sqrt(s / n);
}

/* Parts 0 and 1 play a chord each, with these mutes / solos (bit p = part p); the first second. */
static void play_mix_safe(const synth_engine_t *e, void *st, unsigned mute, unsigned solo, unsigned safe, float *l,
                          float *r)
{
    const gf_param_t *pm = gf_param_by_key(e->params, "part.mute"), *ps = gf_param_by_key(e->params, "part.solo"),
                     *pf = gf_param_by_key(e->params, "part.safe");
    e->init(st, RATE);
    for (uint8_t p = 0; p < GF_PARTS; p++) {
        e->set_param(st, (uint16_t)(pm->id + p), (float)((mute >> p) & 1u));
        e->set_param(st, (uint16_t)(ps->id + p), (float)((solo >> p) & 1u));
        e->set_param(st, (uint16_t)(pf->id + p), (float)((safe >> p) & 1u));
    }
    e->note_on(st, 0, 48, 100), e->note_on(st, 0, 55, 100);
    e->note_on(st, 1, 67, 100), e->note_on(st, 1, 72, 100);
    e->render(st, l, r, RATE);
}

static void play_mix(const synth_engine_t *e, void *st, unsigned mute, unsigned solo, float *l, float *r)
{
    play_mix_safe(e, st, mute, solo, 0, l, r);
}

static bool same(const float *a, const float *b) { return memcmp(a, b, RATE * sizeof(float)) == 0; }

/* What differs between engines: a drum machine's hits end by themselves (one-shots), and all its
 * tracks are enabled out of the box (a kit). */
typedef struct {
    bool oneshot, all_on;
} opts_t;

/* Standard mixer rules (gf_mix.h): solo = muting the others, several solos add up, solo wins over mute. */
static void conform_mix(const synth_engine_t *e, opts_t o)
{
    const gf_param_t *pm = gf_param_by_key(e->params, "part.mute"), *ps = gf_param_by_key(e->params, "part.solo"),
                     *pf = gf_param_by_key(e->params, "part.safe"), *po = gf_param_by_key(e->params, "part.on");
    CHECK(pm && ps && pf && po && ps->scope == GF_SCOPE_PART && ps->kind == GF_KIND_TOGGLE);
    if (!pm || !ps || !pf || !po) return;
    /* Parts 1, 2 enabled by default, the rest off (a drum machine: all of them) */
    for (uint8_t p = 0; p < GF_PARTS; p++) CHECK_EQ(gf_param_default(po, p), p < GF_DEFAULT_PARTS || o.all_on ? 1.f : 0.f);
    void *st = make(e, RATE);
    play_mix(e, st, 0x1, 0, L, R); /* part 1 muted: only part 2 */
    play_mix(e, st, 0, 0x2, L2, R2); /* part 2 soloed: the same */
    CHECK(rms(L, RATE) > 1e-3 && same(L, L2) && same(R, R2));
    play_mix(e, st, 0, 0x8, L2, R2); /* a silent part soloed: nothing */
    CHECK(rms(L2, RATE) == 0 && rms(R2, RATE) == 0);
    play_mix(e, st, 0, 0x2, L, R);
    play_mix(e, st, 0x2, 0x2, L2, R2); /* muted and soloed: heard (solo wins) */
    CHECK(rms(L, RATE) > 1e-3 && same(L, L2) && same(R, R2));
    play_mix(e, st, 0, 0, L, R); /* both soloed: both, like none soloed */
    play_mix(e, st, 0, 0x3, L2, R2);
    CHECK(rms(L, RATE) > 1e-3 && same(L, L2) && same(R, R2));
    /* un-solo while playing: part 1 comes back (held notes; one-shots: its next hit) */
    play_mix(e, st, 0, 0x2, L, R);
    e->set_param(st, (uint16_t)(ps->id + 1), 0.f);
    e->set_param(st, (uint16_t)(pm->id + 1), 1.f);
    if (o.oneshot) e->note_on(st, 0, 48, 100);
    e->render(st, L, R, RATE / 2);
    CHECK(rms(L + RATE / 4, RATE / 4) > 1e-3 || (o.oneshot && rms(L, RATE / 4) > 1e-3));
    /* solo safe: Part 1 safe, Part 2 soloed: both heard, like nothing soloed */
    play_mix(e, st, 0, 0, L, R);
    play_mix_safe(e, st, 0, 0x2, 0x1, L2, R2);
    CHECK(same(L, L2) && same(R, R2));
    play_mix_safe(e, st, 0x1, 0x2, 0x1, L2, R2); /* safe, but muted: muted */
    play_mix(e, st, 0x1, 0, L, R);
    CHECK(same(L, L2) && same(R, R2));
    /* a disabled part: its notes start nothing, and disabling a playing part frees its voices */
    gf_engine_status_t s;
    e->init(st, RATE);
    e->set_param(st, (uint16_t)(po->id + 2), 0.f); /* Part 3 off (the default, but for a drum machine) */
    e->note_on(st, 2, 60, 100);
    e->render(st, L, R, 256);
    e->status(st, &s);
    CHECK_EQ(s.part_voices[2], 0);
    CHECK_EQ(s.chains_used, 0);
    e->note_on(st, 0, 60, 100);
    e->note_on(st, 1, 64, 100);
    e->render(st, L, R, 4096);
    e->set_param(st, po->id, 0.f); /* Part 1 off, mid-note */
    e->render(st, L, R, 4096);      /* a short fade */
    e->status(st, &s);
    CHECK_EQ(s.part_voices[0], 0);
    CHECK(s.part_voices[1] > 0);
    CHECK(finite_ok(L, 4096) && finite_ok(R, 4096));
    e->note_on(st, 0, 62, 100); /* ignored */
    e->render(st, L, R, 256);
    e->status(st, &s);
    CHECK_EQ(s.part_voices[0], 0);
    free(st);
}

static uint32_t onset(const float *x, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        if (x[i] != 0.f) return i;
    return n;
}

/* Part nudge (an engine with "part.nudge"): the part's MIDI arrives that much late, to the sample,
 * whatever the block sizes; on and off alike, in order even when the nudge changes in between;
 * all-off and disabling the part forget what's queued; a full queue still plays everything. */
static void conform_nudge(const synth_engine_t *e)
{
    const gf_param_t *pn = gf_param_by_key(e->params, "part.nudge");
    if (!pn) return;
    CHECK(pn->scope == GF_SCOPE_PART && pn->min == 0.f && pn->max == GF_NUDGE_MAX && pn->def == 0.f);
    const uint32_t d = RATE / 100; /* 10 ms */
    void *st = make(e, RATE);
    e->note_on(st, 0, 60, 100);
    e->render(st, L, R, RATE / 4);
    uint32_t a0 = onset(L, RATE / 4);
    CHECK(a0 < 64);
    e->init(st, RATE);
    e->set_param(st, (uint16_t)(pn->id + 0), 0.01f);
    e->note_on(st, 0, 60, 100);
    e->note_on(st, 1, 67, 100); /* part 2: not nudged, plays now */
    e->render(st, L, R, RATE / 4);
    CHECK(onset(L, RATE / 4) < 64);
    e->init(st, RATE);
    e->set_param(st, (uint16_t)(pn->id + 0), 0.01f);
    e->note_on(st, 0, 60, 100);
    e->render(st, L, R, RATE / 4);
    CHECK_EQ(onset(L, RATE / 4), a0 + d);
    /* the same in odd block sizes, with the note-on arriving mid-way */
    void *b = make(e, RATE);
    e->init(st, RATE);
    e->set_param(st, (uint16_t)(pn->id + 0), 0.0123f), e->set_param(b, (uint16_t)(pn->id + 0), 0.0123f);
    e->render(st, L, R, 100), e->render(b, L2, R2, 100);
    e->note_on(st, 0, 48, 90), e->note_on(b, 0, 48, 90);
    e->render(st, L + 100, R + 100, RATE / 2);
    for (uint32_t pos = 100, k = 0; pos < RATE / 2 + 100; k++) {
        uint32_t n = (uint32_t[]){1, 13, 64, 500, 32, 7}[k % 6];
        if (pos + n > RATE / 2 + 100) n = RATE / 2 + 100 - pos;
        e->render(b, L2 + pos, R2 + pos, n);
        pos += n;
    }
    CHECK(memcmp(L, L2, (RATE / 2 + 100) * sizeof(float)) == 0);
    /* a note shorter than the nudge still plays (its note-off is delayed too), late, and ends */
    gf_engine_status_t s;
    e->init(st, RATE);
    e->set_param(st, (uint16_t)(pn->id + 0), 0.02f);
    e->note_on(st, 0, 60, 100);
    e->render(st, L, R, d / 2);
    e->note_off(st, 0, 60);
    e->render(st, L + d / 2, R + d / 2, RATE / 4 - d / 2);
    CHECK_EQ(onset(L, RATE / 4), a0 + 2 * d);
    for (int i = 0; i < 20; i++) e->render(st, L, R, RATE / 2);
    e->status(st, &s);
    CHECK_EQ(s.part_voices[0], 0);
    /* the nudge shrinks with the note-on still queued: its note-off waits behind it (no hung note) */
    e->init(st, RATE);
    e->set_param(st, (uint16_t)(pn->id + 0), 0.03f);
    e->note_on(st, 0, 60, 100);
    e->set_param(st, (uint16_t)(pn->id + 0), 0.f);
    e->note_off(st, 0, 60);
    e->render(st, L, R, RATE / 4);
    CHECK(onset(L, RATE / 4) >= 3 * d);
    for (int i = 0; i < 20; i++) e->render(st, L, R, RATE / 2);
    e->status(st, &s);
    CHECK_EQ(s.part_voices[0], 0);
    /* a hard all-off forgets the queue; so does disabling the part */
    e->init(st, RATE);
    e->set_param(st, (uint16_t)(pn->id + 0), 0.02f);
    e->note_on(st, 0, 60, 100);
    e->all_off(st, true);
    e->render(st, L, R, RATE / 4);
    CHECK_EQ(onset(L, RATE / 4), RATE / 4);
    const gf_param_t *po = gf_param_by_key(e->params, "part.on");
    e->note_on(st, 0, 60, 100);
    e->set_param(st, po->id, 0.f);
    e->set_param(st, po->id, 1.f);
    e->render(st, L, R, RATE / 4);
    CHECK_EQ(onset(L, RATE / 4), RATE / 4);
    /* more than the queue holds (the oldest goes early): nothing lost, nothing hangs */
    e->init(st, RATE);
    e->set_param(st, (uint16_t)(pn->id + 0), 0.05f);
    e->note_on(st, 0, 60, 100);
    for (int i = 0; i < GF_NUDGE_Q + 40; i++) e->cc(st, 0, 1, (uint8_t)(i % 128));
    e->note_off(st, 0, 60);
    e->render(st, L, R, RATE / 4);
    CHECK(onset(L, RATE / 4) < 64); /* pushed out by the flood */
    CHECK(finite_ok(L, RATE / 4));
    for (int i = 0; i < 20; i++) e->render(st, L, R, RATE / 2);
    e->status(st, &s);
    CHECK_EQ(s.part_voices[0], 0);
    free(st);
    free(b);
}

static void conform(const synth_engine_t *e, opts_t o)
{
    printf("        engine \"%s\": %zu bytes of state, %zu settings\n", e->name, e->state_size, e->params->count);
    char why[96] = "";
    CHECK(gf_param_table_valid(e->params, why, sizeof why));
    void *st = make(e, RATE);
    /* every instance stores (clamped) what it's given */
    bool stores = true;
    for (size_t i = 0; i < e->params->count; i++) {
        const gf_param_t *p = &e->params->params[i];
        for (uint8_t k = 0; k < gf_param_instances(p); k++) {
            float v = gf_param_to_plain(p, 0.37);
            e->set_param(st, (uint16_t)(p->id + k), v);
            stores &= fabsf(e->get_param(st, (uint16_t)(p->id + k)) - v) <= 1e-4f * (1 + fabsf(v));
        }
    }
    CHECK(stores);
    e->init(st, RATE);
    /* random everything */
    uint32_t rng = 99;
    for (uint32_t pos = 0; pos < N;) {
        for (int k = 0; k < 4; k++) {
            uint8_t part = (uint8_t)(gf_rng_next(&rng) % GF_PARTS), note = (uint8_t)(gf_rng_next(&rng) % 128);
            if (gf_rng_next(&rng) & 1) e->note_on(st, part, note, (uint8_t)(1 + gf_rng_next(&rng) % 127));
            else e->note_off(st, part, note);
        }
        for (int k = 0; k < 20; k++) {
            const gf_param_t *p = &e->params->params[gf_rng_next(&rng) % e->params->count];
            e->set_param(st, (uint16_t)(p->id + gf_rng_next(&rng) % gf_param_instances(p)),
                         gf_param_to_plain(p, gf_rng_uni(&rng)));
        }
        e->bend(st, (uint8_t)(gf_rng_next(&rng) % GF_PARTS), (int16_t)((int)(gf_rng_next(&rng) % 16384) - 8192));
        e->cc(st, (uint8_t)(gf_rng_next(&rng) % GF_PARTS), 1, (uint8_t)(gf_rng_next(&rng) % 128));
        uint32_t n = 1 + gf_rng_next(&rng) % 2000;
        if (pos + n > N) n = N - pos;
        e->render(st, L + pos, R + pos, n);
        pos += n;
    }
    CHECK(finite_ok(L, N) && finite_ok(R, N));
    CHECK(rms(L, N) > 1e-3);
    e->all_off(st, true);
    e->render(st, L, R, 512);
    gf_engine_status_t s;
    e->status(st, &s);
    CHECK_EQ(s.chains_used, 0);
    /* defaults: a note sounds, and ends after its release */
    e->init(st, RATE);
    e->note_on(st, 0, 60, 100);
    e->render(st, L, R, RATE / 2);
    CHECK(rms(L, RATE / 2) > 0.005);
    e->note_off(st, 0, 60);
    for (int i = 0; i < 20; i++) e->render(st, L, R, RATE / 2);
    e->status(st, &s);
    CHECK_EQ(s.chains_used, 0);
    /* block sizes don't matter */
    void *b = make(e, RATE);
    e->init(st, RATE);
    e->note_on(st, 1, 48, 90), e->note_on(b, 1, 48, 90);
    e->note_on(st, 1, 55, 90), e->note_on(b, 1, 55, 90);
    e->render(st, L, R, RATE);
    for (uint32_t pos = 0, k = 0; pos < RATE; k++) {
        uint32_t n = (uint32_t[]){1, 13, 64, 500, 32}[k % 5];
        if (pos + n > RATE) n = RATE - pos;
        e->render(b, L2 + pos, R2 + pos, n);
        pos += n;
    }
    CHECK(memcmp(L, L2, RATE * sizeof(float)) == 0 && memcmp(R, R2, RATE * sizeof(float)) == 0);
    /* another rate */
    e->init(st, 96000.f);
    e->note_on(st, 0, 69, 100);
    e->render(st, L, R, N);
    CHECK(finite_ok(L, N) && rms(L, N) > 0.005);
    free(st);
    free(b);
    conform_mix(e, o);
    conform_nudge(e);
}

static void test_conformance_supersaw(void) { conform(&fb_engine, (opts_t){false, false}); }
static void test_conformance_gnomerheim(void) { conform(&gn_engine, (opts_t){false, false}); }
static void test_conformance_formula_drum(void) { conform(&fd_engine, (opts_t){true, true}); }

void run_conformance_tests(void)
{
    RUN_TEST(test_conformance_supersaw);
    RUN_TEST(test_conformance_gnomerheim);
    RUN_TEST(test_conformance_formula_drum);
}
