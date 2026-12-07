/*
 * test_scene_host.c - Tests for gf_scene_host (DUAL_VOICE voice-stealing & active
 * held-note migration, parallel embedded midi-ranger, MORPH continuous parameter
 * interpolation & discrete snap) and gf_preset REC_DATA / slot SysEx.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "fb_engine.h"
#include "fd_engine.h"
#include "gf_preset.h"
#include "gf_scene_host.h"
#include "gn_engine.h"
#include "params.h"
#include "test.h"

static gf_scene_host_t s_sh;

static void *alloc_state(const synth_engine_t *eng)
{
    size_t sz = (eng->state_size + 15u) & ~15u;
    void *p = NULL;
    if (posix_memalign(&p, 16, sz) != 0) return NULL;
    memset(p, 0, sz);
    return p;
}

static void test_dual_voice_endpoints(void)
{
    void *sa = alloc_state(&fb_engine);
    void *sb = alloc_state(&fb_engine);
    CHECK(sa && sb);
    gf_scene_host_init(&s_sh, &fb_engine, GF_SCENE_MODE_DUAL_VOICE, sa, sb, 48000);

    float l[256], r[256];
    mr_plugin_event_t on = {0, 3, {0x90, 60, 100}, 0};
    mr_plugin_event_t off = {0, 3, {0x80, 60, 0}, 0};

    /* xfade = 0.0 -> only Scene A gets the note. */
    gf_scene_host_set_xfade(&s_sh, 0.f);
    gf_scene_host_process_midi(&s_sh, &on, 1, l, r, 256, NULL, 0);
    gf_engine_status_t st_a, st_b;
    fb_engine.status(sa, &st_a);
    fb_engine.status(sb, &st_b);
    CHECK(st_a.chains_used > 0);
    CHECK_EQ(st_b.chains_used, 0);
    CHECK(st_a.out_peak[0] > 0.001f);
    CHECK(st_b.out_peak[0] < 1e-6f);
    gf_scene_host_process_midi(&s_sh, &off, 1, l, r, 256, NULL, 0);

    /* Hard panic to clear tails, then test xfade = 1.0 -> only Scene B gets the note. */
    gf_scene_host_panic(&s_sh, true);
    fb_engine.status(sa, &st_a);
    fb_engine.status(sb, &st_b);

    gf_scene_host_set_xfade(&s_sh, 1.f);
    gf_scene_host_process_midi(&s_sh, &on, 1, l, r, 256, NULL, 0);
    fb_engine.status(sa, &st_a);
    fb_engine.status(sb, &st_b);
    CHECK_EQ(st_a.chains_used, 0);
    CHECK(st_b.chains_used > 0);
    CHECK(st_a.out_peak[0] < 1e-6f);
    CHECK(st_b.out_peak[0] > 0.001f);

    gf_scene_host_process_midi(&s_sh, &off, 1, l, r, 256, NULL, 0);
    free(sa);
    free(sb);
}

static void test_dual_voice_poly_split_and_migration(void)
{
    void *sa = alloc_state(&gn_engine);
    void *sb = alloc_state(&gn_engine);
    CHECK(sa && sb);
    gf_scene_host_init(&s_sh, &gn_engine, GF_SCENE_MODE_DUAL_VOICE, sa, sb, 48000);

    float l[256], r[256];
    mr_plugin_event_t chord[4] = {
        {0, 3, {0x90, 60, 100}, 0},
        {0, 3, {0x90, 64, 100}, 0},
        {0, 3, {0x90, 67, 100}, 0},
        {0, 3, {0x90, 71, 100}, 0},
    };
    uint32_t ca = 0, cb = 0;

    /* Start at xfade = 0.0 -> all 4 held voices on A. */
    gf_scene_host_set_xfade(&s_sh, 0.f);
    gf_scene_host_process_midi(&s_sh, chord, 4, l, r, 256, NULL, 0);
    gf_scene_host_held_counts(&s_sh, &ca, &cb);
    CHECK_EQ(ca, 4);
    CHECK_EQ(cb, 0);

    /* Slide to 25% -> 1 held note migrates A -> B (3 A, 1 B). */
    gf_scene_host_set_xfade(&s_sh, 0.25f);
    gf_scene_host_process_midi(&s_sh, NULL, 0, l, r, 256, NULL, 0);
    gf_scene_host_held_counts(&s_sh, &ca, &cb);
    CHECK_EQ(ca, 3);
    CHECK_EQ(cb, 1);

    /* Slide to 50% -> 2 A, 2 B, and both engines sound simultaneously. */
    gf_scene_host_set_xfade(&s_sh, 0.50f);
    gf_scene_host_process_midi(&s_sh, NULL, 0, l, r, 256, NULL, 0);
    gf_scene_host_held_counts(&s_sh, &ca, &cb);
    CHECK_EQ(ca, 2);
    CHECK_EQ(cb, 2);
    gf_engine_status_t st_a, st_b;
    gn_engine.status(sa, &st_a);
    gn_engine.status(sb, &st_b);
    CHECK(st_a.chains_used > 0 && st_b.chains_used > 0);
    CHECK(st_a.out_peak[0] > 0.001f && st_b.out_peak[0] > 0.001f);

    /* Slide to 100% -> all 4 held notes migrated to B. */
    gf_scene_host_set_xfade(&s_sh, 1.0f);
    gf_scene_host_process_midi(&s_sh, NULL, 0, l, r, 256, NULL, 0);
    gf_scene_host_held_counts(&s_sh, &ca, &cb);
    CHECK_EQ(ca, 0);
    CHECK_EQ(cb, 4);

    /* Slide back to 50% -> 2 migrate back B -> A. */
    gf_scene_host_set_xfade(&s_sh, 0.50f);
    gf_scene_host_process_midi(&s_sh, NULL, 0, l, r, 256, NULL, 0);
    gf_scene_host_held_counts(&s_sh, &ca, &cb);
    CHECK_EQ(ca, 2);
    CHECK_EQ(cb, 2);

    /* Slide back to 0% -> all 4 back on A. */
    gf_scene_host_set_xfade(&s_sh, 0.0f);
    gf_scene_host_process_midi(&s_sh, NULL, 0, l, r, 256, NULL, 0);
    gf_scene_host_held_counts(&s_sh, &ca, &cb);
    CHECK_EQ(ca, 4);
    CHECK_EQ(cb, 0);

    /* Release all 4 keys -> 0 held on both sides. */
    mr_plugin_event_t rel[4] = {
        {0, 3, {0x80, 60, 0}, 0},
        {0, 3, {0x80, 64, 0}, 0},
        {0, 3, {0x80, 67, 0}, 0},
        {0, 3, {0x80, 71, 0}, 0},
    };
    gf_scene_host_process_midi(&s_sh, rel, 4, l, r, 256, NULL, 0);
    gf_scene_host_held_counts(&s_sh, &ca, &cb);
    CHECK_EQ(ca, 0);
    CHECK_EQ(cb, 0);

    free(sa);
    free(sb);
}

static void test_dual_voice_mono_bresenham(void)
{
    void *sa = alloc_state(&fb_engine);
    void *sb = alloc_state(&fb_engine);
    CHECK(sa && sb);
    gf_scene_host_init(&s_sh, &fb_engine, GF_SCENE_MODE_DUAL_VOICE, sa, sb, 48000);
    gf_scene_host_set_xfade(&s_sh, 0.5f);

    float l[128], r[128];
    int got_a = 0, got_b = 0;
    for (int i = 0; i < 8; i++) {
        mr_plugin_event_t on = {0, 3, {0x90, (uint8_t)(60 + i), 100}, 0};
        mr_plugin_event_t off = {0, 3, {0x80, (uint8_t)(60 + i), 0}, 0};
        gf_scene_host_process_midi(&s_sh, &on, 1, l, r, 128, NULL, 0);
        uint32_t ca = 0, cb = 0;
        gf_scene_host_held_counts(&s_sh, &ca, &cb);
        got_a += (int)ca;
        got_b += (int)cb;
        gf_scene_host_process_midi(&s_sh, &off, 1, l, r, 128, NULL, 0);
    }
    CHECK_EQ(got_a, 4);
    CHECK_EQ(got_b, 4);

    free(sa);
    free(sb);
}

static void test_dual_voice_parallel_ranger(void)
{
    void *sa = alloc_state(&fb_engine);
    void *sb = alloc_state(&fb_engine);
    CHECK(sa && sb);
    gf_scene_host_init(&s_sh, &fb_engine, GF_SCENE_MODE_DUAL_VOICE, sa, sb, 48000);
    gf_scene_host_set_transport(&s_sh, 500000, false, 0, 0, true);

    const gf_param_t *p_rng = gf_param_by_key(&gf_host_params, "ranger.on");
    const param_desc_t *p_rhythm = param_by_key("part.rhythm");
    const param_desc_t *p_rate = param_by_key("part.rate");
    const param_desc_t *p_oct = param_by_key("part.octave");
    CHECK(p_rng && p_rhythm && p_rate && p_oct);

    /* Enable embedded midi-ranger on both scenes: A = arp UP 1/16 oct 0, B = arp DOWN 1/16 oct +1. */
    gf_host_set_param(&s_sh.host[0], p_rng->id, 1.f);
    mr_plugin_set_param(&s_sh.host[0].mr, p_rhythm->id, CHORD_RHYTHM_UP);
    mr_plugin_set_param(&s_sh.host[0].mr, p_rate->id, 13);
    mr_plugin_set_param(&s_sh.host[0].mr, p_oct->id, 3);

    gf_host_set_param(&s_sh.host[1], p_rng->id, 1.f);
    mr_plugin_set_param(&s_sh.host[1].mr, p_rhythm->id, CHORD_RHYTHM_DOWN);
    mr_plugin_set_param(&s_sh.host[1].mr, p_rate->id, 13);
    mr_plugin_set_param(&s_sh.host[1].mr, p_oct->id, 4);

    static float l[512], r[512];
    static mr_plugin_event_t out[GF_HOST_MAX_EVENTS];
    uint8_t ext_on[APP_MAX_PORTS][16][MIDI_NOTE_COUNT];
    memset(ext_on, 0, sizeof ext_on);
    int total_on = 0, total_off = 0, double_ons = 0, stray_offs = 0, low = 0, high = 0;

    mr_plugin_event_t press[3] = {
        {0, 3, {0x90, 60, 100}, 0},
        {0, 3, {0x90, 64, 100}, 0},
        {0, 3, {0x90, 67, 100}, 0},
    };
    mr_plugin_event_t rel[3] = {
        {0, 3, {0x80, 60, 0}, 0},
        {0, 3, {0x80, 64, 0}, 0},
        {0, 3, {0x80, 67, 0}, 0},
    };

    for (int b = 0; b < 320; b++) {
        float xf = b < 160 ? (float)b / 160.f : (float)(320 - b) / 160.f;
        gf_scene_host_set_xfade(&s_sh, xf);
        if (b == 120) gf_scene_host_flush_side(&s_sh, 1);

        const mr_plugin_event_t *in = b == 0 ? press : (b == 260 ? rel : NULL);
        uint32_t nin = (b == 0 || b == 260) ? 3u : 0u;
        uint32_t got = gf_scene_host_process_midi(&s_sh, in, nin, l, r, 512, out, GF_HOST_MAX_EVENTS);
        for (uint32_t i = 0; i < got; i++) {
            uint8_t st = out[i].data[0] & 0xF0u;
            uint8_t ch = out[i].data[0] & 0x0Fu;
            uint8_t note = out[i].data[1] & 0x7Fu;
            uint8_t p = out[i].port;
            if (st == 0x90u && out[i].data[2] > 0) {
                if (ext_on[p][ch][note]) double_ons++;
                ext_on[p][ch][note] = 1;
                total_on++;
                if (note < 72) low++;
                else high++;
            } else if (st == 0x80u || (st == 0x90u && out[i].data[2] == 0)) {
                if (!ext_on[p][ch][note]) stray_offs++;
                ext_on[p][ch][note] = 0;
                total_off++;
            }
        }
    }

    CHECK_EQ(double_ons, 0);
    CHECK_EQ(stray_offs, 0);
    CHECK(total_on > 20);
    CHECK(low > 5 && high > 5);
    CHECK_EQ(total_on, total_off);

    free(sa);
    free(sb);
}

static void test_morph_formula_drum(void)
{
    void *sa = alloc_state(&fd_engine);
    CHECK(sa != NULL);
    gf_scene_host_init(&s_sh, &fd_engine, GF_SCENE_MODE_MORPH, sa, NULL, 48000);

    const gf_param_t *p_decay = gf_param_by_key(&fd_params, "v1.decay");
    const gf_param_t *p_cut = gf_param_by_key(&fd_params, "v1.cutoff");
    const gf_param_t *p_model = gf_param_by_key(&fd_params, "v1.model");
    const gf_param_t *p_play = gf_param_by_key(&fd_params, "seq.play");
    CHECK(p_decay && p_cut && p_model && p_play);

    float dec_a = (float)gf_param_to_norm(p_decay, 0.1f);
    float dec_b = (float)gf_param_to_norm(p_decay, 2.0f);
    float cut_a = (float)gf_param_to_norm(p_cut, 400.f);
    float cut_b = (float)gf_param_to_norm(p_cut, 8000.f);
    float mod_a = (float)gf_param_to_norm(p_model, (float)FD_BOOM);
    float mod_b = (float)gf_param_to_norm(p_model, (float)FD_SNAP);

    gf_scene_host_morph_set(&s_sh, 0, p_decay->id, dec_a);
    gf_scene_host_morph_set(&s_sh, 1, p_decay->id, dec_b);
    gf_scene_host_morph_set(&s_sh, 0, p_cut->id, cut_a);
    gf_scene_host_morph_set(&s_sh, 1, p_cut->id, cut_b);
    gf_scene_host_morph_set(&s_sh, 0, p_model->id, mod_a);
    gf_scene_host_morph_set(&s_sh, 1, p_model->id, mod_b);
    /* seq.play differs between A and B -> MUST be skipped during crossfade sweeps. */
    gf_scene_host_morph_set(&s_sh, 0, p_play->id, 0.f);
    gf_scene_host_morph_set(&s_sh, 1, p_play->id, 1.f);

    float l[256], r[256];
    gf_scene_host_set_xfade(&s_sh, 0.0f);
    gf_scene_host_process_midi(&s_sh, NULL, 0, l, r, 256, NULL, 0);
    CHECK_NEAR(fd_engine.get_param(sa, p_decay->id), 0.1f, 1e-3);
    CHECK_NEAR(fd_engine.get_param(sa, p_cut->id), 400.f, 1.0);
    CHECK_EQ((int)fd_engine.get_param(sa, p_model->id), FD_BOOM);
    CHECK_EQ((int)fd_engine.get_param(sa, p_play->id), 0);

    /* Midpoint just below 0.5: floats interpolated ~49%, discrete still A. */
    gf_scene_host_set_xfade(&s_sh, 0.49f);
    gf_scene_host_process_midi(&s_sh, NULL, 0, l, r, 256, NULL, 0);
    float want_cut_49 = gf_param_to_plain(p_cut, cut_a + 0.49f * (cut_b - cut_a));
    CHECK_NEAR(fd_engine.get_param(sa, p_cut->id), want_cut_49, 1.0);
    CHECK_EQ((int)fd_engine.get_param(sa, p_model->id), FD_BOOM);
    CHECK(!gf_scene_host_morph_side_b(&s_sh));

    /* Just above 0.5: floats interpolated ~51%, discrete snaps to B, seq.play still untouched (0). */
    gf_scene_host_set_xfade(&s_sh, 0.51f);
    gf_scene_host_process_midi(&s_sh, NULL, 0, l, r, 256, NULL, 0);
    float want_cut_51 = gf_param_to_plain(p_cut, cut_a + 0.51f * (cut_b - cut_a));
    CHECK_NEAR(fd_engine.get_param(sa, p_cut->id), want_cut_51, 1.0);
    CHECK_EQ((int)fd_engine.get_param(sa, p_model->id), FD_SNAP);
    CHECK(gf_scene_host_morph_side_b(&s_sh));
    CHECK_EQ((int)fd_engine.get_param(sa, p_play->id), 0);

    /* Full B (1.0): floats at B, play still 0, hit drum -> finite audio. */
    gf_scene_host_set_xfade(&s_sh, 1.0f);
    mr_plugin_event_t hit = {0, 3, {0x90, 60, 110}, 0};
    gf_scene_host_process_midi(&s_sh, &hit, 1, l, r, 256, NULL, 0);
    CHECK_NEAR(fd_engine.get_param(sa, p_decay->id), 2.0f, 1e-3);
    CHECK_NEAR(fd_engine.get_param(sa, p_cut->id), 8000.f, 2.0);
    CHECK_EQ((int)fd_engine.get_param(sa, p_play->id), 0);
    float peak = 0.f;
    for (int i = 0; i < 256; i++) {
        CHECK(isfinite(l[i]) && isfinite(r[i]));
        if (fabsf(l[i]) > peak) peak = fabsf(l[i]);
    }
    CHECK(peak > 0.001f);

    free(sa);
}

typedef struct {
    gf_seq_data_t *seq;
} seq_io_ctx_t;

static float zero_get(void *ctx, uint8_t t, uint16_t id)
{
    (void)ctx;
    const gf_param_table_t *tab = t == 0 ? &fd_params : &gf_host_params;
    uint8_t inst = 0;
    const gf_param_t *p = gf_param_find(tab, id, &inst);
    return p ? gf_param_default(p, inst) : 0.f;
}
static void noop_set(void *ctx, uint8_t t, uint16_t id, float plain)
{
    (void)ctx;
    (void)t;
    (void)id;
    (void)plain;
}
static size_t seq_w(void *ctx, uint8_t *buf, size_t cap) { return gf_seq_write(((seq_io_ctx_t *)ctx)->seq, buf, cap); }
static bool seq_r(void *ctx, const uint8_t *buf, size_t len) { return gf_seq_read(((seq_io_ctx_t *)ctx)->seq, buf, len); }

static void test_preset_data_and_slot_sysex(void)
{
    gf_seq_data_t *a = calloc(1, sizeof *a);
    gf_seq_data_t *b = calloc(1, sizeof *b);
    CHECK(a && b);
    gf_seq_data_init(a);
    gf_seq_data_init(b);
    a->pat[0].step[0][0].flags = GF_STEP_TRIG;
    a->pat[0].step[0][0].vel = 118;
    a->pat[0].step[2][4].flags = GF_STEP_TRIG | GF_STEP_ACCENT;
    a->pat[0].step[2][4].vel = 95;
    a->chain_len = 2;
    a->chain[0] = 0;
    a->chain[1] = 3;

    seq_io_ctx_t ca = {a}, cb = {b};
    gf_preset_io_t io_w = {"formuladrum", {&fd_params, &gf_host_params}, &ca, zero_get, noop_set, NULL, NULL, seq_w,
                           seq_r};
    gf_preset_io_t io_r = io_w;
    io_r.ctx = &cb;

    static uint8_t blob[GF_PRESET_MAX];
    size_t n = gf_preset_write(&io_w, "SCENE_DRUM", NULL, blob, sizeof blob);
    CHECK(n > 0);
    CHECK(gf_preset_read(&io_r, blob, n, NULL, NULL, NULL));
    CHECK_EQ(b->pat[0].step[0][0].flags, GF_STEP_TRIG);
    CHECK_EQ(b->pat[0].step[0][0].vel, 118);
    CHECK_EQ(b->pat[0].step[2][4].flags, GF_STEP_TRIG | GF_STEP_ACCENT);
    CHECK_EQ(b->chain_len, 2);
    CHECK_EQ(b->chain[1], 3);

    uint8_t msg[7] = {0xF0, 0x7D, 'G', 'F', GF_PRESET_SYSEX_SLOT, 14, 0xF7};
    uint8_t slot = 0;
    CHECK(gf_preset_sysex_slot(msg, sizeof msg, &slot));
    CHECK_EQ(slot, 14);
    msg[5] = 16;
    CHECK(!gf_preset_sysex_slot(msg, sizeof msg, &slot));

    free(a);
    free(b);
}

void run_scene_host_tests(void)
{
    RUN_TEST(test_dual_voice_endpoints);
    RUN_TEST(test_dual_voice_poly_split_and_migration);
    RUN_TEST(test_dual_voice_mono_bresenham);
    RUN_TEST(test_dual_voice_parallel_ranger);
    RUN_TEST(test_morph_formula_drum);
    RUN_TEST(test_preset_data_and_slot_sysex);
}
