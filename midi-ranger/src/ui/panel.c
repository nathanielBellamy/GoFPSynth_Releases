/* panel.c - see panel.h. */
#include "panel.h"

#include "strbuf.h"

#include <string.h>

/*
 * The pages (M16): every per-out and every global setting (except the ensemble
 * step list and platform switches) sits on exactly one page; test_ui checks it,
 * so a new setting must be placed here. Order: the part pages first (what you
 * reach for most), then the global ones.
 */
#ifndef MR_FM1_NO_PANEL_PAGES
static const mr_panel_page_t k_pages[] = {
    {"Voice 1", MR_PANEL_PART, {"part.plays", "part.inversion", "part.reach", "part.octave", "part.voices"}},
    {"Voice 2", MR_PANEL_PART, {"part.harmony", "part.harmony_mode", NULL, NULL, NULL}},
    {"Rhythm", MR_PANEL_PART, {"part.rhythm", "part.rate", "part.gate", "part.span", "part.swing"}},
    {"Feel", MR_PANEL_PART, {"part.strum", "part.strum_dir", "part.velocity", "part.balance", "part.humanize"}},
    {"Chance", MR_PANEL_PART, {"part.chance", "part.cond", "part.neighbor", "part.lock", "part.seed"}},
    {"Random", MR_PANEL_PART, {"part.rand_oct", "part.rand_note", "part.ratchet", "part.ratchet_max", NULL}},
    {"Pattern", MR_PANEL_PART, {"part.clock", "part.pat_length", "part.seq_mode", "part.seq_shift", "part.seq_gate"}},
    {"Echo", MR_PANEL_PART, {"part.follow", "part.delay", "part.shift", "part.level", NULL}},
    {"Vintage", MR_PANEL_PART, {"part.vintage", "part.drift", "part.bend_range", NULL, NULL}},
    {"Mix", MR_PANEL_PART, {"part.mute", "part.solo", "part.gain", "part.nudge", NULL}},
    {"Dest", MR_PANEL_DEST, {NULL, NULL, NULL, NULL, NULL}},
    {"Detect", MR_PANEL_GLOBAL, {"detect.mode", "detect.key", "detect.scale", "detect.reach", "settle"}},
    {"Ens 1", MR_PANEL_GLOBAL, {"ens.pattern", "ens.deal", "ens.rate", "ens.gate", "ens.density"}},
    {"Ens 2", MR_PANEL_GLOBAL, {"ens.span", "ens.swing", "steps.length", "latch", "chords"}},
#ifdef MR_NO_RECORDING /* the FM-1: no recorder in the build, only what patterns do */
    {"Patterns", MR_PANEL_GLOBAL, {"pat.reset", NULL, NULL, NULL, NULL}},
#else
    {"Record", MR_PANEL_GLOBAL, {"rec.source", "rec.split", "rec.auto", "part.quantize", "pat.reset"}},
#endif
};
#define NUM_PAGES (sizeof k_pages / sizeof k_pages[0])
_Static_assert(NUM_PAGES <= MR_PANEL_MAX_PAGES, "raise MR_PANEL_MAX_PAGES");

size_t mr_panel_page_count(void) { return NUM_PAGES; }

const mr_panel_page_t *mr_panel_page_at(size_t i) { return i < NUM_PAGES ? &k_pages[i] : NULL; }

void mr_panel_init(mr_panel_t *p, const mr_panel_host_t *host)
{
    memset(p, 0, sizeof *p);
    p->host = *host;
    p->touched = MR_PANEL_NO_CELL;
    for (size_t pg = 0; pg < NUM_PAGES; pg++) {
        for (size_t k = 0; k < MR_PANEL_KNOBS; k++) {
            const char *key = k_pages[pg].keys[k];
            p->desc[pg][k] = key ? param_by_key(key) : NULL;
        }
    }
    p->edit_part = param_by_key("edit.part");
    p->dest_part = 0xFFu;
}

static uint8_t panel_get(const mr_panel_t *p, uint16_t id) { return p->host.get(p->host.ctx, id); }

uint8_t mr_panel_parts(const mr_panel_t *p)
{
    (void)p;
    return PARAM_PARTS;
}

uint8_t mr_panel_part(const mr_panel_t *p)
{
    uint8_t part = p->edit_part ? panel_get(p, p->edit_part->id) : 0;
    return part < PARAM_PARTS ? part : 0;
}

void mr_panel_select_part(mr_panel_t *p, uint8_t part)
{
    uint8_t parts = mr_panel_parts(p);
    if (!p->edit_part || part >= parts || part == mr_panel_part(p)) return;
    p->host.set(p->host.ctx, p->edit_part->id, part);
}

void mr_panel_set_page(mr_panel_t *p, uint8_t page)
{
    if (page >= NUM_PAGES || page == p->page) return;
    p->page = page;
    p->touched = MR_PANEL_NO_CELL;
}

static void copy(char *dst, size_t cap, const char *src);

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* ---- the Dest page --------------------------------------------------------- */

static const app_dest_t *panel_dests(const mr_panel_t *p, uint8_t *n)
{
    *n = 0;
    return p->host.dests ? p->host.dests(p->host.ctx, n) : NULL;
}

static bool dest_port_ok(const mr_panel_t *p, int port)
{
    char b[2];
    return port >= 0 && port < APP_MAX_PORTS && p->host.port_name && p->host.port_name(p->host.ctx, (uint8_t)port, b, sizeof b);
}

/* The cursor for the selected part: where it was left, else the part's first
 * destination, else the first port on the part's own number as the channel. */
static void dest_cursor(const mr_panel_t *p, uint8_t part, uint8_t *port, uint8_t *ch)
{
    if (p->dest_part == part) {
        *port = p->dest_port;
        *ch = p->dest_channel;
        return;
    }
    uint8_t n;
    const app_dest_t *d = panel_dests(p, &n);
    for (uint8_t i = 0; i < n; i++) {
        if (d[i].part == part) {
            *port = d[i].port;
            *ch = d[i].channel;
            return;
        }
    }
    int first = 0;
    while (first < APP_MAX_PORTS - 1 && !dest_port_ok(p, first)) first++;
    *port = (uint8_t)first;
    *ch = part & 15u;
}

/* The part's destinations: count, and the cursor's position among them (-1). */
static int dest_position(const mr_panel_t *p, uint8_t part, uint8_t port, uint8_t ch, int *count)
{
    uint8_t n;
    const app_dest_t *d = panel_dests(p, &n);
    int pos = -1;
    *count = 0;
    for (uint8_t i = 0; i < n; i++) {
        if (d[i].part != part) continue;
        if (d[i].port == port && d[i].channel == ch) pos = *count;
        (*count)++;
    }
    return pos;
}

static void dest_knob(mr_panel_t *p, uint8_t k, int delta)
{
    uint8_t part = mr_panel_part(p), port, ch, n;
    dest_cursor(p, part, &port, &ch);
    const app_dest_t *d = panel_dests(p, &n);
    int at = app_dest_find(d, n, part, port, ch), count;
    switch (k) {
    case MR_PANEL_DEST_PORT: {
        int step = delta > 0 ? 1 : -1;
        for (int left = delta > 0 ? delta : -delta, q = port; left > 0; left--) {
            do q += step; while (q >= 0 && q < APP_MAX_PORTS && !dest_port_ok(p, q));
            if (q < 0 || q >= APP_MAX_PORTS) break;
            port = (uint8_t)q;
        }
        break;
    }
    case MR_PANEL_DEST_CHANNEL:
        ch = (uint8_t)clamp(ch == APP_DEST_CH_PART ? 0 : ch + delta, 0, 15);
        break;
    case MR_PANEL_DEST_PLAYS:
        if ((delta > 0) != (at >= 0) && p->host.dest_toggle) p->host.dest_toggle(p->host.ctx, part, port, ch);
        break;
    case MR_PANEL_DEST_OCTAVE:
        if (at >= 0 && p->host.dest_octave) p->host.dest_octave(p->host.ctx, part, port, ch, delta);
        break;
    default: {
        int pos = dest_position(p, part, port, ch, &count);
        if (!count) break;
        pos = clamp(pos < 0 ? (delta > 0 ? delta - 1 : count + delta) : pos + delta, 0, count - 1);
        for (uint8_t i = 0; i < n; i++) {
            if (d[i].part == part && pos-- == 0) {
                port = d[i].port;
                ch = d[i].channel;
                break;
            }
        }
        break;
    }
    }
    p->dest_part = part;
    p->dest_port = port;
    p->dest_channel = ch;
    p->touched = k;
}

static void dest_view(const mr_panel_t *p, mr_panel_view_t *v)
{
    static const char *const names[MR_PANEL_KNOBS] = {"Port", "Channel", "Plays", "Octave", "Dests"};
    uint8_t part = v->part_index, port, ch, n;
    dest_cursor(p, part, &port, &ch);
    const app_dest_t *d = panel_dests(p, &n);
    int at = app_dest_find(d, n, part, port, ch), count, pos = dest_position(p, part, port, ch, &count);
    v->dest_page = true;
    for (uint8_t k = 0; k < MR_PANEL_KNOBS; k++) {
        mr_panel_cell_t *c = &v->cell[k];
        strbuf_t s = sb_init(c->value, sizeof c->value);
        c->used = true;
        copy(c->name, sizeof c->name, names[k]);
        switch (k) {
        case MR_PANEL_DEST_PORT:
            if (p->host.port_name) (void)p->host.port_name(p->host.ctx, port, c->value, sizeof c->value);
            c->index = port;
            c->count = APP_MAX_PORTS;
            break;
        case MR_PANEL_DEST_CHANNEL:
            if (ch == APP_DEST_CH_PART) {
                sb_str(&s, "own");
                break;
            }
            sb_int(&s, ch + 1, false);
            if (p->host.channel_name) {
                char b[8];
                if (p->host.channel_name(p->host.ctx, port, ch, b, sizeof b)) {
                    sb_str(&s, "  ");
                    sb_str(&s, b);
                }
            }
            c->index = ch;
            c->count = 16;
            break;
        case MR_PANEL_DEST_PLAYS: {
            sb_str(&s, at >= 0 ? "on" : "off");
            const char *sep = "  also P";
            for (uint8_t i = 0; i < n; i++) {
                if (d[i].part == part || d[i].port != port || d[i].channel != ch) continue;
                sb_str(&s, sep);
                sb_int(&s, d[i].part + 1, false);
                sep = ",";
            }
            c->index = at >= 0;
            c->count = 2;
            break;
        }
        case MR_PANEL_DEST_OCTAVE:
            if (at < 0) {
                sb_char(&s, '-');
                break;
            }
            sb_int(&s, d[at].octave, true);
            c->index = (uint8_t)(d[at].octave + APP_DEST_OCTAVE_MAX);
            c->count = 2 * APP_DEST_OCTAVE_MAX + 1;
            break;
        default:
            if (!count) {
                sb_str(&s, "none");
                break;
            }
            if (pos < 0) sb_char(&s, '-');
            else sb_int(&s, pos + 1, false);
            sb_char(&s, '/');
            sb_int(&s, count, false);
            c->index = (uint8_t)(pos < 0 ? 0 : pos);
            c->count = (uint8_t)count;
            break;
        }
    }
}

/* ---- UNSOLO ALL / UNMUTE ALL ------------------------------------------------- */
#ifndef MR_PARAMS_PANEL_ONLY /* the plug-in's buttons; the FM-1 has its own (SAVE on PARTS) */

uint16_t mr_panel_mix_mask(const mr_panel_host_t *h, bool solo)
{
    const param_desc_t *d = param_by_key(solo ? "part.solo" : "part.mute");
    uint16_t m = 0;
    for (uint8_t i = 0; i < PARAM_PARTS; i++)
        if (h->get(h->ctx, (uint16_t)(d->id + i))) m |= (uint16_t)(1u << i);
    return m;
}

static void mix_set(const mr_panel_host_t *h, bool solo, uint16_t want)
{
    const param_desc_t *d = param_by_key(solo ? "part.solo" : "part.mute");
    for (uint8_t i = 0; i < PARAM_PARTS; i++) {
        uint8_t on = (uint8_t)((want >> i) & 1u);
        if (h->get(h->ctx, (uint16_t)(d->id + i)) != on) h->set(h->ctx, (uint16_t)(d->id + i), on);
    }
}

void mr_panel_mix_toggle(const mr_panel_host_t *h, uint16_t *memory, bool solo)
{
    uint16_t now = mr_panel_mix_mask(h, solo);
    if (now) *memory = now;
    mix_set(h, solo, now ? 0 : *memory);
}

bool mr_panel_hold_get(const mr_panel_host_t *h)
{
    return h->get(h->ctx, PARAM_ID_LATCH) != 0;
}

bool mr_panel_hold_toggle(const mr_panel_host_t *h)
{
    uint8_t next = h->get(h->ctx, PARAM_ID_LATCH) ? 0u : 1u;
    h->set(h->ctx, PARAM_ID_LATCH, next);
    return next != 0;
}
#endif

void mr_panel_encoder(mr_panel_t *p, uint8_t encoder, int delta)
{
    if (delta == 0) return;
    if (encoder == MR_PANEL_ENC_PART) {
        int parts = mr_panel_parts(p);
        mr_panel_select_part(p, (uint8_t)clamp(mr_panel_part(p) + delta, 0, parts - 1));
    } else if (encoder == MR_PANEL_ENC_PAGE) {
        int n = (int)NUM_PAGES;
        mr_panel_set_page(p, (uint8_t)(((p->page + delta) % n + n) % n));
    } else if (encoder >= 1 && encoder <= MR_PANEL_KNOBS && k_pages[p->page].kind == MR_PANEL_DEST) {
        dest_knob(p, (uint8_t)(encoder - 1), delta);
    } else if (encoder >= 1 && encoder <= MR_PANEL_KNOBS) {
        uint8_t k = (uint8_t)(encoder - 1);
        const param_desc_t *d = p->desc[p->page][k];
        if (!d) return;
        uint16_t id = param_edit_id(d, mr_panel_part(p));
        int now = panel_get(p, id);
        int next = clamp(now + delta, 0, d->count - 1);
        p->touched = k;
        if (next != now) p->host.set(p->host.ctx, id, (uint8_t)next);
    }
}

static void copy(char *dst, size_t cap, const char *src)
{
    strbuf_t s = sb_init(dst, cap);
    sb_str(&s, src);
}

void mr_panel_view(const mr_panel_t *p, mr_panel_view_t *v)
{
    memset(v, 0, sizeof *v);
    const mr_panel_page_t *pg = &k_pages[p->page];
    copy(v->title, sizeof v->title, pg->title);
    v->part_page = pg->kind != MR_PANEL_GLOBAL;
    v->page = p->page;
    v->pages = (uint8_t)NUM_PAGES;
    v->part_index = mr_panel_part(p);
    v->parts = mr_panel_parts(p);
    v->touched = p->touched;
    if (p->edit_part) param_format(p->edit_part, v->part_index, v->part, sizeof v->part);
    if (p->host.status) p->host.status(p->host.ctx, v->status, sizeof v->status);
    if (pg->kind == MR_PANEL_DEST) {
        dest_view(p, v);
        return;
    }
    for (size_t k = 0; k < MR_PANEL_KNOBS; k++) {
        const param_desc_t *d = p->desc[p->page][k];
        mr_panel_cell_t *c = &v->cell[k];
        if (!d) continue;
        c->used = true;
        c->id = param_edit_id(d, v->part_index);
        c->index = panel_get(p, c->id);
        c->count = d->count;
        copy(c->name, sizeof c->name, d->short_name);
        param_format(d, c->index, c->value, sizeof c->value);
    }
}
#endif /* !MR_FM1_NO_PANEL_PAGES */

/* ---- chord names ---------------------------------------------------------- */

static const char *const k_notes[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

/* Pitch-class sets above the root (bit n = n semitones) and their names. */
static const struct {
    uint16_t set;
    const char *name;
} k_qualities[] = {
    {0x091, ""},      /* 0 4 7 */
    {0x089, "m"},     /* 0 3 7 */
    {0x049, "dim"},   /* 0 3 6 */
    {0x111, "aug"},   /* 0 4 8 */
    {0x0A1, "sus4"},  /* 0 5 7 */
    {0x085, "sus2"},  /* 0 2 7 */
    {0x491, "7"},     /* 0 4 7 10 */
    {0x891, "maj7"},  /* 0 4 7 11 */
    {0x489, "m7"},    /* 0 3 7 10 */
    {0x449, "m7b5"},  /* 0 3 6 10 */
    {0x249, "dim7"},  /* 0 3 6 9 */
    {0x291, "6"},     /* 0 4 7 9 */
    {0x289, "m6"},    /* 0 3 7 9 */
    {0x889, "mMaj7"}, /* 0 3 7 11 */
    {0x4A1, "7sus4"}, /* 0 5 7 10 */
    {0x011, "(no5)"}, /* 0 4 */
    {0x009, "m(no5)"},/* 0 3 */
    {0x081, "5"},     /* 0 7 */
};

size_t mr_panel_chord_name(const chord_harmony_t *h, char *buf, size_t cap)
{
    if (!cap) return 0;
    strbuf_t s = sb_init(buf, cap);
    if (!h || h->count == 0) {
        sb_char(&s, '-');
        return s.len;
    }
    uint16_t set = 0;
    for (uint8_t i = 0; i < h->count && i < CHORD_MAX_VOICES; i++) set |= (uint16_t)(1u << (h->intervals[i] % 12u));
    const char *q = "?";
    for (size_t i = 0; i < sizeof k_qualities / sizeof k_qualities[0]; i++) {
        if (k_qualities[i].set == set) {
            q = k_qualities[i].name;
            break;
        }
    }
    if (set == 0x001) q = ""; /* a single note */
    sb_str(&s, k_notes[h->root % 12u]);
    sb_str(&s, q);
    if (h->inversion) {
        sb_char(&s, ' ');
        sb_int(&s, h->inversion, true);
    }
    return s.len;
}
