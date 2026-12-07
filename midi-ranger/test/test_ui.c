/*
 * Panel tests (src/ui, M16): pages cover every setting, encoders edit the right
 * parameter instance, part / page selection, the view model, chord names; and
 * the panel driving a real app through app_set_param.
 */
#include <string.h>

#include "fake_hal.h"
#include "panel.h"
#include "strbuf.h"
#include "test.h"

/* ---- a host backed by an array of parameter values ------------------------ */

typedef struct {
    uint8_t v[PARAM_ID_END];
    int sets;
    uint16_t last_id;
} fake_params_t;

static fake_params_t s_fp;

static uint8_t fp_get(void *ctx, uint16_t id) { return id < PARAM_ID_END ? ((fake_params_t *)ctx)->v[id] : 0; }

static void fp_set(void *ctx, uint16_t id, uint8_t index)
{
    fake_params_t *f = ctx;
    if (id < PARAM_ID_END) f->v[id] = index;
    f->sets++;
    f->last_id = id;
}

static size_t fp_status(void *ctx, char *buf, size_t cap)
{
    (void)ctx;
    chord_harmony_t h = {3, 62, {0, 3, 7, 0}, 100, 0, 0};
    return mr_panel_chord_name(&h, buf, cap);
}

static void fp_reset(void)
{
    memset(&s_fp, 0, sizeof s_fp);
    for (size_t i = 0; i < param_count(); i++) {
        const param_desc_t *d = param_at(i);
        for (uint8_t inst = 0; inst < param_instances(d); inst++) s_fp.v[d->id + inst] = param_default(d, inst);
    }
}

static mr_panel_t s_panel;

static void panel_on_fake(void)
{
    fp_reset();
    mr_panel_host_t h = {.ctx = &s_fp, .get = fp_get, .set = fp_set, .status = fp_status};
    mr_panel_init(&s_panel, &h);
}

static int page_of(const char *title)
{
    for (size_t i = 0; i < mr_panel_page_count(); i++) {
        if (strcmp(mr_panel_page_at(i)->title, title) == 0) return (int)i;
    }
    return -1;
}

/* ---- tests ------------------------------------------------------------------ */

static void test_ui_pages_cover_every_setting(void)
{
    int seen[PARAM_ID_END] = {0};
    for (size_t pg = 0; pg < mr_panel_page_count(); pg++) {
        const mr_panel_page_t *page = mr_panel_page_at(pg);
        CHECK(strlen(page->title) <= 8);
        bool any_part = false;
        for (int k = 0; k < MR_PANEL_KNOBS; k++) {
            if (!page->keys[k]) continue;
            const param_desc_t *d = param_by_key(page->keys[k]);
            CHECK(d != NULL);
            if (!d) {
                fprintf(stderr, "  unknown key %s\n", page->keys[k]);
                continue;
            }
            CHECK(d->scope != PARAM_SCOPE_STEP);
            CHECK(strlen(d->short_name) <= 8);
            any_part |= d->scope == PARAM_SCOPE_PART;
            seen[d->id]++;
        }
        /* a part page has a per-part setting (the Dest page edits the part's destinations) */
        CHECK(page->kind != MR_PANEL_PART || any_part);
    }
    /* Every setting a player would change is on exactly one page. Not on a page:
     * per-step settings (the ensemble step list), and platform switches and panel state. */
    static const char *const off_panel[] = {"bypass", "panic", "fill", "edit.part",
                                            "rec", "rec.undo", "rec.clear",
                                            "scene.xfade", "scene.a", "scene.b", "scene.edit"};
    for (size_t i = 0; i < param_count(); i++) {
        const param_desc_t *d = param_at(i);
        if (d->scope == PARAM_SCOPE_STEP) continue;
        bool skip = false;
        for (size_t s = 0; s < sizeof off_panel / sizeof off_panel[0]; s++) skip |= strcmp(d->key, off_panel[s]) == 0;
        if (skip) {
            CHECK_EQ(seen[d->id], 0);
            continue;
        }
        if (seen[d->id] != 1) fprintf(stderr, "  %s is on %d pages\n", d->key, seen[d->id]);
        CHECK_EQ(seen[d->id], 1);
    }
}

static void test_ui_knob_edits_the_selected_part(void)
{
    panel_on_fake();
    const param_desc_t *rhythm = param_by_key("part.rhythm"), *gate = param_by_key("part.gate");
    mr_panel_set_page(&s_panel, (uint8_t)page_of("Rhythm"));
    mr_panel_encoder(&s_panel, MR_PANEL_ENC_PART, 2); /* Part 3 */
    CHECK_EQ(mr_panel_part(&s_panel), 2);
    CHECK_EQ(s_fp.v[param_by_key("edit.part")->id], 2); /* the selection is the host's edit.part */

    mr_panel_encoder(&s_panel, 1, 1); /* knob 1 = Rhythm: Hold -> Arp up */
    CHECK_EQ(s_fp.last_id, rhythm->id + 2);
    CHECK_EQ(s_fp.v[rhythm->id + 2], CHORD_RHYTHM_UP);
    CHECK_EQ(s_fp.v[rhythm->id + 0], CHORD_RHYTHM_HOLD); /* the other parts untouched */

    uint8_t g = s_fp.v[gate->id + 2];
    mr_panel_encoder(&s_panel, 3, -2); /* knob 3 = Gate, 2 steps down */
    CHECK_EQ(s_fp.v[gate->id + 2], g - 2);
    mr_panel_encoder(&s_panel, 3, -100); /* clamps at the bottom */
    CHECK_EQ(s_fp.v[gate->id + 2], 0);
    int sets = s_fp.sets;
    mr_panel_encoder(&s_panel, 3, -1); /* already there: no edit */
    CHECK_EQ(s_fp.sets, sets);
    mr_panel_encoder(&s_panel, 3, 1000);
    CHECK_EQ(s_fp.v[gate->id + 2], gate->count - 1);
    mr_panel_encoder(&s_panel, 5, 1); /* knob 5 = Swing */
    CHECK_EQ(s_fp.last_id, param_by_key("part.swing")->id + 2);

    /* An empty knob does nothing. */
    mr_panel_set_page(&s_panel, (uint8_t)page_of("Echo"));
    sets = s_fp.sets;
    mr_panel_encoder(&s_panel, 5, 1);
    CHECK_EQ(s_fp.sets, sets);

    /* Global pages ignore the part. */
    mr_panel_set_page(&s_panel, (uint8_t)page_of("Detect"));
    mr_panel_encoder(&s_panel, 1, 1);
    CHECK_EQ(s_fp.last_id, param_by_key("detect.mode")->id);
}

static void test_ui_part_and_page_select(void)
{
    panel_on_fake();
    mr_panel_encoder(&s_panel, MR_PANEL_ENC_PART, 50);
    CHECK_EQ(mr_panel_part(&s_panel), 15); /* stops at Part 16 */
    mr_panel_encoder(&s_panel, MR_PANEL_ENC_PART, -90);
    CHECK_EQ(mr_panel_part(&s_panel), 0);
    mr_panel_select_part(&s_panel, 16); /* there's no Part 17: ignored */
    CHECK_EQ(mr_panel_part(&s_panel), 0);
    mr_panel_select_part(&s_panel, 12);
    CHECK_EQ(mr_panel_part(&s_panel), 12);
    mr_panel_select_part(&s_panel, 0);

    int n = (int)mr_panel_page_count();
    CHECK_EQ(s_panel.page, 0);
    mr_panel_encoder(&s_panel, MR_PANEL_ENC_PAGE, -1); /* wraps */
    CHECK_EQ(s_panel.page, n - 1);
    mr_panel_encoder(&s_panel, MR_PANEL_ENC_PAGE, 2);
    CHECK_EQ(s_panel.page, 1);
    mr_panel_encoder(&s_panel, 2, 1);
    CHECK_EQ(s_panel.touched, 1);
    mr_panel_encoder(&s_panel, MR_PANEL_ENC_PAGE, 1); /* a new page forgets the touch */
    CHECK_EQ(s_panel.touched, MR_PANEL_NO_CELL);
}

static void test_ui_view(void)
{
    panel_on_fake();
    mr_panel_select_part(&s_panel, 1);
    mr_panel_set_page(&s_panel, (uint8_t)page_of("Rhythm"));
    mr_panel_encoder(&s_panel, 1, 1);
    mr_panel_view_t v;
    mr_panel_view(&s_panel, &v);
    CHECK(strcmp(v.title, "Rhythm") == 0);
    CHECK(strcmp(v.part, "Part 2") == 0);
    CHECK(strcmp(v.status, "Dm") == 0);
    CHECK(v.part_page);
    CHECK_EQ(v.parts, 16);
    CHECK_EQ(v.part_index, 1);
    CHECK_EQ(v.pages, (int)mr_panel_page_count());
    CHECK_EQ(v.touched, 0);
    CHECK(v.cell[0].used && strcmp(v.cell[0].name, "Rhythm") == 0 && strcmp(v.cell[0].value, "Arp up") == 0);
    CHECK(strcmp(v.cell[1].name, "Rate") == 0 && strcmp(v.cell[1].value, "1/16") == 0);
    CHECK(strcmp(v.cell[2].value, "50%") == 0);
    CHECK_EQ(v.cell[0].id, param_by_key("part.rhythm")->id + 1);
    CHECK_EQ(v.cell[0].count, CHORD_NUM_RHYTHMS);

    mr_panel_set_page(&s_panel, (uint8_t)page_of("Echo"));
    mr_panel_view(&s_panel, &v);
    CHECK(v.cell[3].used && !v.cell[4].used);
    mr_panel_set_page(&s_panel, (uint8_t)page_of("Detect"));
    mr_panel_view(&s_panel, &v);
    CHECK(!v.part_page);
}

static void test_ui_chord_names(void)
{
    static const struct {
        uint8_t count, root, iv[4];
        int8_t inv;
        const char *want;
    } cases[] = {
        {3, 60, {0, 4, 7, 0}, 0, "C"},          {3, 62, {0, 3, 7, 0}, 0, "Dm"},
        {4, 67, {0, 4, 7, 10}, 0, "G7"},        {4, 66, {0, 4, 7, 11}, 0, "F#maj7"},
        {4, 70, {0, 3, 6, 10}, 0, "A#m7b5"},    {4, 57, {0, 3, 7, 10}, 0, "Am7"},
        {3, 59, {0, 3, 6, 0}, 0, "Bdim"},       {3, 60, {0, 5, 7, 0}, 0, "Csus4"},
        {3, 60, {0, 4, 7, 0}, 2, "C +2"},       {3, 60, {0, 4, 7, 0}, -1, "C -1"},
        {4, 60, {0, 3, 6, 9}, 0, "Cdim7"},      {1, 64, {0, 0, 0, 0}, 0, "E"},
        {3, 60, {0, 1, 2, 0}, 0, "C?"},         {4, 48, {0, 4, 7, 16}, 0, "C"}, /* a 10th folds */
    };
    char buf[24];
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        chord_harmony_t h = {0};
        h.count = cases[i].count;
        h.root = cases[i].root;
        memcpy(h.intervals, cases[i].iv, 4);
        h.inversion = cases[i].inv;
        size_t n = mr_panel_chord_name(&h, buf, sizeof buf);
        if (strcmp(buf, cases[i].want) != 0) fprintf(stderr, "  chord %zu: '%s' != '%s'\n", i, buf, cases[i].want);
        CHECK(strcmp(buf, cases[i].want) == 0);
        CHECK_EQ(n, strlen(cases[i].want));
    }
    chord_harmony_t silent = {0};
    mr_panel_chord_name(&silent, buf, sizeof buf);
    CHECK(strcmp(buf, "-") == 0);
    char tiny[3];
    chord_harmony_t h = {4, 66, {0, 4, 7, 11}, 100, 0, 0};
    CHECK_EQ(mr_panel_chord_name(&h, tiny, sizeof tiny), 2); /* truncated, terminated */
    CHECK(strcmp(tiny, "F#") == 0);
}

/* ---- the panel on a running app (how the firmware will host it) ------------ */

static uint8_t s_edit_part;

static uint8_t app_get(void *ctx, uint16_t id)
{
    const param_desc_t *d = param_find(id, NULL);
    if (d == param_by_key("edit.part")) return s_edit_part;
    return app_get_param(ctx, id);
}

static void app_set(void *ctx, uint16_t id, uint8_t index)
{
    if (param_find(id, NULL) == param_by_key("edit.part")) s_edit_part = index;
    else app_set_param(ctx, id, index);
}

static size_t app_status(void *ctx, char *buf, size_t cap)
{
    return mr_panel_chord_name(app_harmony(ctx), buf, cap);
}

static void test_ui_drives_an_app(void)
{
    fake_reset();
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    app_init(&fake_app, &fake_hal, &cfg);
    s_edit_part = 0;
    mr_panel_host_t h = {.ctx = &fake_app, .get = app_get, .set = app_set, .status = app_status};
    mr_panel_init(&s_panel, &h);

    mr_panel_encoder(&s_panel, MR_PANEL_ENC_PART, 2); /* Part 3 = parts[2] */
    mr_panel_set_page(&s_panel, (uint8_t)page_of("Voice 1"));
    mr_panel_encoder(&s_panel, 4, -1); /* Octave -1 */
    CHECK_EQ(app_config(&fake_app)->chord.parts[2].octave, -1);
    CHECK_EQ(app_config(&fake_app)->chord.parts[1].octave, 0);
    mr_panel_set_page(&s_panel, (uint8_t)page_of("Voice 2"));
    mr_panel_encoder(&s_panel, 1, 2); /* Harmony 1 -> 3 */
    mr_panel_encoder(&s_panel, 2, 1); /* Retrigger -> Leapfrog */
    CHECK_EQ(app_config(&fake_app)->chord.parts[2].harmony, 3);
    CHECK_EQ(app_config(&fake_app)->chord.parts[2].harmony_mode, CHORD_HARMONY_TIE);
    CHECK(page_of("Ens 1") >= 0 && page_of("Ens 2") >= 0);
    mr_panel_set_page(&s_panel, (uint8_t)page_of("Rhythm"));
    mr_panel_encoder(&s_panel, 1, 4); /* Hold -> Chord */
    CHECK_EQ(app_config(&fake_app)->chord.parts[2].rhythm, CHORD_RHYTHM_CHORD);
    mr_panel_set_page(&s_panel, (uint8_t)page_of("Detect"));
    mr_panel_encoder(&s_panel, 1, 2); /* Casio -> Diatonic */
    CHECK_EQ(app_config(&fake_app)->chord.mode, CHORD_MODE_DIATONIC);

    /* The status line shows the chord being played. */
    mr_panel_view_t v;
    mr_panel_view(&s_panel, &v);
    CHECK(strcmp(v.status, "-") == 0);
    app_feed(&fake_app, 0, 0x90);
    app_feed(&fake_app, 0, 62);
    app_feed(&fake_app, 0, 100);
    fake_now += 50;
    app_tick(&fake_app);
    mr_panel_view(&s_panel, &v);
    CHECK(strcmp(v.status, "Dm") == 0); /* Diatonic, C major: D = ii */
}

/* ---- the Dest page (plan/04 D4), on a running app --------------------------- */

static const app_dest_t *app_dests(void *ctx, uint8_t *count)
{
    const app_config_t *c = app_config(ctx);
    *count = c->dest_count;
    return c->dest;
}

static void app_dest_edit(void *ctx, uint8_t part, uint8_t port, uint8_t ch, int delta, bool toggle)
{
    app_config_t c = *app_config(ctx);
    if (toggle) app_dest_toggle(c.dest, &c.dest_count, part, port, ch);
    else app_dest_octave(c.dest, c.dest_count, part, port, ch, delta);
    app_set_dests(ctx, c.dest, c.dest_count);
}
static void app_toggle(void *ctx, uint8_t part, uint8_t port, uint8_t ch) { app_dest_edit(ctx, part, port, ch, 0, true); }
static void app_octave(void *ctx, uint8_t part, uint8_t port, uint8_t ch, int delta)
{
    app_dest_edit(ctx, part, port, ch, delta, false);
}

/* Ports 1 and 3 are destinations ("Out 1", "Out 3"); port 3 channel 10 is "drums". */
static size_t app_port_name(void *ctx, uint8_t port, char *buf, size_t cap)
{
    (void)ctx;
    if (port != 1 && port != 3) return 0;
    strbuf_t s = sb_init(buf, cap);
    sb_str(&s, "Out ");
    sb_int(&s, port, false);
    return s.len;
}
static size_t app_channel_name(void *ctx, uint8_t port, uint8_t ch, char *buf, size_t cap)
{
    (void)ctx;
    strbuf_t s = sb_init(buf, cap);
    if (port == 3 && ch == 9) sb_str(&s, "drums");
    return s.len;
}

static const mr_panel_cell_t *dest_cell(mr_panel_view_t *v, int k)
{
    mr_panel_view(&s_panel, v);
    return &v->cell[k];
}

/* UNSOLO ALL / UNMUTE ALL (mr_panel_mix_toggle): a press clears every solo (remembered), mutes
 * untouched; the next, with none set, brings them back; a press with nothing either way: nothing. */
static void test_ui_mix_toggle(void)
{
    panel_on_fake();
    const param_desc_t *solo = param_by_key("part.solo"), *mute = param_by_key("part.mute");
    uint16_t mem = 0;
    mr_panel_mix_toggle(&s_panel.host, &mem, true);
    CHECK_EQ(mr_panel_mix_mask(&s_panel.host, true), 0);
    CHECK_EQ(mem, 0);
    s_fp.v[solo->id + 1] = 1, s_fp.v[solo->id + 4] = 1, s_fp.v[mute->id + 7] = 1;
    CHECK_EQ(mr_panel_mix_mask(&s_panel.host, true), 0x12);
    mr_panel_mix_toggle(&s_panel.host, &mem, true);
    CHECK_EQ(mr_panel_mix_mask(&s_panel.host, true), 0);
    CHECK_EQ(mem, 0x12);
    CHECK_EQ(mr_panel_mix_mask(&s_panel.host, false), 0x80);
    mr_panel_mix_toggle(&s_panel.host, &mem, true);
    CHECK_EQ(mr_panel_mix_mask(&s_panel.host, true), 0x12);
    uint16_t mmem = 0;
    mr_panel_mix_toggle(&s_panel.host, &mmem, false);
    CHECK_EQ(mr_panel_mix_mask(&s_panel.host, false), 0);
    CHECK_EQ(mmem, 0x80);

    /* Dedicated HOLD button */
    CHECK(!mr_panel_hold_get(&s_panel.host));
    CHECK(mr_panel_hold_toggle(&s_panel.host));
    CHECK(mr_panel_hold_get(&s_panel.host));
    CHECK_EQ(s_fp.v[PARAM_ID_LATCH], 1);
    CHECK(!mr_panel_hold_toggle(&s_panel.host));
    CHECK(!mr_panel_hold_get(&s_panel.host));
    CHECK_EQ(s_fp.v[PARAM_ID_LATCH], 0);
}

static void test_ui_dest_page(void)
{
    fake_reset();
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.dest_count = 2; /* Part 1 -> port 1 ch 1, Part 2 -> port 1 ch 1 too (+1 oct) */
    cfg.dest[0] = (app_dest_t){0, 1, 0, 0};
    cfg.dest[1] = (app_dest_t){1, 1, 0, 1};
    app_init(&fake_app, &fake_hal, &cfg);
    s_edit_part = 0;
    mr_panel_host_t h = {&fake_app, app_get, app_set, app_status, app_dests, app_toggle, app_octave, app_port_name,
                         app_channel_name};
    mr_panel_init(&s_panel, &h);
    int page = page_of("Dest");
    CHECK(page >= 0);
    mr_panel_set_page(&s_panel, (uint8_t)page);
    mr_panel_view_t v;

    /* The cursor starts on Part 1's destination; Part 2 plays there too. */
    CHECK(dest_cell(&v, MR_PANEL_DEST_PORT)->used);
    CHECK(v.dest_page && v.part_page);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_PORT].name, "Port") == 0);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_PORT].value, "Out 1") == 0);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_CHANNEL].value, "1") == 0);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_PLAYS].value, "on  also P2") == 0);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_OCTAVE].value, "0") == 0);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_BROWSE].value, "1/1") == 0);

    /* Port skips what isn't a destination port and stops at the ends. */
    mr_panel_encoder(&s_panel, 1 + MR_PANEL_DEST_PORT, 1);
    CHECK(strcmp(dest_cell(&v, MR_PANEL_DEST_PORT)->value, "Out 3") == 0);
    CHECK_EQ(v.touched, MR_PANEL_DEST_PORT);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_PLAYS].value, "off") == 0);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_OCTAVE].value, "-") == 0);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_BROWSE].value, "-/1") == 0);
    mr_panel_encoder(&s_panel, 1 + MR_PANEL_DEST_PORT, 5);
    CHECK(strcmp(dest_cell(&v, MR_PANEL_DEST_PORT)->value, "Out 3") == 0);

    /* Channel 10 on port 3: the host's name for it. Octave does nothing while off. */
    mr_panel_encoder(&s_panel, 1 + MR_PANEL_DEST_CHANNEL, 9);
    CHECK(strcmp(dest_cell(&v, MR_PANEL_DEST_CHANNEL)->value, "10  drums") == 0);
    mr_panel_encoder(&s_panel, 1 + MR_PANEL_DEST_OCTAVE, 1);
    CHECK_EQ(app_config(&fake_app)->dest_count, 2);

    /* Plays: right adds it (once), left removes it. */
    mr_panel_encoder(&s_panel, 1 + MR_PANEL_DEST_PLAYS, 1);
    mr_panel_encoder(&s_panel, 1 + MR_PANEL_DEST_PLAYS, 1);
    CHECK_EQ(app_config(&fake_app)->dest_count, 3);
    CHECK(app_dest_find(app_config(&fake_app)->dest, 3, 0, 3, 9) >= 0);
    CHECK(strcmp(dest_cell(&v, MR_PANEL_DEST_PLAYS)->value, "on") == 0);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_BROWSE].value, "2/2") == 0);
    mr_panel_encoder(&s_panel, 1 + MR_PANEL_DEST_OCTAVE, -5); /* clamped */
    CHECK(strcmp(dest_cell(&v, MR_PANEL_DEST_OCTAVE)->value, "-3") == 0);
    CHECK_EQ(app_config(&fake_app)->dest[2].octave, -3);

    /* Dests steps through the part's destinations. */
    mr_panel_encoder(&s_panel, 1 + MR_PANEL_DEST_BROWSE, -1);
    CHECK(strcmp(dest_cell(&v, MR_PANEL_DEST_BROWSE)->value, "1/2") == 0);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_PORT].value, "Out 1") == 0);
    mr_panel_encoder(&s_panel, 1 + MR_PANEL_DEST_PLAYS, -1); /* Part 1 off port 1 ch 1 */
    CHECK_EQ(app_config(&fake_app)->dest_count, 2);
    CHECK(strcmp(dest_cell(&v, MR_PANEL_DEST_PLAYS)->value, "off  also P2") == 0);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_BROWSE].value, "-/1") == 0);
    mr_panel_encoder(&s_panel, 1 + MR_PANEL_DEST_BROWSE, 1); /* off the list: to the first */
    CHECK(strcmp(dest_cell(&v, MR_PANEL_DEST_CHANNEL)->value, "10  drums") == 0);

    /* Another part: the cursor goes to its first destination; none: "none". */
    mr_panel_encoder(&s_panel, MR_PANEL_ENC_PART, 1);
    CHECK(strcmp(dest_cell(&v, MR_PANEL_DEST_OCTAVE)->value, "+1") == 0);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_PORT].value, "Out 1") == 0);
    mr_panel_encoder(&s_panel, MR_PANEL_ENC_PART, 1); /* Part 3 */
    CHECK(strcmp(dest_cell(&v, MR_PANEL_DEST_BROWSE)->value, "none") == 0);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_PORT].value, "Out 1") == 0);
    CHECK(strcmp(v.cell[MR_PANEL_DEST_CHANNEL].value, "3") == 0);

    /* No host destinations: the page still draws, edits do nothing. */
    mr_panel_host_t bare = {.ctx = &fake_app, .get = app_get, .set = app_set, .status = app_status};
    mr_panel_init(&s_panel, &bare);
    mr_panel_set_page(&s_panel, (uint8_t)page);
    mr_panel_encoder(&s_panel, 1 + MR_PANEL_DEST_PLAYS, 1);
    mr_panel_encoder(&s_panel, 1 + MR_PANEL_DEST_PORT, 1);
    CHECK(strcmp(dest_cell(&v, MR_PANEL_DEST_BROWSE)->value, "none") == 0);
    CHECK_EQ(app_config(&fake_app)->dest_count, 2);
}

void run_ui_tests(void)
{
    RUN_TEST(test_ui_dest_page);
    RUN_TEST(test_ui_mix_toggle);
    RUN_TEST(test_ui_pages_cover_every_setting);
    RUN_TEST(test_ui_knob_edits_the_selected_part);
    RUN_TEST(test_ui_part_and_page_select);
    RUN_TEST(test_ui_view);
    RUN_TEST(test_ui_chord_names);
    RUN_TEST(test_ui_drives_an_app);
}
