/*
 * test_scenes.c - Tests for mr_scenes (16-slot global Scenes, .syx round-trip,
 * voice/probability splitter) and mr_scene_plugin (dual-engine plugin wrapper).
 */
#include <string.h>

#include "mr_scene_plugin.h"
#include "mr_scenes.h"
#include "params.h"
#include "test.h"

static mr_scene_plugin_t s_sp;
static mr_scene_t s_slots[MR_SCENE_COUNT];
static app_t s_app_a;
static app_t s_app_b;

typedef struct {
    uint8_t port[256];
    uint8_t data[256][3];
    uint8_t len[256];
    uint32_t n;
} emit_buf_t;

static void capture_emit(void *ctx, uint8_t port, const uint8_t *data, uint8_t len)
{
    emit_buf_t *b = (emit_buf_t *)ctx;
    if (b->n < 256 && len <= 3) {
        b->port[b->n] = port;
        memcpy(b->data[b->n], data, len);
        b->len[b->n] = len;
        b->n++;
    }
}

static void test_mix_endpoints(void)
{
    mr_scene_mix_t m;
    mr_scene_mix_init(&m, false);
    mr_scene_mix_set_xfade(&m, 0);

    uint8_t on[3] = {0x90, 60, 100};
    uint8_t off[3] = {0x80, 60, 0};
    uint8_t cc[3] = {0xB0, 1, 64};

    for (uint8_t n = 48; n < 68; n++) {
        on[1] = n;
        off[1] = n;
        CHECK(mr_scene_mix_filter(&m, 0, 0, on, 3));
        CHECK(!mr_scene_mix_filter(&m, 1, 0, on, 3));
        CHECK(mr_scene_mix_filter(&m, 0, 0, off, 3));
        CHECK(!mr_scene_mix_filter(&m, 1, 0, off, 3));
    }
    CHECK(mr_scene_mix_filter(&m, 0, 0, cc, 3));
    CHECK(!mr_scene_mix_filter(&m, 1, 0, cc, 3));
    CHECK_EQ(mr_scene_mix_sounding(&m), 0);

    mr_scene_mix_set_xfade(&m, MR_SCENE_XFADE_MAX);
    for (uint8_t n = 48; n < 68; n++) {
        on[1] = n;
        off[1] = n;
        CHECK(!mr_scene_mix_filter(&m, 0, 0, on, 3));
        CHECK(mr_scene_mix_filter(&m, 1, 0, on, 3));
        CHECK(!mr_scene_mix_filter(&m, 0, 0, off, 3));
        CHECK(mr_scene_mix_filter(&m, 1, 0, off, 3));
    }
    CHECK(!mr_scene_mix_filter(&m, 0, 0, cc, 3));
    CHECK(mr_scene_mix_filter(&m, 1, 0, cc, 3));
    CHECK_EQ(mr_scene_mix_sounding(&m), 0);
}

static void test_mix_probability_split(void)
{
    mr_scene_mix_t m;
    mr_scene_mix_init(&m, false);
    mr_scene_mix_set_xfade(&m, 500);

    int pass_a = 0, pass_b = 0;
    for (int i = 0; i < 400; i++) {
        uint8_t on_a[3] = {0x90, 60, 100};
        uint8_t off_a[3] = {0x80, 60, 0};
        uint8_t on_b[3] = {0x90, 64, 100};
        uint8_t off_b[3] = {0x80, 64, 0};
        if (mr_scene_mix_filter(&m, 0, 0, on_a, 3)) {
            pass_a++;
            CHECK(mr_scene_mix_filter(&m, 0, 0, off_a, 3));
        }
        if (mr_scene_mix_filter(&m, 1, 0, on_b, 3)) {
            pass_b++;
            CHECK(mr_scene_mix_filter(&m, 1, 0, off_b, 3));
        }
    }
    CHECK(pass_a > 140 && pass_a < 260);
    CHECK(pass_b > 140 && pass_b < 260);
    CHECK_EQ(mr_scene_mix_sounding(&m), 0);

    /* Skewed 75/25 split. */
    mr_scene_mix_set_xfade(&m, 250);
    pass_a = 0;
    pass_b = 0;
    for (int i = 0; i < 400; i++) {
        uint8_t on_a[3] = {0x90, 60, 100};
        uint8_t off_a[3] = {0x80, 60, 0};
        uint8_t on_b[3] = {0x90, 64, 100};
        uint8_t off_b[3] = {0x80, 64, 0};
        if (mr_scene_mix_filter(&m, 0, 0, on_a, 3)) {
            pass_a++;
            CHECK(mr_scene_mix_filter(&m, 0, 0, off_a, 3));
        }
        if (mr_scene_mix_filter(&m, 1, 0, on_b, 3)) {
            pass_b++;
            CHECK(mr_scene_mix_filter(&m, 1, 0, off_b, 3));
        }
    }
    CHECK(pass_a > 240 && pass_a < 360);
    CHECK(pass_b > 40 && pass_b < 160);
}

static void test_mix_refcount_shared_pitch(void)
{
    mr_scene_mix_t m;
    mr_scene_mix_init(&m, false);

    uint8_t on[3] = {0x90, 60, 100};
    uint8_t off[3] = {0x80, 60, 0};

    /* Side A plays note 60 at xfade=0. */
    mr_scene_mix_set_xfade(&m, 0);
    CHECK(mr_scene_mix_filter(&m, 0, 0, on, 3));
    CHECK_EQ(mr_scene_mix_sounding(&m), 1);

    /* Sweep to xfade=1000; side B also triggers note 60 -> suppressed duplicate Note-On. */
    mr_scene_mix_set_xfade(&m, MR_SCENE_XFADE_MAX);
    CHECK(!mr_scene_mix_filter(&m, 1, 0, on, 3));
    CHECK_EQ(mr_scene_mix_sounding(&m), 1);

    /* Side A releases note 60 -> suppressed Note-Off because B still holds it. */
    CHECK(!mr_scene_mix_filter(&m, 0, 0, off, 3));
    CHECK_EQ(mr_scene_mix_sounding(&m), 1);

    /* Side B releases note 60 -> Note-Off finally passes. */
    CHECK(mr_scene_mix_filter(&m, 1, 0, off, 3));
    CHECK_EQ(mr_scene_mix_sounding(&m), 0);
}

static void test_mix_allow_overlap(void)
{
    mr_scene_mix_t m;
    mr_scene_mix_init(&m, true);

    uint8_t on[3] = {0x90, 60, 100};
    uint8_t off[3] = {0x80, 60, 0};

    mr_scene_mix_set_xfade(&m, 0);
    CHECK(mr_scene_mix_filter(&m, 0, 0, on, 3));
    mr_scene_mix_set_xfade(&m, MR_SCENE_XFADE_MAX);
    CHECK(mr_scene_mix_filter(&m, 1, 0, on, 3));
    CHECK_EQ(mr_scene_mix_sounding(&m), 2);

    CHECK(mr_scene_mix_filter(&m, 0, 0, off, 3));
    CHECK_EQ(mr_scene_mix_sounding(&m), 1);
    CHECK(mr_scene_mix_filter(&m, 1, 0, off, 3));
    CHECK_EQ(mr_scene_mix_sounding(&m), 0);
}

static void test_mix_flush_side(void)
{
    mr_scene_mix_t m;
    mr_scene_mix_init(&m, false);

    uint8_t n60[3] = {0x90, 60, 100};
    uint8_t n64[3] = {0x90, 64, 100};
    uint8_t n67[3] = {0x90, 67, 100};

    mr_scene_mix_set_xfade(&m, 0);
    CHECK(mr_scene_mix_filter(&m, 0, 0, n60, 3));
    CHECK(mr_scene_mix_filter(&m, 0, 0, n64, 3));

    mr_scene_mix_set_xfade(&m, MR_SCENE_XFADE_MAX);
    CHECK(!mr_scene_mix_filter(&m, 1, 0, n64, 3)); /* shared with A */
    CHECK(mr_scene_mix_filter(&m, 1, 0, n67, 3));
    CHECK_EQ(mr_scene_mix_sounding(&m), 3);

    /* Flush A: only note 60 should emit Note-Off (note 64 is still held by B). */
    emit_buf_t buf = {0};
    mr_scene_mix_flush_side(&m, 0, capture_emit, &buf);
    CHECK_EQ(buf.n, 1);
    CHECK_EQ(buf.data[0][0], 0x80);
    CHECK_EQ(buf.data[0][1], 60);
    CHECK_EQ(mr_scene_mix_sounding(&m), 2);

    /* Flush all: emits note 64 and 67. */
    buf.n = 0;
    mr_scene_mix_flush_all(&m, capture_emit, &buf);
    CHECK_EQ(buf.n, 2);
    CHECK_EQ(mr_scene_mix_sounding(&m), 0);
}

static uint8_t stub_caps(void *ctx, uint8_t port)
{
    (void)ctx;
    return port == 0 ? HAL_PORT_CAN_IN : (port < 9 ? HAL_PORT_CAN_OUT : 0);
}
static uint32_t stub_now(void *ctx)
{
    (void)ctx;
    return 0;
}
static bool stub_write(void *ctx, uint8_t port, const uint8_t *data, uint8_t len)
{
    (void)ctx;
    (void)port;
    (void)data;
    (void)len;
    return true;
}

static void test_scene_sysex_roundtrip(void)
{
    hal_t hal = {NULL, stub_caps, stub_now, stub_write};
    app_config_t cfg;
    app_default_config(&hal, &cfg);
    cfg.route[0].chord_enabled = true;
    cfg.chord.parts[0].rhythm = CHORD_RHYTHM_UP;
    cfg.chord.parts[0].harmony = 3;
    cfg.chord.parts[0].harmony_mode = CHORD_HARMONY_TIE;
    cfg.chord.parts[0].octave = 1;
    cfg.chord.parts[2].rhythm = CHORD_RHYTHM_SEQ;
    cfg.chord.parts[2].pat_length = 8;
    cfg.dest_count = 2;
    cfg.dest[0].part = 0;
    cfg.dest[0].port = 1;
    cfg.dest[0].channel = 1;
    cfg.dest[1].part = 2;
    cfg.dest[1].port = 2;
    cfg.dest[1].channel = 4;

    app_init(&s_app_a, &hal, &cfg);

    /* Set a custom pattern on part 2 and chord memory. */
    chord_pattern_t pat = {0};
    pat.steps[0].flags = CHORD_PAT_TRIG;
    pat.steps[0].vel = 115;
    pat.steps[2].flags = CHORD_PAT_TRIG | CHORD_PAT_TIE;
    pat.steps[2].vel = 90;
    pat.steps[2].micro = -12;
    pat.steps[5].flags = CHORD_PAT_TRIG;
    pat.steps[5].vel = 120;
    pat.steps[5].count = 1;
    pat.steps[5].notes[0].note = 60;
    pat.steps[5].notes[0].vel = 100;
    pat.steps[5].notes[0].len = 240;
    app_set_pattern(&s_app_a, 2, &pat);

    chord_shape_t mem = {0};
    mem.count = 3;
    mem.intervals[0] = 0;
    mem.intervals[1] = 4;
    mem.intervals[2] = 7;
    app_set_memory(&s_app_a, &mem);

    mr_scene_t src;
    mr_scene_capture(&s_app_a, &src);

    static uint8_t syx[8192];
    size_t n = mr_scene_to_sysex(&src, syx, sizeof(syx));
    CHECK(n > 16);
    CHECK_EQ(syx[0], 0xF0);
    CHECK_EQ(syx[n - 1], 0xF7);

    mr_scene_t dst;
    memset(&dst, 0xA5, sizeof(dst));
    CHECK(mr_scene_from_sysex(&dst, syx, n));
    CHECK(dst.cfg.route[0].chord_enabled);
    CHECK_EQ(dst.cfg.chord.parts[0].rhythm, CHORD_RHYTHM_UP);
    CHECK_EQ(dst.cfg.chord.parts[0].harmony, 3);
    CHECK_EQ(dst.cfg.chord.parts[0].harmony_mode, CHORD_HARMONY_TIE);
    CHECK_EQ(dst.cfg.chord.parts[0].octave, 1);
    CHECK_EQ(dst.cfg.chord.parts[2].pat_length, 8);
    CHECK_EQ(dst.cfg.dest_count, 2);
    CHECK_EQ(dst.cfg.dest[1].channel, 4);
    CHECK_EQ(dst.patterns[2].steps[0].flags, CHORD_PAT_TRIG);
    CHECK_EQ(dst.patterns[2].steps[0].vel, 115);
    CHECK_EQ(dst.patterns[2].steps[2].flags, CHORD_PAT_TRIG | CHORD_PAT_TIE);
    CHECK_EQ(dst.patterns[2].steps[2].micro, -12);
    CHECK_EQ(dst.patterns[2].steps[5].count, 1);
    CHECK_EQ(dst.patterns[2].steps[5].notes[0].note, 60);

    /* Apply back to a fresh app_t. */
    app_config_t def_cfg;
    app_default_config(&hal, &def_cfg);
    app_init(&s_app_b, &hal, &def_cfg);
    mr_scene_apply(&s_app_b, &dst);
    CHECK_EQ(s_app_b.cfg.chord.parts[0].harmony, 3);
    CHECK_EQ(s_app_b.cfg.chord.parts[2].pat_length, 8);
    CHECK_EQ(s_app_b.patterns[2].steps[5].notes[0].note, 60);

    /* Test scene slot selector SysEx: F0 7D 'M' 'R' 04 <slot> F7. */
    uint8_t slot_msg[7] = {0xF0, 0x7D, 'M', 'R', MR_SCENE_SYSEX_SLOT, 11, 0xF7};
    uint8_t slot = 0;
    CHECK(mr_scene_sysex_slot(slot_msg, sizeof(slot_msg), &slot));
    CHECK_EQ(slot, 11);

    uint8_t bad_slot[7] = {0xF0, 0x7D, 'M', 'R', MR_SCENE_SYSEX_SLOT, 16, 0xF7};
    CHECK(!mr_scene_sysex_slot(bad_slot, sizeof(bad_slot), &slot));
}

static void test_scene_plugin_slots_and_autosave(void)
{
    mr_scene_plugin_init(&s_sp, s_slots, 48000);
    CHECK_EQ(s_sp.scene_a, 0);
    CHECK_EQ(s_sp.scene_b, 1);
    CHECK_EQ(s_sp.edit_side, 0);

    const param_desc_t *p_rhythm = param_by_key("part.rhythm");
    const param_desc_t *p_harm = param_by_key("part.harmony");
    CHECK(p_rhythm != NULL && p_harm != NULL);

    /* Edit A (slot 0): set rhythm = ARP_UP, harmony = 2. */
    mr_scene_plugin_set_param(&s_sp, p_rhythm->id, CHORD_RHYTHM_UP);
    mr_scene_plugin_set_param(&s_sp, p_harm->id, 1); /* index 1 => harmony 2 */
    CHECK_EQ(s_slots[0].cfg.chord.parts[0].rhythm, CHORD_RHYTHM_UP);
    CHECK_EQ(s_slots[0].cfg.chord.parts[0].harmony, 2);

    /* Switch Edit side to B (slot 1): still at default, then customize. */
    mr_scene_plugin_set_edit(&s_sp, 1);
    CHECK_EQ(mr_scene_plugin_get_param(&s_sp, p_harm->id), 0); /* default harmony 1 */
    mr_scene_plugin_set_param(&s_sp, p_rhythm->id, CHORD_RHYTHM_DOWN);
    mr_scene_plugin_set_param(&s_sp, p_harm->id, 2); /* harmony 3 */
    CHECK_EQ(s_slots[1].cfg.chord.parts[0].rhythm, CHORD_RHYTHM_DOWN);
    CHECK_EQ(s_slots[1].cfg.chord.parts[0].harmony, 3);
    /* Slot 0 untouched. */
    CHECK_EQ(s_slots[0].cfg.chord.parts[0].harmony, 2);

    /* Copy A -> B overwrites B's slot (slot 1) with slot 0's settings. */
    mr_scene_plugin_copy(&s_sp, 0, 1);
    CHECK_EQ(s_slots[1].cfg.chord.parts[0].rhythm, CHORD_RHYTHM_UP);
    CHECK_EQ(s_slots[1].cfg.chord.parts[0].harmony, 2);
    CHECK_EQ(mr_scene_plugin_get_param(&s_sp, p_harm->id), 1);

    /* Select slot 5 on B: fresh defaults; edit it and verify slot 1 preserved. */
    mr_scene_plugin_select(&s_sp, 1, 5);
    CHECK_EQ(mr_scene_plugin_get_param(&s_sp, p_harm->id), 0);
    mr_scene_plugin_set_param(&s_sp, p_harm->id, 3); /* harmony 4 */
    CHECK_EQ(s_slots[5].cfg.chord.parts[0].harmony, 4);
    CHECK_EQ(s_slots[1].cfg.chord.parts[0].harmony, 2);

    /* When scene_a == scene_b, editing A mirrors immediately to B's live engine. */
    mr_scene_plugin_select(&s_sp, 0, 5);
    mr_scene_plugin_set_edit(&s_sp, 0);
    mr_scene_plugin_set_param(&s_sp, p_harm->id, 1); /* harmony 2 */
    CHECK_EQ(s_sp.plug[0].cfg.chord.parts[0].harmony, 2);
    CHECK_EQ(s_sp.plug[1].cfg.chord.parts[0].harmony, 2);
}

static void test_scene_plugin_xfade_and_soak(void)
{
    mr_scene_plugin_init(&s_sp, s_slots, 48000);
    mr_scene_plugin_set_transport(&s_sp, 500000, false, 0, 0, true); /* 120 BPM */

    const param_desc_t *p_ch = param_by_key("chords");
    const param_desc_t *p_rhythm = param_by_key("part.rhythm");
    const param_desc_t *p_rate = param_by_key("part.rate");
    const param_desc_t *p_oct = param_by_key("part.octave");
    CHECK(p_ch && p_rhythm && p_rate && p_oct);

    /* Scene A (slot 0): chords on, part 0 arp UP 1/16, octave 0 (index 3 = 0). */
    mr_scene_plugin_set_edit(&s_sp, 0);
    mr_scene_plugin_set_param(&s_sp, p_ch->id, 1);
    mr_scene_plugin_set_param(&s_sp, p_rhythm->id, CHORD_RHYTHM_UP);
    mr_scene_plugin_set_param(&s_sp, p_rate->id, 13); /* 1/16 */
    mr_scene_plugin_set_param(&s_sp, p_oct->id, 3);

    /* Scene B (slot 1): chords on, part 0 arp DOWN 1/16, octave +1 (index 4 = +1). */
    mr_scene_plugin_set_edit(&s_sp, 1);
    mr_scene_plugin_set_param(&s_sp, p_ch->id, 1);
    mr_scene_plugin_set_param(&s_sp, p_rhythm->id, CHORD_RHYTHM_DOWN);
    mr_scene_plugin_set_param(&s_sp, p_rate->id, 13); /* 1/16 */
    mr_scene_plugin_set_param(&s_sp, p_oct->id, 4);

    /* Track active notes emitted per (port, ch, note) to verify zero double-ons / stuck notes. */
    uint8_t active[APP_MAX_PORTS][16][MIDI_NOTE_COUNT];
    memset(active, 0, sizeof(active));
    int total_on = 0, total_off = 0, double_ons = 0, stray_offs = 0, order_err = 0;

    static mr_plugin_event_t out[MR_SCENE_PLUG_EVENTS];
    const uint32_t blk = 256;

    /* Press a C major triad on block 0. */
    mr_plugin_event_t press[3] = {
        {.offset = 0, .len = 3, .data = {0x90, 60, 100}, .port = 0},
        {.offset = 0, .len = 3, .data = {0x90, 64, 100}, .port = 0},
        {.offset = 0, .len = 3, .data = {0x90, 67, 100}, .port = 0},
    };

    int low_notes = 0, high_notes = 0;
    for (int b = 0; b < 640; b++) {
        /* Sweep xfade smoothly 0 -> 1000 -> 0 across the run. */
        uint16_t xf = (b < 320) ? (uint16_t)((b * 1000) / 320) : (uint16_t)(((640 - b) * 1000) / 320);
        mr_scene_plugin_set_xfade(&s_sp, xf);

        /* Mid-run slot switch on side B to exercise flush_mask + held-key retrigger cleanly. */
        if (b == 240) {
            mr_scene_plugin_select(&s_sp, 1, 2);
            mr_scene_plugin_select(&s_sp, 1, 1);
        }

        const mr_plugin_event_t *in = NULL;
        uint32_t n_in = 0;
        mr_plugin_event_t rel[3] = {
            {.offset = 0, .len = 3, .data = {0x80, 60, 0}, .port = 0},
            {.offset = 0, .len = 3, .data = {0x80, 64, 0}, .port = 0},
            {.offset = 0, .len = 3, .data = {0x80, 67, 0}, .port = 0},
        };
        if (b == 0) {
            in = press;
            n_in = 3;
        } else if (b == 560) {
            in = rel;
            n_in = 3;
        }

        uint32_t got = mr_scene_plugin_process(&s_sp, in, n_in, blk, out, MR_SCENE_PLUG_EVENTS);
        uint32_t prev_off = 0;
        for (uint32_t i = 0; i < got; i++) {
            if (out[i].offset >= blk || out[i].offset < prev_off) order_err++;
            prev_off = out[i].offset;
            uint8_t st = out[i].data[0] & 0xF0u;
            uint8_t ch = out[i].data[0] & 0x0Fu;
            uint8_t note = out[i].data[1] & 0x7Fu;
            uint8_t p = out[i].port;
            if (st == 0x90 && out[i].data[2] > 0) {
                if (active[p][ch][note]) double_ons++;
                active[p][ch][note] = 1;
                total_on++;
                if (note < 72) low_notes++;
                else high_notes++;
            } else if (st == 0x80 || (st == 0x90 && out[i].data[2] == 0)) {
                if (!active[p][ch][note]) stray_offs++;
                active[p][ch][note] = 0;
                total_off++;
            }
        }
    }

    CHECK_EQ(order_err, 0);
    CHECK_EQ(double_ons, 0);
    CHECK_EQ(stray_offs, 0);
    CHECK(total_on > 20);
    CHECK(low_notes > 5);
    CHECK(high_notes > 5);
    CHECK_EQ(total_on, total_off);
    CHECK_EQ(mr_scene_plugin_sounding_count(&s_sp), 0);

    int still_on = 0;
    for (int p = 0; p < APP_MAX_PORTS; p++)
        for (int c = 0; c < 16; c++)
            for (int n = 0; n < MIDI_NOTE_COUNT; n++) still_on += active[p][c][n];
    CHECK_EQ(still_on, 0);
}

void run_scenes_tests(void)
{
    printf("scenes:\n");
    RUN_TEST(test_mix_endpoints);
    RUN_TEST(test_mix_probability_split);
    RUN_TEST(test_mix_refcount_shared_pitch);
    RUN_TEST(test_mix_allow_overlap);
    RUN_TEST(test_mix_flush_side);
    RUN_TEST(test_scene_sysex_roundtrip);
    RUN_TEST(test_scene_plugin_slots_and_autosave);
    RUN_TEST(test_scene_plugin_xfade_and_soak);
}
