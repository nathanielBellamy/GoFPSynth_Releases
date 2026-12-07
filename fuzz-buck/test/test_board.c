/* test_board.c - S6's portable part: the ISR queue, the CPU governor, presets by SysEx, the mixer
 * by CC. */
#include <stdlib.h>
#include <string.h>

#include "fb_board.h"
#include "fb_keymap.h"
#include "fb_test_util.h"
#include "gf_host_params.h"
#include "gf_midi.h"
#include "params.h"
#include "test.h"

static fb_board_t B;
static float L[512], R[512];

static void *board_new(void)
{
    void *st = aligned_alloc(16, (fb_engine.state_size + 15u) & ~(size_t)15u);
    fb_board_init(&B, st, 48000.f);
    return st;
}

static gf_engine_status_t status(void *st)
{
    gf_engine_status_t s;
    fb_engine.status(st, &s);
    return s;
}

static void test_queue(void)
{
    void *st = board_new();
    uint8_t on1[] = {0x90, 60, 100}, on2[] = {0x91, 64, 100}; /* ch 1 -> Part 1, ch 2 -> Part 2 */
    CHECK(fb_board_midi(&B, on1, 3));
    CHECK(fb_board_midi(&B, on2, 3));
    fb_board_render(&B, L, R, 64);
    gf_engine_status_t s = status(st);
    CHECK_EQ(s.part_voices[0], 2);
    CHECK_EQ(s.part_voices[1], 2);
    /* full: the rest is dropped and counted, nothing overwritten */
    int ok = 0;
    for (int i = 0; i < FB_BOARD_QUEUE + 10; i++) ok += fb_board_midi(&B, on1, 3);
    CHECK_EQ(ok, FB_BOARD_QUEUE);
    CHECK_EQ(B.dropped, 10);
    fb_board_render(&B, L, R, 64);
    CHECK(fb_board_midi(&B, on1, 3)); /* drained: room again */
    free(st);
}

static void test_governor(void)
{
    void *st = board_new();
    CHECK_EQ(fb_chain_limit(st), FB_CHAINS);
    fb_set_chain_limit(st, 16); /* the boards' pool (FB_CHAINS=16 there; 256 in this build) */
    fb_engine.set_param(st, gf_param_by_key(&fb_params, "voice.mode")->id, FB_VOICE_MONO);
    for (int i = 0; i < 12; i++) fb_engine.note_on(st, 0, (uint8_t)(48 + i), 100);
    fb_board_render(&B, L, R, 64);
    CHECK_EQ(status(st).chains_used, 12);
    fb_board_block_done(&B, 0.95f); /* late: drop 2 */
    CHECK_EQ(fb_chain_limit(st), 14);
    for (int i = 0; i < 20; i++) fb_board_block_done(&B, 0.95f);
    CHECK_EQ(fb_chain_limit(st), 4); /* never below the minimum */
    for (int i = 0; i < 40; i++) fb_board_render(&B, L, R, 64); /* the extra voices fade */
    CHECK(status(st).chains_used <= 4);
    /* a new note still plays (steals within the limit) */
    fb_engine.note_on(st, 0, 90, 100);
    for (int i = 0; i < 4; i++) fb_board_render(&B, L, R, 64);
    CHECK(status(st).chains_used <= 4);
    /* calm for a second: one more chain */
    for (uint32_t i = 0; i < B.gov.calm_blocks; i++) fb_board_block_done(&B, 0.3f);
    CHECK_EQ(fb_chain_limit(st), 5);
    fb_board_block_done(&B, 0.7f); /* in between: the count starts over */
    for (uint32_t i = 0; i + 1 < B.gov.calm_blocks; i++) fb_board_block_done(&B, 0.3f);
    CHECK_EQ(fb_chain_limit(st), 5);
    CHECK(B.late_blocks == 21);
    free(st);
}

/* The plug-in's SAVE (.syx) loads into the board, byte by byte from MIDI IN. */
typedef struct {
    void *st;
    float host[64];
} src_t;
static float src_get(void *ctx, uint8_t t, uint16_t id)
{
    src_t *s = ctx;
    return t == 0 ? fb_engine.get_param(s->st, id) : s->host[id];
}
static void src_set(void *ctx, uint8_t t, uint16_t id, float v) { (void)ctx, (void)t, (void)id, (void)v; }
static size_t src_extra(void *ctx, uint8_t *buf, size_t cap)
{
    return fb_keymap_write(fb_keymap(((src_t *)ctx)->st), buf, cap);
}

static void test_preset_sysex(void)
{
    /* a "plug-in" setup: Part 3's cutoff, Part 2 on channel 5, ranger on, a key lock, and
     * midi-ranger's Part 1 arpeggiating down */
    static src_t src;
    src.st = fbt_new();
    for (size_t i = 0; i < gf_host_params.count; i++) {
        const gf_param_t *p = &gf_host_params.params[i];
        for (uint8_t k = 0; k < gf_param_instances(p); k++) src.host[p->id + k] = gf_param_default(p, k);
    }
    fbt_set(src.st, "filter.cutoff", 2, 555);
    src.host[gf_param_by_key(&gf_host_params, "ranger.on")->id] = 1;
    src.host[gf_param_edit_id(gf_param_by_key(&gf_host_params, "part.channel"), 1)] = 4;
    fb_keymap_t *km = fb_keymap(src.st);
    uint8_t lock = fb_keymap_new_lock(km, FB_LOCK_PATCH, 3);
    fb_keymap_add_zone(km, 0, (fb_zone_t){60, 60, 1, 127, 0, lock, 0, 0});
    app_config_t ranger;
    param_default_config(&ranger);
    ranger.chord.parts[0].rhythm = CHORD_RHYTHM_DOWN;
    gf_preset_io_t io = {"supersaw", {&fb_params, &gf_host_params}, &src, src_get, src_set, src_extra, NULL, NULL, NULL};
    static uint8_t blob[GF_PRESET_MAX], syx[GF_PRESET_SYSEX_MAX], scratch[GF_PRESET_MAX];
    size_t n = gf_preset_write(&io, "BOARD", &ranger, blob, sizeof blob);
    size_t m = gf_preset_to_sysex(blob, n, syx, sizeof syx);
    CHECK(n > 0 && m > 0);

    void *st = board_new();
    app_config_t got;
    param_default_config(&got);
    bool on = false;
    int r = 0;
    uint8_t noise[] = {0xF8, 0x90, 60, 100, 0xF0, 0x7D, 'M', 'R', 0x01, 0xF7}; /* clock, a note, another SysEx */
    for (size_t i = 0; i < sizeof noise; i++) r |= fb_board_sysex(&B, noise[i], scratch, &got, &on);
    for (size_t i = 0; i < m; i++) {
        r |= fb_board_sysex(&B, syx[i], scratch, &got, &on);
        if (i == m / 2) r |= fb_board_sysex(&B, 0xF8, scratch, &got, &on); /* realtime inside SysEx */
    }
    CHECK_EQ(r, 2);
    CHECK_EQ(B.presets, 1);
    CHECK(on);
    CHECK_EQ(B.channel[1], 4);
    CHECK_EQ(B.channel[0], 0);
    CHECK_NEAR(fb_engine.get_param(st, gf_param_edit_id(gf_param_by_key(&fb_params, "filter.cutoff"), 2)), 555, 0.5);
    CHECK_EQ(got.chord.parts[0].rhythm, CHORD_RHYTHM_DOWN);
    CHECK_EQ(fb_keymap(st)->zones[0], 1);
    CHECK_EQ(fb_keymap(st)->lock[lock - 1].patch, 3);
    fbt_free(src.st);
    free(st);
}


static float param(void *st, const char *key, int part)
{
    return fb_engine.get_param(st, gf_param_edit_id(gf_param_by_key(&fb_params, key), (uint8_t)part));
}

/* CC 102 part on, 103 solo, 104 solo safe (the part's channel), 105 UNSOLO / recall (any). */
static void test_mixer_cc(void)
{
    void *st = board_new();
    uint8_t on3[] = {0xB2, GF_CC_PART_ON, 127}, note3[] = {0x92, 60, 100};
    fb_board_midi(&B, on3, 3);
    fb_board_midi(&B, note3, 3);
    fb_board_render(&B, L, R, 64);
    CHECK_EQ(param(st, "part.on", 2), 1);
    CHECK_EQ(status(st).part_voices[2], 2); /* Part 3 enabled by CC, then plays */
    uint8_t solo2[] = {0xB1, GF_CC_SOLO, 127}, solo4[] = {0xB3, GF_CC_SOLO, 100}, safe1[] = {0xB0, GF_CC_SOLO_SAFE, 127};
    fb_board_midi(&B, solo2, 3);
    fb_board_midi(&B, solo4, 3);
    fb_board_midi(&B, safe1, 3);
    fb_board_render(&B, L, R, 64);
    CHECK_EQ(param(st, "part.solo", 1), 1);
    CHECK_EQ(param(st, "part.solo", 3), 1);
    CHECK_EQ(param(st, "part.solo", 0), 0);
    CHECK_EQ(param(st, "part.safe", 0), 1);
    CHECK_EQ(status(st).part_voices[2], 2); /* the CCs didn't reach the engine as notes / controllers */
    /* UNSOLO: press (127) clears, release (0) does nothing, the next press brings them back */
    uint8_t press[] = {0xBF, GF_CC_UNSOLO, 127}, release[] = {0xBF, GF_CC_UNSOLO, 0};
    fb_board_midi(&B, press, 3);
    fb_board_midi(&B, release, 3);
    fb_board_render(&B, L, R, 64);
    CHECK_EQ(param(st, "part.solo", 1), 0);
    CHECK_EQ(param(st, "part.solo", 3), 0);
    CHECK_EQ(B.mix.solo, 0xA);
    fb_board_midi(&B, press, 3);
    fb_board_render(&B, L, R, 64);
    CHECK_EQ(param(st, "part.solo", 1), 1);
    CHECK_EQ(param(st, "part.solo", 3), 1);
    /* CC 103 below 64: off */
    uint8_t unsolo2[] = {0xB1, GF_CC_SOLO, 0};
    fb_board_midi(&B, unsolo2, 3);
    fb_board_render(&B, L, R, 64);
    CHECK_EQ(param(st, "part.solo", 1), 0);
    /* CC 106 mute (the part's channel), 107 UNMUTE / recall (any channel), like UNSOLO */
    uint8_t mute1[] = {0xB0, GF_CC_MUTE, 127}, mute3[] = {0xB2, GF_CC_MUTE, 127};
    uint8_t unmute[] = {0xB5, GF_CC_UNMUTE, 127}, unmute_rel[] = {0xB5, GF_CC_UNMUTE, 0};
    fb_board_midi(&B, mute1, 3);
    fb_board_midi(&B, mute3, 3);
    fb_board_render(&B, L, R, 64);
    CHECK_EQ(param(st, "part.mute", 0), 1);
    CHECK_EQ(param(st, "part.mute", 2), 1);
    CHECK_EQ(param(st, "part.mute", 1), 0);
    fb_board_midi(&B, unmute, 3);
    fb_board_midi(&B, unmute_rel, 3);
    fb_board_render(&B, L, R, 64);
    CHECK_EQ(param(st, "part.mute", 0), 0);
    CHECK_EQ(param(st, "part.mute", 2), 0);
    CHECK_EQ(B.mix.mute, 0x5);
    fb_board_midi(&B, unmute, 3);
    fb_board_render(&B, L, R, 64);
    CHECK_EQ(param(st, "part.mute", 0), 1);
    CHECK_EQ(param(st, "part.mute", 2), 1);
    CHECK_EQ(B.mix.solo, 0xA); /* UNMUTE leaves UNSOLO's memory alone */
    free(st);
}

/* Dual-engine Scenes: voice split, active held-note migration A <-> B, side-addressed arp MIDI. */
static void test_dual_scenes_voice_split_and_migration(void)
{
    size_t sz = (fb_engine.state_size + 15u) & ~(size_t)15u;
    void *sa = aligned_alloc(16, sz), *sb = aligned_alloc(16, sz);
    fb_board_init_dual(&B, sa, sb, 48000.f);
    fb_board_set_xfade(&B, 0.f);

    /* Hold a 4-note chord at xfade = 0.0 -> all 4 on A, 0 on B. */
    uint8_t notes[4] = {60, 64, 67, 71};
    for (int i = 0; i < 4; i++) {
        uint8_t on[3] = {0x90, notes[i], 100};
        CHECK(fb_board_midi(&B, on, 3));
    }
    fb_board_render(&B, L, R, 64);
    uint32_t ca = 0, cb = 0;
    fb_board_held_counts(&B, &ca, &cb);
    CHECK_EQ(ca, 4);
    CHECK_EQ(cb, 0);
    CHECK(status(sa).chains_used > 0);
    CHECK_EQ(status(sb).chains_used, 0);

    /* Slide to 50/50 while held -> 2 held notes migrate to B! */
    fb_board_set_xfade(&B, 0.5f);
    fb_board_render(&B, L, R, 64);
    fb_board_held_counts(&B, &ca, &cb);
    CHECK_EQ(ca, 2);
    CHECK_EQ(cb, 2);
    CHECK(status(sb).chains_used > 0);

    /* Slide to 100% B while held -> all 4 held notes on B. */
    fb_board_set_xfade(&B, 1.f);
    fb_board_render(&B, L, R, 64);
    fb_board_held_counts(&B, &ca, &cb);
    CHECK_EQ(ca, 0);
    CHECK_EQ(cb, 4);

    /* Release chord -> 0 held notes remaining. */
    for (int i = 0; i < 4; i++) {
        uint8_t off[3] = {0x80, notes[i], 0};
        CHECK(fb_board_midi(&B, off, 3));
    }
    fb_board_render(&B, L, R, 64);
    fb_board_held_counts(&B, &ca, &cb);
    CHECK_EQ(ca, 0);
    CHECK_EQ(cb, 0);

    /* Explicit side-targeted arp MIDI routes directly to A or B independently. */
    uint8_t arp_a[3] = {0x90, 48, 100}, arp_b[3] = {0x90, 72, 100};
    CHECK(fb_board_midi_side(&B, 0, arp_a, 3));
    CHECK(fb_board_midi_side(&B, 1, arp_b, 3));
    fb_board_render(&B, L, R, 128);
    CHECK(status(sa).chains_used > 0);
    CHECK(status(sb).chains_used > 0);
    double rms = 0.0;
    for (int i = 0; i < 128; i++) rms += (double)L[i] * L[i] + (double)R[i] * R[i];
    CHECK(rms > 1e-4);

    free(sa);
    free(sb);
}

/* Dual-engine CPU governor splits the hardware voice ceiling cleanly across Scene A and Scene B. */
static void test_dual_governor_pool_split(void)
{
    size_t sz = (fb_engine.state_size + 15u) & ~(size_t)15u;
    void *sa = aligned_alloc(16, sz), *sb = aligned_alloc(16, sz);
    fb_board_init_dual(&B, sa, sb, 48000.f);
    fb_board_set_pool(&B, 16);

    fb_board_set_xfade(&B, 0.f);
    fb_board_render(&B, L, R, 64);
    CHECK_EQ(fb_chain_limit(sa), 16);

    fb_board_set_xfade(&B, 0.5f);
    fb_board_render(&B, L, R, 64);
    CHECK_EQ(fb_chain_limit(sa), 8);
    CHECK_EQ(fb_chain_limit(sb), 8);

    fb_board_set_xfade(&B, 0.25f);
    fb_board_render(&B, L, R, 64);
    CHECK_EQ(fb_chain_limit(sa), 12);
    CHECK_EQ(fb_chain_limit(sb), 4);

    fb_board_set_xfade(&B, 1.f);
    fb_board_render(&B, L, R, 64);
    CHECK_EQ(fb_chain_limit(sb), 16);

    /* Overload at 50/50 drops total_limit by 2 and re-splits A + B == total_limit. */
    fb_board_set_xfade(&B, 0.5f);
    fb_board_render(&B, L, R, 64);
    fb_board_block_done(&B, 0.95f);
    CHECK_EQ(B.total_limit, 14);
    CHECK_EQ((uint16_t)(fb_chain_limit(sa) + fb_chain_limit(sb)), 14);

    for (int i = 0; i < 20; i++) fb_board_block_done(&B, 0.95f);
    CHECK_EQ(B.total_limit, 4);
    CHECK_EQ(fb_chain_limit(sa), 2);
    CHECK_EQ(fb_chain_limit(sb), 2);

    /* Calm recovers +1 chain. */
    for (uint32_t i = 0; i < B.gov.calm_blocks; i++) fb_board_block_done(&B, 0.30f);
    CHECK_EQ(B.total_limit, 5);
    CHECK_EQ((uint16_t)(fb_chain_limit(sa) + fb_chain_limit(sb)), 5);

    free(sa);
    free(sb);
}

/* Scene SysEx slot selector (F0 7D 'G' 'F' 04 <slot> F7) + per-side apply & capture. */
static void test_board_scene_sysex_slot(void)
{
    size_t sz = (fb_engine.state_size + 15u) & ~(size_t)15u;
    void *sa = aligned_alloc(16, sz), *sb = aligned_alloc(16, sz);
    fb_board_init_dual(&B, sa, sb, 48000.f);

    /* Modify Scene A cutoff & channel, capture into a preset blob, encode as SysEx. */
    uint16_t cut_id = gf_param_edit_id(gf_param_by_key(&fb_params, "filter.cutoff"), 0);
    fb_engine.set_param(sa, cut_id, 777.f);
    B.channel[0] = 3;
    app_config_t r_in;
    param_default_config(&r_in);
    r_in.chord.parts[0].rhythm = CHORD_RHYTHM_UPDOWN;

    static uint8_t blob[GF_PRESET_MAX], syx[GF_PRESET_SYSEX_MAX], rx_blob[GF_PRESET_MAX];
    size_t bn = fb_board_capture_blob(&B, 0, &r_in, true, blob, sizeof blob);
    CHECK(bn > 0);
    size_t sn = gf_preset_to_sysex(blob, bn, syx, sizeof syx);
    CHECK(sn > 0);

    /* Reset Side A back to default so we can prove Side B receives the dump independently. */
    fb_engine.set_param(sa, cut_id, 12000.f);
    B.channel[0] = 0;

    /* Send slot selector for slot 7 (0-based), then the preset SysEx byte-by-byte. */
    uint8_t sel[] = {0xF0, 0x7D, 'G', 'F', GF_PRESET_SYSEX_SLOT, 7, 0xF7};
    for (size_t i = 0; i < sizeof sel; i++) CHECK_EQ(fb_board_rx_byte(&B, sel[i], rx_blob, sizeof rx_blob), 0u);
    CHECK(B.syx_slot_set);
    CHECK_EQ(B.syx_slot, 7);

    size_t got_len = 0;
    for (size_t i = 0; i < sn; i++) {
        size_t r = fb_board_rx_byte(&B, syx[i], rx_blob, sizeof rx_blob);
        if (r) got_len = r;
    }
    CHECK_EQ(got_len, bn);

    /* Apply into Scene B only: Scene B gets cutoff=777, channel=3; Scene A stays 12000, channel=0. */
    app_config_t r_out;
    param_default_config(&r_out);
    bool ron = false;
    CHECK_EQ(fb_board_apply_blob(&B, 1, rx_blob, got_len, &r_out, &ron), 2);
    CHECK(ron);
    CHECK_NEAR(fb_engine.get_param(sb, cut_id), 777.f, 0.5f);
    CHECK_EQ(B.channel_b[0], 3);
    CHECK_NEAR(fb_engine.get_param(sa, cut_id), 12000.f, 0.5f);
    CHECK_EQ(B.channel[0], 0);
    CHECK_EQ(r_out.chord.parts[0].rhythm, CHORD_RHYTHM_UPDOWN);

    free(sa);
    free(sb);
}

void run_board_tests(void)
{
    RUN_TEST(test_queue);
    RUN_TEST(test_governor);
    RUN_TEST(test_preset_sysex);
    RUN_TEST(test_mixer_cc);
    RUN_TEST(test_dual_scenes_voice_split_and_migration);
    RUN_TEST(test_dual_governor_pool_split);
    RUN_TEST(test_board_scene_sysex_slot);
}
