#include "settings.h"

#include <string.h>

#ifndef MR_NO_PART_PATTERNS
_Static_assert(SETTINGS_PATTERN_SYSEX_MAX <= APP_SYSEX_IN_MAX, "the app must be able to collect a pattern chunk");
_Static_assert(SETTINGS_PATTERN_MAX_BYTES <= APP_PATTERN_RX_MAX, "the app must be able to assemble a pattern");
#endif

/* Record ids. Never reuse a number. */
enum {
    REC_PORTS = 1,    /* read only (8-bit masks): dir, out_mask, chord_enabled per port */
    REC_DETECT = 2,   /* mode, key, scale, latch, in/out channel, settle, reach */
    REC_SHAPES = 3,   /* Casio shapes                                           */
    REC_PART = 4,     /* data[0] = port, then the part's fields                 */
    REC_ENSEMBLE = 5, /* ensemble + step list                                   */
    REC_CLOCK = 6,    /* clock mode, in port, out mask, tempo, out mask high byte */
    REC_PORTS2 = 7,   /* per port: dir, out_mask lo, hi, chord_enabled (R5)     */
    REC_PATTERNS = 8, /* pattern settings that aren't per part: pat_reset (M13d) */
    REC_RECORD = 9,   /* recording: source, split note, auto length (M13e)       */
    REC_DESTS = 10,   /* destinations (plan/04): total count, first index, then  */
                      /* up to DESTS_PER_REC x (part, port, channel, octave)      */
};
_Static_assert(SETTINGS_MAX_BYTES <= APP_SETTINGS_RX_MAX, "app.h: settings buffer");
_Static_assert(SETTINGS_SYSEX_MSG_MAX <= APP_SYSEX_IN_MAX, "app.h: SysEx buffer");
#define DESTS_PER_REC 60 /* 2 + 60 x 4 = 242 bytes: under a record's 255 */


/* ---- writing ------------------------------------------------------------- */

typedef struct {
    uint8_t *buf;
    size_t cap, len;
    size_t rec; /* where the open record's length byte is */
    bool overflow;
} writer_t;

static void put(writer_t *w, uint8_t b)
{
    if (w->len < w->cap) {
        w->buf[w->len++] = b;
    } else {
        w->overflow = true;
    }
}

static void begin(writer_t *w, uint8_t id)
{
    put(w, id);
    w->rec = w->len;
    put(w, 0); /* length, patched by end() */
}

static void end(writer_t *w)
{
    if (!w->overflow) w->buf[w->rec] = (uint8_t)(w->len - w->rec - 1u);
}

size_t settings_write(const app_config_t *cfg, uint8_t *buf, size_t cap)
{
    writer_t w = {buf, cap, 0, 0, false};
    put(&w, 'M');
    put(&w, 'R');
    put(&w, SETTINGS_VERSION);

    begin(&w, REC_PORTS2);
    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        put(&w, cfg->dir[p]);
        put(&w, (uint8_t)cfg->route[p].out_mask);
        put(&w, (uint8_t)(cfg->route[p].out_mask >> 8));
        put(&w, cfg->route[p].chord_enabled ? 1u : 0u);
    }
    end(&w);

    const chord_config_t *c = &cfg->chord;
    begin(&w, REC_DETECT);
    put(&w, c->mode);
    put(&w, c->key);
    put(&w, c->scale);
    put(&w, c->latch);
    put(&w, c->in_channel);
    put(&w, c->out_channel);
    put(&w, c->settle_ms);
    put(&w, c->reach);
    end(&w);

    begin(&w, REC_SHAPES);
    for (uint8_t i = 0; i < CHORD_NUM_SHAPES; i++) {
        put(&w, c->shapes[i].count);
        for (uint8_t k = 0; k < CHORD_MAX_VOICES; k++) put(&w, c->shapes[i].intervals[k]);
    }
    end(&w);

    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        const chord_part_t *t = &c->parts[p];
        begin(&w, REC_PART);
        put(&w, p);
        put(&w, t->tones);
        put(&w, t->inversion);
        put(&w, (uint8_t)t->octave);
        put(&w, t->low);
        put(&w, t->high);
        put(&w, t->max_voices);
        put(&w, t->channel);
        put(&w, t->rhythm);
        put(&w, t->rate);
        put(&w, t->gate);
        put(&w, t->span);
        put(&w, t->strum_ms);
        put(&w, t->follow);
        put(&w, t->delay);
        put(&w, (uint8_t)t->transpose);
        put(&w, t->level);
        put(&w, t->vel_curve);
        put(&w, t->humanize);
        put(&w, t->swing);
        put(&w, t->strum_dir);
        put(&w, (uint8_t)t->vel_bass);
        put(&w, (uint8_t)t->vel_inner);
        put(&w, (uint8_t)t->vel_top);
        put(&w, t->inv_follow);
        put(&w, t->chance);
        put(&w, t->cond);
        put(&w, t->neighbor);
        put(&w, t->rand_oct);
        put(&w, t->rand_note);
        put(&w, t->ratchet);
        put(&w, t->ratchet_max);
        put(&w, t->lock);
        put(&w, t->seed);
        put(&w, t->vintage);
        put(&w, t->drift);
        put(&w, t->bend_range);
        put(&w, t->clock);
        put(&w, t->pat_length);
        put(&w, t->quantize);
        put(&w, t->seq_mode);
        put(&w, t->seq_gate);
        put(&w, (uint8_t)t->seq_shift);
        put(&w, t->mute);
        put(&w, t->solo);
        put(&w, t->gain);
        put(&w, t->color);
        put(&w, t->nudge_ms);
        put(&w, t->harmony);
        put(&w, t->harmony_mode);
        end(&w);
    }

    const chord_ensemble_t *e = &c->ensemble;
    begin(&w, REC_ENSEMBLE);
    put(&w, e->pattern);
    put(&w, e->deal);
    put(&w, e->rate);
    put(&w, e->gate);
    put(&w, e->span);
    put(&w, e->density);
    put(&w, e->swing);
    put(&w, e->length);
    for (uint8_t i = 0; i < CHORD_MAX_STEPS; i++) {
        put(&w, e->steps[i].port);
        put(&w, e->steps[i].tone);
    }
    end(&w);

    begin(&w, REC_CLOCK);
    put(&w, cfg->clock_mode);
    put(&w, cfg->clock_in_port);
    put(&w, (uint8_t)cfg->clock_out_mask);
    for (uint8_t i = 0; i < 4; i++) put(&w, (uint8_t)(cfg->tempo_us_per_quarter >> (8 * i)));
    put(&w, (uint8_t)(cfg->clock_out_mask >> 8));
    end(&w);

    begin(&w, REC_PATTERNS);
    put(&w, c->pat_reset);
    end(&w);

    begin(&w, REC_RECORD);
    put(&w, cfg->rec_source);
    put(&w, cfg->rec_split);
    put(&w, cfg->rec_auto);
    end(&w);

    /* Destinations: records of up to DESTS_PER_REC (a record holds 255 bytes). Always at
     * least one, so a setup with none clears the receiver's. */
    uint8_t count = cfg->dest_count > APP_MAX_DESTS ? APP_MAX_DESTS : cfg->dest_count;
    uint8_t first = 0;
    do {
        begin(&w, REC_DESTS);
        put(&w, count);
        put(&w, first);
        for (uint8_t k = 0; k < DESTS_PER_REC && first + k < count; k++) {
            const app_dest_t *d = &cfg->dest[first + k];
            put(&w, d->part);
            put(&w, d->port);
            put(&w, d->channel);
            put(&w, (uint8_t)d->octave);
        }
        end(&w);
        first = (uint8_t)(first + DESTS_PER_REC);
    } while (first < count);

    return w.overflow ? 0 : w.len;
}

/* ---- reading ------------------------------------------------------------- */

/* A record's bytes; reading past the end yields "keep the default". */
typedef struct {
    const uint8_t *d;
    uint8_t len, pos;
} rec_t;

static bool get(rec_t *r, uint8_t *out)
{
    if (r->pos >= r->len) return false;
    *out = r->d[r->pos++];
    return true;
}

static void get_i8(rec_t *r, int8_t *out)
{
    uint8_t b;
    if (get(r, &b)) *out = (int8_t)b;
}

static void read_part(chord_part_t *t, rec_t *r)
{
    get(r, &t->tones);
    get(r, &t->inversion);
    get_i8(r, &t->octave);
    get(r, &t->low);
    get(r, &t->high);
    get(r, &t->max_voices);
    get(r, &t->channel);
    get(r, &t->rhythm);
    get(r, &t->rate);
    get(r, &t->gate);
    get(r, &t->span);
    get(r, &t->strum_ms);
    get(r, &t->follow);
    get(r, &t->delay);
    get_i8(r, &t->transpose);
    get(r, &t->level);
    get(r, &t->vel_curve);
    get(r, &t->humanize);
    get(r, &t->swing);
    get(r, &t->strum_dir);
    get_i8(r, &t->vel_bass);
    get_i8(r, &t->vel_inner);
    get_i8(r, &t->vel_top);
    get(r, &t->inv_follow);
    get(r, &t->chance);
    get(r, &t->cond);
    get(r, &t->neighbor);
    get(r, &t->rand_oct);
    get(r, &t->rand_note);
    get(r, &t->ratchet);
    get(r, &t->ratchet_max);
    get(r, &t->lock);
    get(r, &t->seed);
    get(r, &t->vintage);
    get(r, &t->drift);
    get(r, &t->bend_range);
    get(r, &t->clock);
    get(r, &t->pat_length);
    get(r, &t->quantize);
    get(r, &t->seq_mode);
    get(r, &t->seq_gate);
    get_i8(r, &t->seq_shift);
    get(r, &t->mute);
    get(r, &t->solo);
    get(r, &t->gain);
    get(r, &t->color);
    get(r, &t->nudge_ms);
    get(r, &t->harmony);
    get(r, &t->harmony_mode);
}

bool settings_read(app_config_t *cfg, const uint8_t *buf, size_t len)
{
    if (len < 3 || buf[0] != 'M' || buf[1] != 'R' || buf[2] < 1) {
        return false;
    }
    size_t i = 3;
    while (i < len) {
        if (i + 2 > len || i + 2 + buf[i + 1] > len) {
            return false; /* truncated */
        }
        uint8_t id = buf[i];
        rec_t r = {&buf[i + 2], buf[i + 1], 0};
        i += 2u + buf[i + 1];
        chord_config_t *c = &cfg->chord;
        switch (id) {
        case REC_PORTS: /* older blobs: 8 ports, 8-bit masks */
            for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
                uint8_t on = 0, lo;
                get(&r, &cfg->dir[p]);
                if (get(&r, &lo)) cfg->route[p].out_mask = lo;
                if (get(&r, &on)) cfg->route[p].chord_enabled = on != 0;
            }
            break;
        case REC_PORTS2:
            for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
                uint8_t on = 0, lo, hi;
                get(&r, &cfg->dir[p]);
                if (get(&r, &lo) && get(&r, &hi)) cfg->route[p].out_mask = (app_mask_t)(lo | hi << 8);
                if (get(&r, &on)) cfg->route[p].chord_enabled = on != 0;
            }
            break;
        case REC_DETECT:
            get(&r, &c->mode);
            get(&r, &c->key);
            get(&r, &c->scale);
            get(&r, &c->latch);
            get(&r, &c->in_channel);
            get(&r, &c->out_channel);
            get(&r, &c->settle_ms);
            get(&r, &c->reach);
            break;
        case REC_SHAPES:
            for (uint8_t s = 0; s < CHORD_NUM_SHAPES; s++) {
                get(&r, &c->shapes[s].count);
                for (uint8_t k = 0; k < CHORD_MAX_VOICES; k++) get(&r, &c->shapes[s].intervals[k]);
                if (c->shapes[s].count > CHORD_MAX_VOICES) c->shapes[s].count = CHORD_MAX_VOICES;
            }
            break;
        case REC_PART: {
            uint8_t p;
            if (get(&r, &p) && p < CHORD_MAX_PARTS) read_part(&c->parts[p], &r);
            break;
        }
        case REC_ENSEMBLE: {
            chord_ensemble_t *e = &c->ensemble;
            get(&r, &e->pattern);
            get(&r, &e->deal);
            get(&r, &e->rate);
            get(&r, &e->gate);
            get(&r, &e->span);
            get(&r, &e->density);
            get(&r, &e->swing);
            get(&r, &e->length);
            for (uint8_t s = 0; s < CHORD_MAX_STEPS; s++) {
                get(&r, &e->steps[s].port);
                get(&r, &e->steps[s].tone);
            }
            break;
        }
        case REC_CLOCK: {
            get(&r, &cfg->clock_mode);
            get(&r, &cfg->clock_in_port);
            uint8_t lo, hi, b[4];
            if (get(&r, &lo)) cfg->clock_out_mask = lo; /* older blobs: 8 ports */
            if (get(&r, &b[0]) && get(&r, &b[1]) && get(&r, &b[2]) && get(&r, &b[3])) {
                cfg->tempo_us_per_quarter =
                    (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
            }
            if (get(&r, &hi)) cfg->clock_out_mask = (app_mask_t)(cfg->clock_out_mask | hi << 8);
            break;
        }
        case REC_PATTERNS:
            get(&r, &c->pat_reset);
            break;
        case REC_RECORD:
            get(&r, &cfg->rec_source);
            get(&r, &cfg->rec_split);
            get(&r, &cfg->rec_auto);
            break;
        case REC_DESTS: {
            uint8_t count = 0, first = 0;
            if (!get(&r, &count) || !get(&r, &first)) break;
            cfg->dest_count = count > APP_MAX_DESTS ? APP_MAX_DESTS : count;
            for (uint8_t k = first; k < cfg->dest_count; k++) {
                app_dest_t *d = &cfg->dest[k];
                if (!get(&r, &d->part) || !get(&r, &d->port) || !get(&r, &d->channel)) break;
                get_i8(&r, &d->octave);
            }
            break;
        }
        default:
            break; /* a newer record: skip it */
        }
    }
    return true;
}

/* ---- SysEx ----------------------------------------------------------------- */

/* 8-bit bytes -> 7-bit: per 7 bytes, a byte of their high bits, then their low 7 bits. */
static size_t pack7(const uint8_t *in, size_t n, uint8_t *out)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 7) {
        size_t k = n - i < 7 ? n - i : 7;
        uint8_t hi = 0;
        for (size_t j = 0; j < k; j++) hi |= (uint8_t)((in[i + j] >> 7) << j);
        out[o++] = hi;
        for (size_t j = 0; j < k; j++) out[o++] = in[i + j] & 0x7Fu;
    }
    return o;
}

/* The reverse; false on a byte with bit 7 set or more than `cap` bytes. */
static bool unpack7(const uint8_t *in, size_t n, uint8_t *out, size_t cap, size_t *got)
{
    size_t o = 0;
    for (size_t i = 0; i < n;) {
        uint8_t hi = in[i++];
        if (hi & 0x80u) return false;
        for (size_t j = 0; j < 7 && i < n; j++, i++) {
            if (o >= cap || (in[i] & 0x80u)) return false;
            out[o++] = (uint8_t)(in[i] | (((hi >> j) & 1u) << 7));
        }
    }
    *got = o;
    return true;
}

static size_t sysex_head(uint8_t *out, uint8_t cmd)
{
    out[0] = MIDI_SYSEX_START;
    out[1] = SETTINGS_SYSEX_ID;
    out[2] = 'M';
    out[3] = 'R';
    out[4] = cmd;
    return 5;
}

static bool is_ours(const uint8_t *msg, size_t len, uint8_t cmd, size_t min_len)
{
    return len >= min_len && msg[0] == MIDI_SYSEX_START && msg[1] == SETTINGS_SYSEX_ID && msg[2] == 'M' &&
           msg[3] == 'R' && msg[4] == cmd && msg[len - 1] == MIDI_SYSEX_END;
}

size_t settings_to_sysex(const app_config_t *cfg, uint8_t *out, size_t cap)
{
    uint8_t blob[SETTINGS_MAX_BYTES];
    size_t n = settings_write(cfg, blob, sizeof blob);
    if (n == 0) return 0;
    uint8_t chunks = (uint8_t)((n + SETTINGS_CHUNK - 1) / SETTINGS_CHUNK);
    size_t o = 0;
    for (uint8_t c = 0; c < chunks; c++) {
        size_t from = (size_t)c * SETTINGS_CHUNK;
        size_t k = n - from < SETTINGS_CHUNK ? n - from : SETTINGS_CHUNK;
        if (o + 9 + (k * 8 + 6) / 7 > cap) return 0;
        o += sysex_head(out + o, SETTINGS_SYSEX_CHUNK);
        out[o++] = c;
        out[o++] = chunks;
        o += pack7(blob + from, k, out + o);
        out[o++] = MIDI_SYSEX_END;
    }
    return o;
}

bool settings_chunk(const uint8_t *msg, size_t len, uint8_t *chunk, uint8_t *count, uint8_t *data, size_t *n)
{
    if (!is_ours(msg, len, SETTINGS_SYSEX_CHUNK, 8)) return false;
    *chunk = msg[5];
    *count = msg[6];
    if (*count == 0 || *count > SETTINGS_CHUNKS || *chunk >= *count) return false;
    return unpack7(msg + 7, len - 8, data, SETTINGS_CHUNK, n);
}

bool settings_from_sysex(app_config_t *cfg, const uint8_t *msgs, size_t len)
{
    uint8_t blob[SETTINGS_MAX_BYTES];
    size_t have = 0;
    uint8_t next = 0;
    for (size_t i = 0; i < len;) {
        if (msgs[i] != MIDI_SYSEX_START) {
            i++;
            continue;
        }
        size_t e = i + 1;
        while (e < len && msgs[e] != MIDI_SYSEX_END) e++;
        if (e >= len) return false; /* cut off */
        const uint8_t *m = msgs + i;
        size_t mlen = e - i + 1;
        i = e + 1;
        if (is_ours(m, mlen, SETTINGS_SYSEX_SET, 7)) { /* one message: the whole blob */
            size_t n = 0;
            if (!unpack7(m + 5, mlen - 6, blob, sizeof blob, &n)) return false;
            return settings_read(cfg, blob, n);
        }
        uint8_t chunk, count;
        size_t n = 0;
        if (!settings_chunk(m, mlen, &chunk, &count, blob + have, &n)) continue; /* not settings */
        if (chunk != next || have + n > sizeof blob) return false;
        have += n;
        next++;
        if (next == count) return settings_read(cfg, blob, have);
    }
    return false;
}

#ifndef MR_NO_PART_PATTERNS
size_t settings_pattern_to_sysex(const chord_pattern_t *pat, uint8_t port, uint8_t chunk, uint8_t *out,
                                 size_t cap, uint8_t *count)
{
    uint8_t blob[SETTINGS_PATTERN_MAX_BYTES];
    size_t n = settings_write_pattern(pat, blob, sizeof blob);
    uint8_t chunks = (uint8_t)((n + SETTINGS_PATTERN_CHUNK - 1) / SETTINGS_PATTERN_CHUNK);
    if (count) *count = chunks;
    if (n == 0 || chunk >= chunks || port > 0x7Fu) return 0;
    size_t from = (size_t)chunk * SETTINGS_PATTERN_CHUNK;
    size_t k = n - from < SETTINGS_PATTERN_CHUNK ? n - from : SETTINGS_PATTERN_CHUNK;
    if (9 + (k * 8 + 6) / 7 > cap) return 0;
    size_t o = sysex_head(out, SETTINGS_SYSEX_PATTERN);
    out[o++] = port;
    out[o++] = chunk;
    out[o++] = chunks;
    o += pack7(blob + from, k, out + o);
    out[o++] = MIDI_SYSEX_END;
    return o;
}

size_t settings_dump_sysex(const app_config_t *cfg, const chord_pattern_t *patterns, app_mask_t ports, uint8_t *out,
                           size_t cap)
{
    size_t o = settings_to_sysex(cfg, out, cap);
    if (o == 0) return 0;
    for (uint8_t port = 0; port < CHORD_MAX_PARTS; port++) {
        if (!((ports >> port) & 1u)) continue;
        uint8_t count = 1;
        for (uint8_t c = 0; c < count; c++) {
            size_t n = settings_pattern_to_sysex(&patterns[port], port, c, out + o, cap - o, &count);
            if (n == 0) return 0;
            o += n;
        }
    }
    return o;
}

bool settings_pattern_chunk(const uint8_t *msg, size_t len, uint8_t *port, uint8_t *chunk, uint8_t *count,
                            uint8_t *data, size_t *n)
{
    if (!is_ours(msg, len, SETTINGS_SYSEX_PATTERN, 9)) return false;
    *port = msg[5];
    *chunk = msg[6];
    *count = msg[7];
    if (*count == 0 || *chunk >= *count) return false;
    return unpack7(msg + 8, len - 9, data, SETTINGS_PATTERN_CHUNK, n);
}

/* ---- patterns (M13) ---------------------------------------------------------- */

#define PATTERN_REC_REF 0xFE /* record id past the steps: what a sequence was recorded against */

size_t settings_write_pattern(const chord_pattern_t *pat, uint8_t *buf, size_t cap)
{
    writer_t w = {buf, cap, 0, 0, false};
    put(&w, 'M');
    put(&w, 'P');
    put(&w, 1);
    if (pat->has_ref) {
        begin(&w, PATTERN_REC_REF); /* not a step: older readers skip it */
        put(&w, pat->ref_note);
        put(&w, pat->ref_key);
        put(&w, pat->ref_scale);
        end(&w);
    }
    for (uint8_t i = 0; i < CHORD_PAT_MAX_STEPS; i++) {
        const chord_pat_step_t *st = &pat->steps[i];
        if (!st->flags && !st->count) continue;
        begin(&w, i);
        put(&w, st->flags);
        put(&w, st->vel);
        put(&w, (uint8_t)st->micro);
        put(&w, st->cond);
        put(&w, (uint8_t)(st->len & 0xFFu));
        put(&w, (uint8_t)(st->len >> 8));
        uint8_t n = st->count > CHORD_MAX_VOICES ? CHORD_MAX_VOICES : st->count;
        put(&w, n);
        for (uint8_t k = 0; k < n; k++) {
            put(&w, st->notes[k].note);
            put(&w, st->notes[k].vel);
            put(&w, (uint8_t)(st->notes[k].len & 0xFFu));
            put(&w, (uint8_t)(st->notes[k].len >> 8));
        }
        end(&w);
    }
    return w.overflow ? 0 : w.len;
}

bool settings_read_pattern(chord_pattern_t *pat, const uint8_t *buf, size_t len)
{
    if (len < 3 || buf[0] != 'M' || buf[1] != 'P' || buf[2] < 1) {
        return false;
    }
    memset(pat, 0, sizeof *pat);
    for (size_t i = 3; i < len;) {
        if (i + 2 > len || i + 2 + buf[i + 1] > len) return false;
        uint8_t idx = buf[i];
        rec_t r = {&buf[i + 2], buf[i + 1], 0};
        i += 2u + buf[i + 1];
        if (idx == PATTERN_REC_REF) {
            pat->has_ref = 1;
            get(&r, &pat->ref_note);
            get(&r, &pat->ref_key);
            get(&r, &pat->ref_scale);
            continue;
        }
        if (idx >= CHORD_PAT_MAX_STEPS) continue; /* a longer pattern than we can hold */
        chord_pat_step_t *st = &pat->steps[idx];
        uint8_t lo = 0, hi = 0, n = 0;
        get(&r, &st->flags);
        get(&r, &st->vel);
        get_i8(&r, &st->micro);
        get(&r, &st->cond);
        get(&r, &lo);
        get(&r, &hi);
        st->len = (uint16_t)(lo | hi << 8);
        get(&r, &n);
        st->count = n > CHORD_MAX_VOICES ? CHORD_MAX_VOICES : n;
        for (uint8_t k = 0; k < st->count; k++) {
            lo = hi = 0;
            get(&r, &st->notes[k].note);
            get(&r, &st->notes[k].vel);
            get(&r, &lo);
            get(&r, &hi);
            st->notes[k].len = (uint16_t)(lo | hi << 8);
        }
        if (st->micro < CHORD_PAT_MICRO_MIN) st->micro = CHORD_PAT_MICRO_MIN;
        if (st->micro > CHORD_PAT_MICRO_MAX) st->micro = CHORD_PAT_MICRO_MAX;
    }
    return true;
}
#endif /* MR_NO_PART_PATTERNS */
