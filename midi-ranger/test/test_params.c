/*
 * Parameter table (R6): IDs and value counts are frozen (saved projects store
 * values by ID, as index/(count-1)), every value round-trips, and the table,
 * settings SysEx and live changes agree.
 */
#include <string.h>

#include "fake_hal.h"
#include "mr_plugin.h"
#include "params.h"
#include "settings.h"
#include "test.h"

/* Append only. Changing a line here breaks every saved project.
 * (Renumbered once for 8 outs, 2026-11-15, and once for 16 parts, 2026-11-17 (plan/04): per-part
 * params take 16 IDs each; "outputs" and "out.channel" went: destinations replace them.) */
static const struct {
    const char *key;
    uint16_t id;
    uint8_t count, instances;
} k_frozen[] = {
    {"bypass", 0, 2, 1},               {"chords", 1, 2, 1},               {"settle", 2, 101, 1},
    {"panic", 3, 2, 1},                {"part.plays", 4, 22, 16},          {"part.inversion", 20, 4, 16},
    {"part.octave", 36, 7, 16},        {"part.voices", 52, 4, 16},        {"part.rhythm", 68, 10, 16},
    {"part.rate", 84, 17, 16},         {"part.gate", 100, 20, 16},        {"part.span", 116, 4, 16},
    {"part.strum", 132, 21, 16},       {"ens.pattern", 148, 4, 1},        {"ens.deal", 149, 5, 1},
    {"ens.rate", 150, 17, 1},          {"ens.gate", 151, 20, 1},          {"ens.span", 152, 4, 1},
    {"ens.density", 153, 16, 1},       {"part.follow", 154, 16, 16},      {"part.delay", 170, 10, 16},
    {"part.shift", 186, 25, 16},       {"part.level", 202, 19, 16},       {"steps.length", 218, 8, 1},
    {"step.part", 219, 18, 8},         {"step.tone", 227, 8, 8},          {"detect.mode", 235, 4, 1},
    {"detect.key", 236, 12, 1},        {"detect.scale", 237, 5, 1},       {"part.velocity", 238, 6, 16},
    {"part.humanize", 254, 11, 16},    {"part.swing", 270, 6, 16},        {"part.strum_dir", 286, 3, 16},
    {"part.balance", 302, 7, 16},      {"latch", 318, 2, 1},              {"ens.swing", 319, 6, 1},
    {"detect.reach", 320, 2, 1},       {"part.reach", 321, 3, 16},        {"part.chance", 337, 21, 16},
    {"part.cond", 353, 44, 16},        {"part.neighbor", 369, 16, 16},    {"part.rand_oct", 385, 21, 16},
    {"part.rand_note", 401, 21, 16},   {"part.ratchet", 417, 21, 16},     {"part.ratchet_max", 433, 3, 16},
    {"part.lock", 449, 5, 16},         {"part.seed", 465, 100, 16},       {"fill", 481, 2, 1},
    {"part.vintage", 482, 21, 16},     {"part.drift", 498, 3, 16},        {"part.bend_range", 514, 24, 16},
    {"part.clock", 530, 2, 16},        {"part.pat_length", 546, 64, 16},  {"part.quantize", 562, 11, 16},
    {"edit.part", 578, 16, 1},         {"rec", 579, 2, 1},                {"rec.undo", 580, 2, 1},
    {"rec.clear", 581, 2, 1},          {"part.seq_mode", 582, 4, 16},     {"part.seq_gate", 598, 2, 16},
    {"pat.reset", 614, 6, 1},          {"rec.source", 615, 3, 1},         {"rec.split", 616, 128, 1},
    {"rec.auto", 617, 2, 1},           {"part.seq_shift", 618, 49, 16},
    {"part.mute", 634, 2, 16},         {"part.solo", 650, 2, 16},         {"part.gain", 666, 31, 16},        {"part.nudge", 682, 51, 16},
    {"part.harmony", 698, 4, 16},      {"part.harmony_mode", 714, 2, 16},
    {"scene.xfade", 730, 101, 1},      {"scene.a", 731, 16, 1},           {"scene.b", 732, 16, 1},           {"scene.edit", 733, 2, 1},
};

static void test_ids_are_frozen(void)
{
    size_t n = sizeof k_frozen / sizeof k_frozen[0];
    CHECK_EQ(param_count(), n); /* a new param: add it to k_frozen too */
    for (size_t i = 0; i < n; i++) {
        const param_desc_t *d = param_by_key(k_frozen[i].key);
        CHECK(d != NULL);
        if (!d) continue;
        CHECK_EQ(d->id, k_frozen[i].id);
        CHECK_EQ(d->count, k_frozen[i].count);
        CHECK_EQ(param_instances(d), k_frozen[i].instances);
    }
    CHECK_EQ(param_by_key("bypass")->id, PARAM_ID_BYPASS);
    CHECK_EQ(param_by_key("latch")->id, PARAM_ID_LATCH);
    CHECK_EQ(param_by_key("edit.part")->id, PARAM_ID_EDIT_PART);
    CHECK_EQ(param_by_key("part.mute")->id, PARAM_ID_PART_MUTE);
    CHECK_EQ(param_by_key("part.solo")->id, PARAM_ID_PART_SOLO);
    CHECK_EQ(param_by_key("part.gain")->id, PARAM_ID_PART_GAIN);
}

/* IDs 0..PARAM_ID_END-1 each belong to exactly one instance; names fit the screen. */
static void test_ids_dense_and_names_short(void)
{
    for (uint16_t id = 0; id < PARAM_ID_END; id++) {
        int owners = 0;
        for (size_t i = 0; i < param_count(); i++) {
            const param_desc_t *d = param_at(i);
            if (id >= d->id && id < d->id + param_instances(d)) owners++;
        }
        CHECK_EQ(owners, 1);
    }
    CHECK(param_find(PARAM_ID_END, NULL) == NULL);
    for (size_t i = 0; i < param_count(); i++) {
        const param_desc_t *d = param_at(i);
        CHECK(strlen(d->short_name) <= 8);
        CHECK(d->count >= 2);
        CHECK(param_by_key(d->key) == d); /* keys unique */
        if (i > 0) CHECK(d->id > param_at(i - 1)->id);
    }
}

/* Every value of every (non-platform) instance: set -> get gives it back. */
static void test_every_value_round_trips(void)
{
    long bad = 0;
    for (size_t i = 0; i < param_count(); i++) {
        const param_desc_t *d = param_at(i);
        if (d->apply == PARAM_APPLY_PLATFORM) continue;
        for (uint8_t inst = 0; inst < param_instances(d); inst++) {
            for (uint8_t v = 0; v < d->count; v++) {
                app_config_t c;
                param_default_config(&c);
                param_set(d, &c, inst, v);
                if (param_get(d, &c, inst) != v) {
                    bad++;
                    fprintf(stderr, "  %s[%u] = %u reads back %u\n", d->key, inst, v, param_get(d, &c, inst));
                }
            }
        }
    }
    CHECK_EQ(bad, 0);
}

static void test_defaults_and_text(void)
{
    char buf[32];
    const param_desc_t *gate = param_by_key("part.gate"), *oct = param_by_key("part.octave"),
                       *shift = param_by_key("part.shift"), *rate = param_by_key("part.rate"),
                       *follow = param_by_key("part.follow");
    CHECK_EQ(param_default(gate, 0), 9); /* 50% */
    param_format(gate, 9, buf, sizeof buf);
    CHECK(strcmp(buf, "50%") == 0);
    CHECK_EQ(param_default(oct, 2), 3); /* 0 */
    param_format(oct, 4, buf, sizeof buf);
    CHECK(strcmp(buf, "+1") == 0);
    param_format(shift, 0, buf, sizeof buf);
    CHECK(strcmp(buf, "-12 st") == 0);
    CHECK_EQ(param_default(rate, 0), CHORD_RATE_DEFAULT);
    param_format(rate, CHORD_RATE_DEFAULT, buf, sizeof buf);
    CHECK(strcmp(buf, "1/16") == 0);
    CHECK_EQ(param_default(follow, 0), 1); /* part 1 follows part 2 ... */
    CHECK_EQ(param_default(follow, 3), 2); /* ... part 4 follows part 3 */
    CHECK_EQ(param_default(param_by_key("settle"), 0), 15);
    CHECK_EQ(param_default(param_by_key("chords"), 0), 1);
    param_title(param_by_key("part.inversion"), 1, buf, sizeof buf);
    CHECK(strcmp(buf, "Part 2 inversion") == 0);
    param_title(param_by_key("step.tone"), 7, buf, sizeof buf);
    CHECK(strcmp(buf, "Step 8 tone") == 0);
    /* one part at a time: per-part controls follow the selection, global ones don't */
    CHECK_EQ(param_edit_id(gate, 3), gate->id + 3);
    CHECK_EQ(param_edit_id(gate, 15), gate->id + 15);
    CHECK_EQ(param_edit_id(gate, 200), gate->id); /* out of range: part 1 */
    CHECK_EQ(param_edit_id(param_by_key("detect.mode"), 3), param_by_key("detect.mode")->id);
    CHECK_EQ(param_edit_id(param_by_key("step.part"), 3), param_by_key("step.part")->id);
    CHECK_EQ(param_by_key("edit.part")->count, PARAM_PARTS);
    CHECK_EQ(PARAM_PARTS, 16);
    CHECK_EQ(param_format(gate, 9, buf, 3), 2); /* truncates, stays terminated */
    CHECK(strcmp(buf, "50") == 0);
}

/* Settings SysEx carries every table setting: set a non-default value on each,
 * write, read into defaults, and get it back. */
static void test_settings_carry_every_param(void)
{
    long bad = 0;
    for (size_t i = 0; i < param_count(); i++) {
        const param_desc_t *d = param_at(i);
        if (d->apply == PARAM_APPLY_PLATFORM) continue;
        for (uint8_t inst = 0; inst < param_instances(d); inst++) {
            app_config_t a, b;
            fake_reset();
            app_default_config(&fake_hal, &a);
            uint8_t v = (uint8_t)((param_get(d, &a, inst) + 1u) % d->count);
            param_set(d, &a, inst, v);
            uint8_t blob[SETTINGS_MAX_BYTES];
            size_t n = settings_write(&a, blob, sizeof blob);
            app_default_config(&fake_hal, &b);
            if (!n || !settings_read(&b, blob, n) || param_get(d, &b, inst) != v) {
                bad++;
                fprintf(stderr, "  %s[%u] lost in settings\n", d->key, inst);
            }
        }
    }
    CHECK_EQ(bad, 0);
}

/* app_set_param: the panel's way in. A part change re-voices what's sounding. */
static void test_app_set_param_live(void)
{
    fake_reset();
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.route[0].out_mask = 0x02;
    app_init(&fake_app, &fake_hal, &cfg);
    const uint8_t on[] = {0x90, 48, 100};
    for (int k = 0; k < 3; k++) app_feed(&fake_app, 0, on[k]);
    for (int t = 0; t < 20; t++) {
        fake_now++;
        app_tick(&fake_app);
    }
    CHECK_EQ(fake_out_len[1], 9); /* C E G */
    fake_out_len[1] = 0;
    /* instance 1 = part 1, which plays port 1 (the fake board's default destinations) */
    uint16_t inv_out1 = (uint16_t)(param_by_key("part.inversion")->id + 1);
    CHECK(app_set_param(&fake_app, inv_out1, 1));
    CHECK_EQ(app_get_param(&fake_app, inv_out1), 1);
    CHECK_EQ(fake_out_len[1], 6); /* C off, C an octave up on: E G keep sounding */
    CHECK(app_set_param(&fake_app, param_by_key("detect.mode")->id, CHORD_MODE_DIATONIC));
    CHECK_EQ(app_config(&fake_app)->chord.mode, CHORD_MODE_DIATONIC);
    CHECK(!app_set_param(&fake_app, param_by_key("panic")->id, 1)); /* platform's job */
    CHECK(!app_set_param(&fake_app, PARAM_ID_END, 0));
}

static void test_plugin_set_param(void)
{
    static mr_plugin_t p;
    mr_plugin_init(&p, 48000);
    mr_plugin_set_param(&p, (uint16_t)(param_by_key("part.octave")->id + 1), 1); /* part 2: -2 */
    CHECK_EQ(mr_plugin_part(&p, 1)->octave, -2);
    CHECK_EQ(mr_plugin_get_param(&p, (uint16_t)(param_by_key("part.octave")->id + 1)), 1);
    mr_plugin_set_param(&p, (uint16_t)(param_by_key("part.octave")->id + 15), 6); /* part 16: +3 */
    CHECK_EQ(mr_plugin_part(&p, 15)->octave, 3);
    mr_plugin_set_param(&p, param_by_key("chords")->id, 0);
    CHECK(!p.cfg.route[0].chord_enabled && !p.app.cfg.route[0].chord_enabled);
    mr_plugin_set_param(&p, param_by_key("latch")->id, 1);
    CHECK(p.app.cfg.chord.latch == 1);
    mr_plugin_set_param(&p, (uint16_t)(param_by_key("step.part")->id + 7), 17);
    CHECK_EQ(mr_plugin_ensemble(&p)->steps[7].port, CHORD_STEP_ALL);
    mr_plugin_set_param(&p, (uint16_t)(param_by_key("step.part")->id + 6), 1);
    CHECK_EQ(mr_plugin_ensemble(&p)->steps[6].port, 0); /* Part 1 = part 0 */
    mr_plugin_set_param(&p, (uint16_t)(param_by_key("step.part")->id + 5), 0);
    CHECK_EQ(mr_plugin_ensemble(&p)->steps[5].port, CHORD_STEP_REST);
}

/* "Export for board": plug-in values -> a board config + patterns as one SysEx stream,
 * which a board (an app with a MIDI IN) takes in byte by byte and ends up running. */
static void test_board_export(void)
{
    static uint8_t values[PARAM_ID_END];
    for (size_t i = 0; i < param_count(); i++) {
        const param_desc_t *d = param_at(i);
        for (uint8_t inst = 0; inst < param_instances(d); inst++) values[d->id + inst] = param_default(d, inst);
    }
    values[param_by_key("part.octave")->id + 1] = 1;       /* part 2: -2 */
    values[param_by_key("pat.reset")->id] = 2;             /* 2 bars */
    values[param_by_key("detect.mode")->id] = CHORD_MODE_FINGERED;
    /* Part 1 -> Out 1 ch 1, part 2 -> Out 4 ch 10 an octave up, and doubled on Out 1 ch 3 */
    const app_dest_t dests[] = {{0, 1, 0, 0}, {1, 4, 9, 1}, {1, 1, 2, 0}};
    app_config_t cfg;
    mr_plugin_board_config(&cfg, values, PARAM_ID_END, dests, 3);
    CHECK_EQ(cfg.route[0].out_mask, 0xFFFF); /* all 16 parts */
    CHECK(cfg.route[0].chord_enabled && cfg.dir[0] == PORT_IN && cfg.dir[8] == PORT_OUT && cfg.dir[9] == PORT_OFF);
    CHECK_EQ(cfg.clock_mode, CLOCK_FOLLOW);
    CHECK_EQ(cfg.clock_in_port, 0);
    CHECK_EQ(cfg.dest_count, 3);
    CHECK_EQ(cfg.dest[1].port, 4);
    CHECK_EQ(cfg.dest[1].channel, 9);
    CHECK_EQ(cfg.dest[1].octave, 1);
    CHECK_EQ(cfg.chord.parts[1].octave, -2);

    static chord_pattern_t pats[CHORD_MAX_PARTS];
    memset(pats, 0, sizeof pats);
    pats[2].steps[5].flags = CHORD_PAT_TRIG;
    pats[2].steps[5].vel = 77;
    static uint8_t dump[SETTINGS_DUMP_MAX];
    size_t n = settings_dump_sysex(&cfg, pats, 0xFFFF /* parts 1-16 */, dump, sizeof dump);
    CHECK(n > 0);
    CHECK_EQ(settings_dump_sysex(&cfg, pats, 0xFFFF, dump, 100), 0);

    fake_reset(); /* the board: 1 IN + 5 OUT, a pattern left over on part 1 */
    app_config_t board;
    app_default_config(&fake_hal, &board);
    app_init(&fake_app, &fake_hal, &board);
    chord_pattern_t old = {0};
    old.steps[0].flags = CHORD_PAT_TRIG;
    app_set_pattern(&fake_app, 1, &old);
    uint8_t applied = fake_app.settings_applied;
    for (size_t i = 0; i < n; i++) app_feed(&fake_app, 0, dump[i]);
    const app_config_t *got = app_config(&fake_app);
    CHECK_EQ((uint8_t)(fake_app.settings_applied - applied), 1);
    CHECK_EQ(fake_app.patterns_applied, 16);
    CHECK_EQ(got->route[0].out_mask, 0xFFFF);
    CHECK_EQ(got->dest_count, 3); /* the destinations came along */
    CHECK_EQ(got->dest[1].port, 4);
    CHECK_EQ(got->dest[1].channel, 9);
    CHECK_EQ(got->dest[1].octave, 1);
    CHECK_EQ(got->chord.parts[1].octave, -2);
    CHECK_EQ(got->chord.pat_reset, 2);
    CHECK_EQ(got->chord.mode, CHORD_MODE_FINGERED);
    CHECK_EQ(got->clock_mode, CLOCK_FOLLOW);
    CHECK_EQ(app_pattern(&fake_app, 2)->steps[5].vel, 77);
    CHECK_EQ(app_pattern(&fake_app, 1)->steps[0].flags, 0); /* cleared: the dump has every part */
    CHECK_EQ(app_stats(&fake_app)->patterns_dropped, 0);
}

void run_params_tests(void)
{
    printf("params\n");
    RUN_TEST(test_ids_are_frozen);
    RUN_TEST(test_ids_dense_and_names_short);
    RUN_TEST(test_every_value_round_trips);
    RUN_TEST(test_defaults_and_text);
    RUN_TEST(test_settings_carry_every_param);
    RUN_TEST(test_app_set_param_live);
    RUN_TEST(test_plugin_set_param);
    RUN_TEST(test_board_export);
}
