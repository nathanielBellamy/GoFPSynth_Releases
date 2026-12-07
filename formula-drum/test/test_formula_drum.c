/* test_formula_drum.c - Formula Drum's engine: every model sounds and ends, the kick's pitch, the
 * sequencer inside render() (sample-accurate, locks, external MIDI, recording, voice nudge), choke groups, the
 * drum map, solo across internal and external tracks, FX slots, the factory kits, and the whole
 * thing inside gf_host with a host transport. FBT_WAV=1 writes every kit to build/host/fd-*.wav. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "fd_engine.h"
#include "gf_host.h"
#include "gf_wav.h"
#include "test.h"

#define RATE 48000
#define N (RATE * 4)
static float L[N], R[N];

static void *make(void)
{
    void *st = aligned_alloc(64, (fd_engine.state_size + 63u) & ~(size_t)63u);
    fd_engine.init(st, RATE);
    return st;
}

static void set(void *st, const char *key, int inst, float v)
{
    const gf_param_t *p = gf_param_by_key(&fd_params, key);
    CHECK(p != NULL);
    if (p) fd_engine.set_param(st, (uint16_t)(p->id + (p->scope == GF_SCOPE_PART ? inst : 0)), v);
}

static uint16_t row(const char *key) { return gf_param_by_key(&fd_params, key)->id; }

static double rms(const float *x, uint32_t n)
{
    double s = 0;
    for (uint32_t i = 0; i < n; i++) s += (double)x[i] * x[i];
    return n ? sqrt(s / n) : 0;
}

static bool finite_ok(const float *x, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        if (!isfinite(x[i]) || fabsf(x[i]) > 1.f) return false;
    return true;
}

/* first sample above a threshold, or -1 */
static long onset(const float *x, uint32_t n, float thr)
{
    for (uint32_t i = 0; i < n; i++)
        if (fabsf(x[i]) > thr) return (long)i;
    return -1;
}

static void test_fd_models(void)
{
    void *st = make();
    for (int m = 0; m < FD_NUM_MODELS; m++) {
        fd_engine.init(st, RATE);
        set(st, "v1.model", 0, (float)m);
        set(st, "v1.decay", 0, 0.3f);
        fd_engine.note_on(st, 0, 60, 110);
        fd_engine.render(st, L, R, RATE);
        bool ok = finite_ok(L, RATE) && rms(L, RATE / 4) > 0.005;
        CHECK(ok);
        if (!ok) printf("        model %s: rms %g\n", fd_model_names[m], rms(L, RATE / 4));
        gf_engine_status_t s;
        fd_engine.render(st, L, R, RATE * 3);
        fd_engine.status(st, &s);
        CHECK_EQ(s.chains_used, 0); /* the hit ended by itself */
    }
    free(st);
}

/* BOOM at tune 0 settles at 48 Hz once its sweep is over. */
static void test_fd_kick_pitch(void)
{
    void *st = make();
    set(st, "v1.decay", 0, 4.f);
    set(st, "v1.sweep", 0, 0.f);
    set(st, "v1.snap", 0, 0.f);
    set(st, "master.comp", 0, 0.f);
    set(st, "master.drive", 0, 0.f);
    fd_engine.note_on(st, 0, 60, 100);
    fd_engine.render(st, L, R, RATE);
    int crossings = 0;
    for (int i = RATE / 4 + 1; i < RATE / 4 + RATE / 2; i++) crossings += L[i - 1] < 0 && L[i] >= 0;
    CHECK(abs(crossings - 24) <= 1);
    /* the chromatic input transposes from 60 */
    fd_engine.init(st, RATE);
    set(st, "v1.decay", 0, 4.f);
    set(st, "v1.sweep", 0, 0.f);
    fd_engine.note_on(st, 0, 72, 100);
    fd_engine.render(st, L, R, RATE);
    crossings = 0;
    for (int i = RATE / 4 + 1; i < RATE / 4 + RATE / 2; i++) crossings += L[i - 1] < 0 && L[i] >= 0;
    CHECK(abs(crossings - 48) <= 1);
    free(st);
}

static gf_seq_data_t D;

/* The engine's sequencer: hits land on their exact sample; locks change one step only. */
/* The playhead (FD_EX_STEP) is the step sounding now: step 0 from the start, never the next one
 * early (by more than a control block), alone and inside gf_host on the host's transport. */
static void test_fd_playhead(void)
{
    void *st = make();
    gf_seq_data_init(&D);
    fd_data_load(st, &D);
    set(st, "seq.bpm", 0, 120); /* a step = 0.125 s = 6000 samples */
    set(st, "seq.play", 0, 1);
    float ex[FD_EX_COUNT];
    for (int i = 0; i < 40; i++) {
        fd_engine.render(st, L, R, 600);
        fd_engine.status_ex(st, ex, FD_EX_COUNT);
        int end = (i + 1) * 600 - 1, got = (int)ex[FD_EX_STEP]; /* the step of the block's last sample */
        CHECK(got == end / 6000 || got == (end + 32) / 6000);
    }
    static gf_host_t H2;
    fd_engine.init(st, RATE);
    gf_host_init(&H2, &fd_engine, st, RATE);
    fd_data_load(st, &D);
    for (uint32_t pos = 0; pos < RATE / 2; pos += 480) {
        mr_plugin_set_transport(&H2.mr, 500000, true, (uint32_t)(pos / (double)RATE * 2.0 * TRANSPORT_PPQ), 0, true);
        gf_host_process(&H2, NULL, 0, L, R, 480);
        fd_engine.status_ex(st, ex, FD_EX_COUNT);
        int end = (int)pos + 479, got = (int)ex[FD_EX_STEP];
        CHECK(got == end / 6000 || got == (end + 32) / 6000);
    }
    free(st);
}

static void test_fd_sequencer(void)
{
    void *st = make();
    gf_seq_data_init(&D);
    gf_seq_step_t s = gf_seq_step_default();
    s.flags = GF_STEP_TRIG;
    D.pat[0].step[0][4] = s; /* beat 1 */
    fd_data_load(st, &D);
    set(st, "seq.bpm", 0, 120);
    set(st, "seq.play", 0, 1);
    fd_engine.render(st, L, R, RATE);
    CHECK_EQ(onset(L, RATE, 1e-6f), RATE / 2); /* beat 1 at 120 BPM = 0.5 s */
    float ex[FD_EX_COUNT];
    fd_engine.status_ex(st, ex, FD_EX_COUNT);
    CHECK_EQ((int)ex[FD_EX_THITS + 0], 1);
    CHECK_EQ((int)ex[FD_EX_PLAYING], 1);
    /* a lock: one step an octave up, the next one as it was */
    fd_engine.init(st, RATE);
    gf_seq_data_init(&D);
    D.pat[0].step[0][0] = s;
    D.pat[0].step[0][8] = s;
    uint8_t c[GF_SEQ_CMD];
    gf_seq_cmd_lock(c, 0, 0, 0, row("v1.tune"), (uint16_t)(65535.0 * gf_param_to_norm(gf_param_by_key(&fd_params, "v1.tune"), 12.f)));
    gf_seq_apply(&D, c);
    fd_data_load(st, &D);
    set(st, "v1.decay", 0, 4.f);
    set(st, "v1.sweep", 0, 0.f);
    set(st, "seq.bpm", 0, 120);
    set(st, "seq.play", 0, 1);
    fd_engine.render(st, L, R, RATE * 2);
    int a = 0, b = 0;
    for (int i = RATE / 8; i < RATE * 3 / 8; i++) a += L[i - 1] < 0 && L[i] >= 0;         /* step 0: locked */
    for (int i = RATE + RATE / 8; i < RATE + RATE * 3 / 8; i++) b += L[i - 1] < 0 && L[i] >= 0; /* step 8 */
    CHECK(abs(a - 2 * b) <= 1);
    CHECK(abs(b - 12) <= 1);
    /* the engine takes edits as commands, and stopping stops */
    gf_seq_cmd_simple(c, GF_SEQ_OP_CLEAR_PAT, 0, 0, 0, 0);
    fd_engine.command(st, c);
    CHECK(gf_seq_pattern_empty(&fd_data(st)->pat[0]));
    set(st, "seq.play", 0, 0);
    fd_engine.render(st, L, R, 64);
    fd_engine.status_ex(st, ex, FD_EX_COUNT);
    CHECK_EQ((int)ex[FD_EX_PLAYING], 0);
    free(st);
}

/* External tracks: notes and CC locks out on their port and channel, note-offs after the gate. */
static void test_fd_external(void)
{
    void *st = make();
    gf_seq_data_init(&D);
    gf_seq_step_t s = gf_seq_step_default();
    s.flags = GF_STEP_TRIG;
    s.vel = 90;
    s.note = 3;
    D.pat[0].step[16][2] = s; /* external track 1, step 2 */
    uint8_t c[GF_SEQ_CMD];
    gf_seq_cmd_lock(c, 0, 16, 2, GF_SEQ_LOCK_CC | 74, 65535);
    gf_seq_apply(&D, c);
    fd_data_load(st, &D);
    set(st, "ext.port", 0, 3);
    set(st, "ext.channel", 0, 5);
    set(st, "ext.note", 0, 60);
    set(st, "seq.bpm", 0, 120);
    set(st, "seq.play", 0, 1);
    fd_engine.render(st, L, R, RATE / 2);
    gf_engine_midi_t m[16];
    uint32_t now = 0, n = fd_engine.midi_out(st, m, 16, &now);
    CHECK_EQ(now, RATE / 2);
    CHECK_EQ(n, 3); /* CC, note-on, note-off */
    if (n == 3) {
        CHECK_EQ(m[0].data[0], 0xB4);
        CHECK_EQ(m[0].data[1], 74);
        CHECK_EQ(m[0].data[2], 127);
        CHECK_EQ(m[1].port, 2);
        CHECK_EQ(m[1].data[0], 0x94);
        CHECK_EQ(m[1].data[1], 63);
        CHECK_EQ(m[1].data[2], 90);
        CHECK_EQ(m[1].time, RATE / 4); /* step 2 = beat 0.5 = 12000 samples */
        CHECK_EQ(m[2].data[0], 0x84);
        CHECK_EQ(m[2].time - m[1].time, 3001); /* half a step + 1 */
    }
    /* muted: nothing; soloed: the internal tracks go quiet */
    fd_engine.init(st, RATE);
    fd_data_load(st, &D);
    set(st, "seq.play", 0, 1);
    set(st, "ext.mute", 0, 1);
    fd_engine.render(st, L, R, RATE / 2);
    n = fd_engine.midi_out(st, m, 16, &now);
    CHECK_EQ(n, 0); /* nothing: no CC, no note, no note-off */
    fd_engine.init(st, RATE);
    set(st, "ext.solo", 0, 1);
    fd_engine.note_on(st, 0, 60, 100);
    fd_engine.render(st, L, R, RATE / 2);
    CHECK(rms(L, RATE / 2) == 0.0);
    free(st);
}

static void test_fd_choke_and_map(void)
{
    void *st = make();
    /* tracks 2 and 3 (closed / open hat) in a choke group: the closed one cuts the open one */
    set(st, "v1.model", 3, FD_METAL);
    set(st, "v1.decay", 3, 2.f);
    set(st, "track.choke", 2, 1);
    set(st, "track.choke", 3, 1);
    fd_engine.note_on(st, 3, 60, 100);
    fd_engine.render(st, L, R, 4800);
    gf_engine_status_t s;
    fd_engine.status(st, &s);
    CHECK(s.part_voices[3] > 0);
    fd_engine.note_on(st, 2, 60, 100);
    fd_engine.render(st, L, R, 4800);
    fd_engine.status(st, &s);
    CHECK_EQ(s.part_voices[3], 0);
    /* drum map: GM notes, once even if every part gets the note (the host's Layer mode) */
    fd_engine.init(st, RATE);
    set(st, "input.map", 0, FD_INPUT_DRUM_MAP);
    for (uint8_t p = 0; p < 16; p++) fd_engine.note_on(st, p, 38, 100);
    fd_engine.render(st, L, R, 256);
    float ex[FD_EX_COUNT];
    fd_engine.status_ex(st, ex, FD_EX_COUNT);
    CHECK_EQ((int)ex[FD_EX_THITS + 1], 1);
    CHECK_EQ((int)ex[FD_EX_THITS + 0], 0);
    free(st);
}

/* Live recording: a key while it plays lands on the nearest step, and is reported. */
static void test_fd_record(void)
{
    void *st = make();
    set(st, "seq.bpm", 0, 120);
    set(st, "seq.play", 0, 1);
    set(st, "seq.rec", 0, 1);
    fd_engine.render(st, L, R, RATE / 2 + 300); /* just after beat 1 (step 4) */
    fd_engine.note_on(st, 1, 60, 99);
    fd_engine.render(st, L, R, 64);
    const gf_seq_step_t *s = &fd_data(st)->pat[0].step[1][4];
    CHECK(s->flags & GF_STEP_TRIG);
    CHECK_EQ(s->vel, 99);
    CHECK_EQ(s->micro, 0); /* quantized */
    uint8_t cmds[4 * GF_SEQ_CMD];
    CHECK_EQ(fd_engine.command_out(st, cmds, 4), 1);
    CHECK_EQ(cmds[0], GF_SEQ_OP_STEP);
    /* the next loop plays it */
    fd_engine.render(st, L, R, RATE * 2);
    float ex[FD_EX_COUNT];
    fd_engine.status_ex(st, ex, FD_EX_COUNT);
    CHECK_EQ((int)ex[FD_EX_THITS + 1], 2); /* the live one + the loop's */
    free(st);
}

/* Voice nudge: a sequenced hit's voices start their nudge before / after the step, to the sample
 * (early ones too: the sequencer runs ahead); a step can lock it; live hits can't come early. */
static long nudged_onset(float nudge1, float nudge2, bool v2, bool lock)
{
    void *st = make();
    gf_seq_data_init(&D);
    gf_seq_step_t s = gf_seq_step_default();
    s.flags = GF_STEP_TRIG;
    D.pat[0].step[0][4] = s; /* beat 1: 0.5 s at 120 BPM */
    if (lock) {
        uint8_t c[GF_SEQ_CMD];
        const gf_param_t *p = gf_param_by_key(&fd_params, "v1.nudge");
        gf_seq_cmd_lock(c, 0, 0, 4, p->id, (uint16_t)lround(65535.0 * gf_param_to_norm(p, -0.02f)));
        gf_seq_apply(&D, c);
    }
    fd_data_load(st, &D);
    set(st, "v1.nudge", 0, nudge1);
    set(st, "v2.on", 0, v2 ? 1.f : 0.f);
    set(st, "v2.nudge", 0, nudge2);
    set(st, "seq.bpm", 0, 120);
    set(st, "seq.play", 0, 1);
    fd_engine.render(st, L, R, RATE);
    long o = onset(L, RATE, 1e-6f);
    free(st);
    return o;
}

static void test_fd_nudge(void)
{
    CHECK_EQ(nudged_onset(0.f, 0.f, false, false), RATE / 2);
    CHECK_EQ(nudged_onset(-0.01f, 0.f, false, false), RATE / 2 - 480); /* 10 ms early */
    CHECK_EQ(nudged_onset(0.01f, 0.f, false, false), RATE / 2 + 480);  /* 10 ms late */
    CHECK_EQ(nudged_onset(-0.05f, 0.f, false, false), RATE / 2 - 2400); /* the most */
    CHECK_EQ(nudged_onset(0.f, 0.f, false, true), RATE / 2 - 960);      /* locked to -20 ms */
    /* a strum: voice 1 10 ms early, voice 2 10 ms late; voice 2 alone starts late */
    CHECK_EQ(nudged_onset(-0.01f, 0.01f, true, false), RATE / 2 - 480);
    {
        void *st = make();
        gf_seq_data_init(&D);
        gf_seq_step_t s = gf_seq_step_default();
        s.flags = GF_STEP_TRIG;
        D.pat[0].step[0][4] = s;
        fd_data_load(st, &D);
        set(st, "v1.on", 0, 0.f);
        set(st, "v2.on", 0, 1.f);
        set(st, "v2.nudge", 0, 0.01f);
        set(st, "seq.bpm", 0, 120);
        set(st, "seq.play", 0, 1);
        fd_engine.render(st, L, R, RATE);
        CHECK_EQ(onset(L, RATE, 1e-6f), RATE / 2 + 480);
        free(st);
    }
    /* live: an early voice plays on the hit, a late one waits */
    void *st = make();
    set(st, "v1.nudge", 0, -0.01f);
    fd_engine.note_on(st, 0, 60, 110);
    fd_engine.render(st, L, R, RATE / 4);
    CHECK_EQ(onset(L, RATE / 4, 1e-6f), 0);
    fd_engine.init(st, RATE);
    set(st, "v1.nudge", 0, 0.01f);
    fd_engine.note_on(st, 0, 60, 110);
    fd_engine.render(st, L, R, RATE / 4);
    CHECK_EQ(onset(L, RATE / 4, 1e-6f), 480);
    /* recording just before a step that's already queued (running ahead): one hit, not two */
    fd_engine.init(st, RATE);
    gf_seq_data_init(&D);
    gf_seq_step_t s = gf_seq_step_default();
    s.flags = GF_STEP_TRIG;
    D.pat[0].step[1][4] = s;
    fd_data_load(st, &D);
    set(st, "v1.nudge", 1, -0.01f);
    set(st, "seq.bpm", 0, 120);
    set(st, "seq.play", 0, 1);
    set(st, "seq.rec", 0, 1);
    fd_engine.render(st, L, R, RATE / 2 - 600); /* before the step's early voice (-480) */
    fd_engine.note_on(st, 1, 60, 99);
    fd_engine.render(st, L, R, 2000);
    float ex[FD_EX_COUNT];
    fd_engine.status_ex(st, ex, FD_EX_COUNT);
    CHECK_EQ((int)ex[FD_EX_THITS + 1], 1);
    free(st);
}

static void test_fd_slots(void)
{
    void *st = make();
    set(st, "track.reverb", 0, 0.5f);
    set(st, "v1.delay", 1, 0.5f);
    set(st, "v1.decay", 0, 0.05f);
    fd_engine.note_on(st, 0, 60, 120);
    fd_engine.note_on(st, 1, 60, 120);
    fd_engine.render(st, L, R, RATE);
    float ex[FD_EX_COUNT];
    fd_engine.status_ex(st, ex, FD_EX_COUNT);
    CHECK_EQ((int)ex[FD_EX_SLOTS], 2);
    CHECK(rms(L + RATE / 2, RATE / 4) > 1e-4); /* tails after the dry hits */
    CHECK(finite_ok(L, RATE));
    /* off again: released once their tails are gone */
    set(st, "track.reverb", 0, 0.f);
    set(st, "v1.delay", 1, 0.f);
    for (int i = 0; i < 20; i++) fd_engine.render(st, L, R, RATE);
    fd_engine.status_ex(st, ex, FD_EX_COUNT);
    CHECK_EQ((int)ex[FD_EX_SLOTS], 0);
    free(st);
}

typedef struct {
    void *st;
} kit_ctx_t;
static void kit_set(void *ctx, const struct gf_param *p, uint8_t inst, float plain)
{
    kit_ctx_t *k = ctx;
    fd_engine.set_param(k->st, (uint16_t)(p->id + (p->scope == GF_SCOPE_PART ? inst : 0)), plain);
}

/* Every kit plays its first pattern: loud enough, never over, no NaN. */
static void test_fd_kits(void)
{
    void *st = make();
    for (uint8_t k = 0; k < FD_KIT_COUNT; k++) {
        fd_engine.init(st, RATE);
        kit_ctx_t c = {st};
        fd_kit_values(k, kit_set, &c);
        fd_kit_data(k, &D);
        fd_data_load(st, &D);
        set(st, "seq.play", 0, 1);
        fd_engine.render(st, L, R, N);
        bool ok = finite_ok(L, N) && finite_ok(R, N) && rms(L, N) > 0.02;
        CHECK(ok);
        if (!ok || getenv("FBT_WAV")) printf("        kit %s: rms %.3f\n", fd_kit_names[k], rms(L, N));
        if (getenv("FBT_WAV")) {
            char path[512];
            snprintf(path, sizeof path, "%s/fd-%s.wav", GF_TEST_OUT_DIR, fd_kit_names[k]);
            gf_wav_write(path, L, R, N, RATE);
        }
    }
    free(st);
}

/* Inside gf_host: the host's transport drives the sequencer, external notes come out by offset. */
static gf_host_t H;
static void test_fd_host(void)
{
    void *st = aligned_alloc(64, (fd_engine.state_size + 63u) & ~(size_t)63u);
    gf_host_init(&H, &fd_engine, st, RATE);
    gf_seq_data_init(&D);
    gf_seq_step_t s = gf_seq_step_default();
    s.flags = GF_STEP_TRIG;
    D.pat[0].step[0][0] = s;
    D.pat[0].step[17][4] = s; /* external track 2: beat 1 */
    fd_data_load(st, &D);
    set(st, "ext.port", 1, 2);
    /* the host plays from bar 3 at 120 BPM */
    uint32_t pos = 0;
    long first = -1;
    int notes = 0;
    long note_at = -1;
    for (int b = 0; b < 200; b++) {
        double beat = 8.0 + pos / (double)RATE * 2.0;
        mr_plugin_set_transport(&H.mr, 500000, true, (uint32_t)(beat * TRANSPORT_PPQ), 0, true);
        mr_plugin_event_t out[64];
        uint32_t m = gf_host_process_midi(&H, NULL, 0, L, R, 480, out, 64);
        for (uint32_t i = 0; i < m; i++)
            if ((out[i].data[0] & 0xF0) == 0x90 && out[i].port == 1) notes++, note_at = (long)(pos + out[i].offset);
        if (first < 0) {
            long o = onset(L, 480, 1e-6f);
            if (o >= 0) first = (long)pos + o;
        }
        pos += 480;
    }
    CHECK_EQ(first, 0);            /* bar 3's first step: at once */
    CHECK(notes >= 1);
    CHECK_EQ(note_at % (RATE / 2), 0); /* on a beat */
    free(st);
}

void run_formula_drum_tests(void)
{
    RUN_TEST(test_fd_models);
    RUN_TEST(test_fd_kick_pitch);
    RUN_TEST(test_fd_sequencer);
    RUN_TEST(test_fd_playhead);
    RUN_TEST(test_fd_external);
    RUN_TEST(test_fd_choke_and_map);
    RUN_TEST(test_fd_record);
    RUN_TEST(test_fd_nudge);
    RUN_TEST(test_fd_slots);
    RUN_TEST(test_fd_kits);
    RUN_TEST(test_fd_host);
}
