#include "chord.h"

#include <string.h>

static const chord_shape_t k_default_shapes[CHORD_NUM_SHAPES] = {
    {3, {0, 4, 7, 0}},  /* 1 key : major      */
    {3, {0, 3, 7, 0}},  /* 2 keys: minor      */
    {4, {0, 4, 7, 10}}, /* 3 keys: dominant 7 */
    {4, {0, 3, 7, 10}}, /* 4 keys: minor 7    */
};

/* Step lengths in TRANSPORT_PPQ (960) ticks: 1/4. 1/4 1/4T 1/8. 1/8 1/8T 1/16. 1/16 1/16T 1/32 1/32T */
const uint16_t chord_rate_ticks[CHORD_NUM_RATES] = {61440, 30720, 15360, 7680, 3840, 1920, 1440, 960, 640, 720, 480, 320,
                                                    360,  240, 160, 120, 80};

/* Echo delays in ticks: 1/16 1/8T 1/8 1/8. 1/4 1/4. 1/2 1/2. 1 bar 2 bars (4/4) */
const uint16_t chord_delay_ticks[CHORD_NUM_DELAYS] = {240, 320, 480, 720, 960, 1440, 1920, 2880, 3840, 7680};

void chord_default_part(chord_part_t *part)
{
    part->tones = CHORD_TONES_ALL;
    part->inversion = 0;
    part->octave = 0;
    part->low = 0;
    part->high = MIDI_NOTE_COUNT - 1;
    part->max_voices = CHORD_MAX_VOICES;
    part->channel = CHORD_CHANNEL_SAME;
    part->rhythm = CHORD_RHYTHM_HOLD;
    part->rate = CHORD_RATE_DEFAULT;
    part->gate = 50;
    part->span = 1;
    part->strum_ms = 0;
    part->follow = 0; /* Part 1 */
    part->delay = CHORD_DELAY_DEFAULT;
    part->transpose = 0;
    part->level = 100;
    part->vel_curve = CHORD_VEL_AS_PLAYED;
    part->humanize = 0;
    part->swing = 50;
    part->strum_dir = CHORD_STRUM_UP;
    part->vel_bass = part->vel_inner = part->vel_top = 0;
    part->inv_follow = CHORD_INV_SHIFT;
    part->chance = 100;
    part->cond = CHORD_COND_ALWAYS;
    part->neighbor = 0;
    part->rand_oct = 0;
    part->rand_note = 0;
    part->ratchet = 0;
    part->ratchet_max = 3;
    part->lock = 0;
    part->seed = 0;
    part->vintage = 0;
    part->drift = CHORD_DRIFT_MEDIUM;
    part->bend_range = 2;
    part->clock = CHORD_CLOCK_RATE;
    part->pat_length = CHORD_PAT_DEFAULT_LENGTH;
    part->quantize = 100;
    part->seq_mode = CHORD_SEQ_IN_KEY;
    part->seq_gate = CHORD_SEQ_FREE;
    part->seq_shift = 0;
    part->mute = 0;
    part->solo = 0;
    part->gain = 100;
    part->color = CHORD_COLOR_AS_PLAYED;
    part->nudge_ms = 0;
    part->harmony = 1;
    part->harmony_mode = CHORD_HARMONY_RETRIGGER;
}

void chord_default_ensemble(chord_ensemble_t *ens)
{
    ens->pattern = CHORD_ENS_UP;
    ens->deal = CHORD_DEAL_ROUND_ROBIN;
    ens->rate = CHORD_RATE_DEFAULT;
    ens->gate = 50;
    ens->span = 1;
    ens->density = 1;
    ens->swing = 50;
    /* The plan's example: A:root, B:3rd, C:5th, B:7th */
    static const chord_step_t k_steps[CHORD_MAX_STEPS] = {
        {1, 0}, {2, 1}, {3, 2}, {2, 3}, {1, 4}, {2, 1}, {3, 2}, {2, 3}};
    ens->length = 4;
    memcpy(ens->steps, k_steps, sizeof k_steps);
}

void chord_default_config(chord_config_t *cfg)
{
    cfg->mode = CHORD_MODE_CASIO;
    cfg->latch = 0;
    cfg->key = 0;
    cfg->scale = CHORD_SCALE_MAJOR;
    cfg->in_channel = CHORD_CHANNEL_OMNI;
    cfg->out_channel = CHORD_CHANNEL_SAME;
    cfg->settle_ms = 15;
    cfg->reach = CHORD_REACH_OFF;
    memcpy(cfg->shapes, k_default_shapes, sizeof k_default_shapes);
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        chord_default_part(&cfg->parts[p]);
        /* Echo: each part follows the previous one (Part 1, the first, follows Part 2) */
        cfg->parts[p].follow = p == 0 ? 1 : (uint8_t)(p - 1u);
        cfg->parts[p].neighbor = cfg->parts[p].follow; /* Nei: the part to the left, too */
    }
    chord_default_ensemble(&cfg->ensemble);
    cfg->pat_reset = 0; /* never (M13d) */
}

void chord_init(chord_engine_t *e, const chord_config_t *cfg, const transport_t *tr,
                chord_mask_t part_mask, chord_emit_fn emit, void *ctx)
{
    memset(e, 0, sizeof *e);
    e->cfg = cfg;
    e->tr = tr;
    e->part_mask = part_mask;
    e->emit = emit;
    e->emit_ctx = ctx;
    e->rng = 0x9E3779B9u; /* any non-zero seed: deterministic, testable */
    e->reach_root = 0xFF;
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        e->parts[p].lock_block = 0xFFFFFFFFu;
    }
}

/* ---- held-key bitset ---------------------------------------------------- */

static bool held_test(const chord_engine_t *e, uint8_t n)
{
    return (e->held[n >> 3] >> (n & 7u)) & 1u;
}
static void held_set(chord_engine_t *e, uint8_t n) { e->held[n >> 3] |= (uint8_t)(1u << (n & 7u)); }
static void held_clear(chord_engine_t *e, uint8_t n) { e->held[n >> 3] &= (uint8_t)~(1u << (n & 7u)); }

static bool down_test(const chord_engine_t *e, uint8_t n) { return (e->down[n >> 3] >> (n & 7u)) & 1u; }
static void down_set(chord_engine_t *e, uint8_t n) { e->down[n >> 3] |= (uint8_t)(1u << (n & 7u)); }
static void down_clear(chord_engine_t *e, uint8_t n) { e->down[n >> 3] &= (uint8_t)~(1u << (n & 7u)); }

static void order_remove(chord_engine_t *e, uint8_t note)
{
    for (uint8_t i = 0; i < e->order_count; i++) {
        if (e->order[i] == note) {
            memmove(&e->order[i], &e->order[i + 1], (size_t)(e->order_count - i - 1u));
            e->order_count--;
            return;
        }
    }
}

static uint8_t held_lowest(const chord_engine_t *e)
{
    for (uint8_t i = 0; i < sizeof e->held; i++) {
        uint8_t byte = e->held[i];
        if (byte) {
            uint8_t bit = 0;
            while (!(byte & 1u)) {
                byte >>= 1;
                bit++;
            }
            return (uint8_t)(i * 8u + bit);
        }
    }
    return 0xFF;
}

/* ---- voicing (pure) ---------------------------------------------------- */

static bool contains(const uint8_t *notes, uint8_t count, uint8_t n)
{
    for (uint8_t i = 0; i < count; i++) {
        if (notes[i] == n) return true;
    }
    return false;
}

static void sort_u8(uint8_t *a, uint8_t n)
{
    for (uint8_t i = 1; i < n; i++) {
        uint8_t x = a[i];
        uint8_t j = i;
        for (; j > 0 && a[j - 1] > x; j--) a[j] = a[j - 1];
        a[j] = x;
    }
}

static void sort_i16(int16_t *a, uint8_t n)
{
    for (uint8_t i = 1; i < n; i++) {
        int16_t x = a[i];
        uint8_t j = i;
        for (; j > 0 && a[j - 1] > x; j--) a[j] = a[j - 1];
        a[j] = x;
    }
}

void chord_color(const chord_harmony_t *h, uint8_t color, chord_harmony_t *out)
{
    *out = *h;
    if (color == CHORD_COLOR_AS_PLAYED || color >= CHORD_NUM_COLORS || h->count == 0) {
        return;
    }
    /* what carries over: the third (minor if b3 without 3; sus / power = major) and the 7th */
    uint8_t third = 4, seventh = 0;
    bool has3 = false, has_b3 = false, has_b5 = false;
    for (uint8_t i = 1; i < h->count && i < CHORD_MAX_VOICES; i++) {
        uint8_t iv = h->intervals[i] % 12;
        has3 |= iv == 4;
        has_b3 |= iv == 3;
        has_b5 |= iv == 6;
        if (iv >= 9 && iv <= 11) seventh = iv;
    }
    if (has_b3 && !has3) third = 3;
    if (seventh == 9 && !(has_b3 && has_b5)) seventh = 0; /* a 6th, not a dim 7th */
    uint8_t sev = seventh ? seventh : (third == 4 ? 11 : 10); /* maj7 / m7 */
    uint8_t dom = seventh ? seventh : 10;
    static const uint8_t k_fixed[CHORD_NUM_COLORS][CHORD_MAX_VOICES + 1] = {
        [CHORD_COLOR_SUS2] = {3, 0, 2, 7},     [CHORD_COLOR_SUS4] = {3, 0, 5, 7},
        [CHORD_COLOR_7SUS4] = {4, 0, 5, 7, 10}, [CHORD_COLOR_MAJ7_SH11] = {4, 0, 4, 11, 18},
        [CHORD_COLOR_ALTERED] = {4, 4, 10, 15, 20}, [CHORD_COLOR_QUARTAL] = {4, 0, 5, 10, 15},
        [CHORD_COLOR_DIM7] = {4, 0, 3, 6, 9},  [CHORD_COLOR_AUG] = {3, 0, 4, 8},
    };
    uint8_t iv[CHORD_MAX_VOICES], n = 4;
    switch (color) {
    case CHORD_COLOR_SIXTH:      iv[0] = 0; iv[1] = third; iv[2] = 7; iv[3] = 9; break;
    case CHORD_COLOR_ADD9:       iv[0] = 0; iv[1] = third; iv[2] = 7; iv[3] = 14; break;
    case CHORD_COLOR_SIX_NINE:   iv[0] = 0; iv[1] = third; iv[2] = 9; iv[3] = 14; break;
    case CHORD_COLOR_SEVENTH:    iv[0] = 0; iv[1] = third; iv[2] = 7; iv[3] = sev; break;
    case CHORD_COLOR_NINTH:      iv[0] = third; iv[1] = 7; iv[2] = sev; iv[3] = 14; break;
    case CHORD_COLOR_ELEVENTH:   iv[0] = 0; iv[1] = dom; iv[2] = 14; iv[3] = 17; break;
    case CHORD_COLOR_THIRTEENTH: iv[0] = 0; iv[1] = third; iv[2] = third == 4 ? dom : sev; iv[3] = 21; break;
    default:
        n = k_fixed[color][0];
        memcpy(iv, &k_fixed[color][1], n);
        break;
    }
    out->count = n;
    memcpy(out->intervals, iv, n);
}

uint8_t chord_voice(const chord_harmony_t *hp, const chord_part_t *part,
                    uint8_t out[CHORD_MAX_VOICES])
{
    int16_t v[CHORD_MAX_VOICES];
    uint8_t n = 0;
    chord_harmony_t colored;
    const chord_harmony_t *h = hp;
    if (part->color != CHORD_COLOR_AS_PLAYED) {
        chord_color(hp, part->color, &colored);
        h = &colored;
    }

    /* 1. tones */
    for (uint8_t i = 0; i < h->count && i < CHORD_MAX_VOICES; i++) {
        if ((part->tones >> i) & 1u) {
            v[n++] = (int16_t)(h->root + h->intervals[i]);
        }
    }
    if (n == 0) {
        return 0;
    }
    sort_i16(v, n);

    /* 2. inversion: the lowest tone goes up an octave, `inversion` times; the
     * harmony's shift (diatonic reach) continues past the octave, or goes down */
    int k = part->inversion % n;
    if (part->inv_follow == CHORD_INV_SHIFT) {
        k += h->inversion;
    }
    for (; k > 0; k--) {
        v[0] = (int16_t)(v[0] + 12);
        sort_i16(v, n);
    }
    for (; k < 0; k++) {
        v[n - 1] = (int16_t)(v[n - 1] - 12);
        sort_i16(v, n);
    }
    /* Bass: the shifted chord's lowest tone goes in the bass (a slash chord, C/E).
     * A single note moves to the nearest such tone (ties down); a fuller voicing
     * gets it added below, replacing the top voice if the part is full. */
    if (part->inv_follow == CHORD_INV_BASS && h->inversion != 0 && h->count > 0) {
        int c = h->count;
        int t = ((h->inversion % c) + c) % c;
        int up = ((h->root + h->intervals[t]) - v[0]) % 12; /* 0..11 above, as a pitch class */
        if (up < 0) up += 12;
        if (up != 0) {
            if (n == 1) {
                v[0] = (int16_t)(v[0] + (up < 6 ? up : up - 12));
            } else {
                if (n == CHORD_MAX_VOICES) n--;
                memmove(&v[1], &v[0], (size_t)n * sizeof v[0]);
                v[0] = (int16_t)(v[1] + up - 12);
                n++;
            }
        }
    }

    /* 3. octave, 4. range */
    int16_t lo = part->low, hi = part->high;
    if (lo > hi) {
        int16_t t = lo;
        lo = hi;
        hi = t;
    }
    if (hi > MIDI_NOTE_COUNT - 1) hi = MIDI_NOTE_COUNT - 1;
    uint8_t m = 0;
    for (uint8_t i = 0; i < n; i++) {
        int16_t x = (int16_t)(v[i] + 12 * part->octave);
        if (x < 0 || x > MIDI_NOTE_COUNT - 1) {
            continue; /* no such MIDI note */
        }
        while (x < lo) x = (int16_t)(x + 12);
        while (x > hi) x = (int16_t)(x - 12);
        if (x < lo || contains(out, m, (uint8_t)x)) {
            continue; /* range narrower than an octave and no fit, or a duplicate */
        }
        out[m++] = (uint8_t)x;
    }
    sort_u8(out, m);

    /* 5. max voices: keep the lowest */
    uint8_t max = part->max_voices;
    if (max == 0 || max > CHORD_MAX_VOICES) {
        max = CHORD_MAX_VOICES;
    }
    return m < max ? m : max;
}

/* ---- per-part note tracking ----------------------------------------------- */

static uint8_t part_channel(const chord_engine_t *e, const chord_part_t *part)
{
    uint8_t ch = part->channel != CHORD_CHANNEL_SAME ? part->channel
                 : e->cfg->out_channel != CHORD_CHANNEL_SAME ? e->cfg->out_channel
                                                              : e->harmony.channel;
    return ch & 0x0Fu;
}

static void echo_record(chord_engine_t *e, uint8_t leader, uint8_t note, uint8_t vel, uint8_t depth);

/* Nudge: queued notes that are due (all: every one) go out, each part's in order. */
static void nudge_run(chord_engine_t *e, bool all)
{
    chord_mask_t wait = 0; /* parts with an earlier note still waiting */
    uint8_t n = 0;
    for (uint8_t i = 0; i < e->nudge_count; i++) {
        uint8_t p = e->nudge[i].part;
        if (!((wait >> p) & 1u) && (all || (int32_t)(e->now_us - e->nudge[i].due_us) >= 0)) {
            e->emit(e->emit_ctx, p, &e->nudge[i].m);
        } else {
            wait |= (chord_mask_t)(1u << p);
            e->nudge[n++] = e->nudge[i];
        }
    }
    e->nudge_count = n;
    e->nudge_wait = wait;
}

/* Every note any part plays goes through here: out to the part's port, and
 * into the echo queue for the parts that follow it. vel 0 = note-off.
 * A nudged part's notes (on and off alike) wait in e->nudge, nudge_ms; the echo queue
 * gets them now (followers time from the note, then their own nudge). */
static void out_note(chord_engine_t *e, uint8_t p, uint8_t ch, uint8_t note, uint8_t vel, uint8_t depth)
{
    midi_msg_t m = vel ? midi_note_on(ch, note, vel) : midi_note_off(ch, note, 0);
    uint8_t ms = e->cfg->parts[p].nudge_ms;
    if (ms || ((e->nudge_wait >> p) & 1u)) {
        if (e->nudge_count == CHORD_NUDGE_Q) nudge_run(e, true); /* full (rare): everything goes now */
        uint8_t i = e->nudge_count++;
        e->nudge[i].due_us = e->now_us + ms * 1000u;
        e->nudge[i].part = p;
        e->nudge[i].m = m;
        e->nudge_wait |= (chord_mask_t)(1u << p);
    } else {
        e->emit(e->emit_ctx, p, &m);
    }
    echo_record(e, p, note, vel, depth);
}

static uint32_t xorshift(uint32_t *s);

/* ---- randomness per part (R7) and chance (M14) ---------------------------- */

/* A part's stream for a seed: different for every (part, seed), never 0. */
static uint32_t seed_for(uint8_t p, uint8_t seed)
{
    uint32_t x = (uint32_t)(p + 1u) * 0x9E3779B9u ^ (uint32_t)(seed % 100u + 1u) * 0x85EBCA6Bu;
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    return x ? x : 0x6D2B79F5u;
}

static void reseed(chord_engine_t *e, uint8_t p)
{
    uint8_t seed = (uint8_t)(e->cfg->parts[p].seed % 100u);
    e->parts[p].rng = seed_for(p, seed);
    e->parts[p].seeded = (uint8_t)(seed + 1u);
}

/* The part's own random stream (re-seeded when its seed setting changes). */
static uint32_t *part_rng(chord_engine_t *e, uint8_t p)
{
    if (e->parts[p].seeded != (uint8_t)(e->cfg->parts[p].seed % 100u + 1u)) {
        reseed(e, p);
    }
    return &e->parts[p].rng;
}

/* true `pct` % of the time; 0 and 100 don't draw (so they don't disturb the stream). */
static bool roll(uint32_t *rng, uint8_t pct)
{
    return pct >= 100 || (pct > 0 && xorshift(rng) % 100u < pct);
}

#define BAR_TICKS (4u * TRANSPORT_PPQ)

/* Which pass (bar) since pass 0. A jump back before the origin (a host loop)
 * starts counting again from that bar. */
static uint32_t current_pass(chord_engine_t *e)
{
    if (e->tr == NULL) return 0;
    uint32_t t = transport_ticks(e->tr, e->now_us);
    if ((int32_t)(t - e->pass_origin) < 0) e->pass_origin = t - t % BAR_TICKS;
    return (t - e->pass_origin) / BAR_TICKS;
}

/* Passes start over: Pre/Nei forget, locked streams re-seed at their next event. */
static void restart_passes(chord_engine_t *e, uint32_t origin)
{
    e->pass_origin = origin;
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        e->parts[p].cond_last = false;
        e->parts[p].lock_block = 0xFFFFFFFFu;
    }
}

bool chord_cond_ab(uint8_t cond, uint8_t *a, uint8_t *b)
{
    if (cond < CHORD_COND_AB || cond >= CHORD_NUM_CONDS) return false;
    uint8_t k = (uint8_t)(cond - CHORD_COND_AB);
    for (uint8_t bb = 2; bb <= 8; bb++) {
        if (k < bb) {
            *a = (uint8_t)(k + 1u);
            *b = bb;
            return true;
        }
        k = (uint8_t)(k - bb);
    }
    return false;
}

void chord_set_fill(chord_engine_t *e, bool on) { e->fill = on; }

/* Does trig condition `c` pass on pass (bar) / loop `pass`? *updates: whether this
 * result becomes the part's "last" (Pre / Nei don't update it). */
static bool cond_ok(chord_engine_t *e, uint8_t p, uint8_t c, uint32_t pass, bool *updates)
{
    const chord_part_t *part = &e->cfg->parts[p];
    const chord_part_state_t *st = &e->parts[p];
    uint8_t nei = part->neighbor < CHORD_MAX_PARTS ? part->neighbor : p;
    uint8_t a, b;
    *updates = true;
    switch (c) {
    case CHORD_COND_FIRST: return pass == 0;
    case CHORD_COND_NOT_FIRST: return pass != 0;
    case CHORD_COND_FILL: return e->fill;
    case CHORD_COND_NOT_FILL: return !e->fill;
    case CHORD_COND_PRE: *updates = false; return st->cond_last;
    case CHORD_COND_NOT_PRE: *updates = false; return !st->cond_last;
    case CHORD_COND_NEI: *updates = false; return e->parts[nei].cond_last;
    case CHORD_COND_NOT_NEI: *updates = false; return !e->parts[nei].cond_last;
    default: return chord_cond_ab(c, &a, &b) ? pass % b == (uint32_t)(a - 1u) : true;
    }
}

/* Does part p's next event play? Trig condition, then chance. Call once per event,
 * before anything else draws from the part's stream (Lock re-seeds here). */
static bool part_plays(chord_engine_t *e, uint8_t p)
{
    const chord_part_t *part = &e->cfg->parts[p];
    chord_part_state_t *st = &e->parts[p];
    uint32_t pass = current_pass(e);
    if (part->lock >= 1 && part->lock < CHORD_LOCK_OPTIONS) {
        uint32_t block = pass >> (part->lock - 1u); /* 1, 2, 4, 8 bars */
        if (block != st->lock_block) {
            st->lock_block = block;
            reseed(e, p); /* the same choices again, every block */
        }
    }
    uint32_t *rng = part_rng(e, p);
    uint8_t c = part->cond < CHORD_NUM_CONDS ? part->cond : CHORD_COND_ALWAYS;
    uint8_t pct = part->chance > 100 ? 100 : part->chance;
    if (c == CHORD_COND_ALWAYS && pct == 100) {
        return true;
    }
    bool updates;
    bool ok = cond_ok(e, p, c, pass, &updates);
    if (ok && pct < 100) {
        ok = roll(rng, pct);
    }
    if (updates) {
        st->cond_last = ok;
    }
    return ok;
}

#ifndef MR_NO_PART_PATTERNS
/* A pattern step's own trig condition (M13d), checked before the part's: A:B counts
 * loops of the part's pattern (Elektron-style), not bars. Draws nothing random. */
static bool step_plays(chord_engine_t *e, uint8_t p, uint8_t cond, uint32_t loop)
{
    if (cond == CHORD_COND_ALWAYS || cond >= CHORD_NUM_CONDS) return true;
    bool updates;
    bool ok = cond_ok(e, p, cond, loop, &updates);
    if (updates) e->parts[p].cond_last = ok;
    return ok;
}
#endif

static bool pending(const chord_part_state_t *st, uint8_t note)
{
    for (uint8_t i = 0; i < st->pend_count; i++) {
        if (st->pend[i].note == note) return true;
    }
    return false;
}

static void pend_remove(chord_part_state_t *st, uint8_t i)
{
    st->pend_count--;
    memmove(&st->pend[i], &st->pend[i + 1], (size_t)(st->pend_count - i) * sizeof st->pend[0]);
}

/* A part's velocity curve (M7). */
static uint8_t shape_velocity(uint8_t curve, uint8_t v)
{
    switch (curve) {
    case CHORD_VEL_SOFT: return (uint8_t)(v + (uint32_t)(127u - v) * v / 254u); /* concave */
    case CHORD_VEL_HARD: return (uint8_t)((uint32_t)v * v / 127u);              /* convex  */
    case CHORD_VEL_FIXED_64: return 64;
    case CHORD_VEL_FIXED_96: return 96;
    case CHORD_VEL_FIXED_127: return 127;
    default: return v;
    }
}

static void sound(chord_engine_t *e, uint8_t p, uint8_t ch, uint8_t note, uint8_t vel, uint8_t depth)
{
    chord_part_state_t *st = &e->parts[p];
    out_note(e, p, ch, note, vel, depth);
    uint8_t i = st->count++; /* keep `notes` ascending: releases go low to high */
    for (; i > 0 && st->notes[i - 1] > note; i--) st->notes[i] = st->notes[i - 1];
    st->notes[i] = note;
    st->channel = ch;
}

/* Every part note-on goes through here: velocity curve, humanize, and an optional
 * extra delay (strum). Anything later than now waits in the part's pend list. */
static void start_note(chord_engine_t *e, uint8_t p, uint8_t ch, uint8_t note, uint8_t vel,
                       int8_t vel_offset, uint32_t delay_us, uint8_t depth)
{
    const chord_part_t *part = &e->cfg->parts[p];
    chord_part_state_t *st = &e->parts[p];
    if (st->count + st->pend_count >= CHORD_MAX_VOICES || contains(st->notes, st->count, note) ||
        pending(st, note)) {
        return;
    }
    int v = shape_velocity(part->vel_curve, vel) + vel_offset;
    uint8_t h = part->humanize > 100 ? 100 : part->humanize;
    if (h) {
        uint32_t span = 2u * CHORD_HUMANIZE_MAX_VEL * h / 100u + 1u;
        uint32_t *rng = part_rng(e, p);
        v += (int)(xorshift(rng) % span) - (int)(span / 2u);
        delay_us += xorshift(rng) % (CHORD_HUMANIZE_MAX_US * h / 100u + 1u);
    }
    vel = (uint8_t)(v < 1 ? 1 : v > 127 ? 127 : v);
    if (delay_us == 0) {
        sound(e, p, ch, note, vel, depth);
        return;
    }
    st->channel = ch; /* pending notes play on the channel they were started on */
    st->pend[st->pend_count].due_us = e->now_us + delay_us;
    st->pend[st->pend_count].note = note;
    st->pend[st->pend_count].vel = vel;
    st->pend[st->pend_count].depth = depth;
    st->pend_count++;
}

/* Per-voice velocity (M7): voice i of n, counted from the bottom of the voicing. */
static int8_t voice_offset(const chord_part_t *part, uint8_t i, uint8_t n)
{
    if (n <= 1 || i == 0) return part->vel_bass;
    return i == n - 1 ? part->vel_top : part->vel_inner;
}

/* Strum order (M7): which of n notes plays k-th. */
static uint8_t strum_index(bool down, uint8_t k, uint8_t n)
{
    return down ? (uint8_t)(n - 1u - k) : k;
}

/* Does this strum go down? Alternate flips each time. */
static bool strum_down(const chord_part_t *part, chord_part_state_t *st)
{
    if (part->strum_dir == CHORD_STRUM_DOWN) return true;
    if (part->strum_dir != CHORD_STRUM_ALTERNATE) return false;
    st->strum_flip ^= 1u;
    return st->strum_flip == 0; /* up, down, up, ... */
}

/* Play the scheduled note-ons that are due. */
static void pend_tick(chord_engine_t *e, uint8_t p)
{
    chord_part_state_t *st = &e->parts[p];
    for (uint8_t i = 0; i < st->pend_count;) {
        if ((int32_t)(e->now_us - st->pend[i].due_us) < 0) {
            i++;
            continue;
        }
        uint8_t note = st->pend[i].note, vel = st->pend[i].vel, depth = st->pend[i].depth;
        pend_remove(st, i);
        sound(e, p, st->channel, note, vel, depth);
    }
}

/* Turn off everything this part is sounding (and forget what it was about to play). */
static void all_off(chord_engine_t *e, uint8_t p)
{
    chord_part_state_t *st = &e->parts[p];
    uint8_t n = st->count;
    st->count = 0; /* first: echo bookkeeping below may look at it */
    st->pend_count = 0;
#ifndef MR_NO_PART_PATTERNS
    st->seq_off_count = 0;
#endif
    for (uint8_t i = 0; i < n; i++) {
        out_note(e, p, st->channel, st->notes[i], 0, 0);
    }
}

/* Hold: bring the sounding notes in line with the voicing, as a diff. */
static void render_hold(chord_engine_t *e, uint8_t p)
{
    const chord_part_t *part = &e->cfg->parts[p];
    chord_part_state_t *st = &e->parts[p];
    if (e->new_chord && e->harmony.count) {
        st->hold_skip = !part_plays(e, p); /* chance: once per chord, not per refresh */
    }
    uint8_t target[CHORD_MAX_VOICES];
    uint8_t tcount = st->hold_skip ? 0 : chord_voice(&e->harmony, part, target);

    uint8_t ch = tcount ? part_channel(e, part) : st->channel;
    /* A channel change means nothing can be kept. */
    bool same_ch = (ch == st->channel);

    /* Not-yet-played notes the new voicing doesn't want: just forget them. */
    for (uint8_t i = st->pend_count; i-- > 0;) {
        if (!same_ch || !contains(target, tcount, st->pend[i].note)) pend_remove(st, i);
    }
    /* Note-offs first, so a receiving synth frees voices before new ones arrive. */
    uint8_t kept = 0;
    for (uint8_t i = 0; i < st->count; i++) {
        if (!same_ch || !contains(target, tcount, st->notes[i])) {
            out_note(e, p, st->channel, st->notes[i], 0, 0);
        } else {
            st->notes[kept++] = st->notes[i];
        }
    }
    st->count = kept;
    if (tcount) st->channel = ch;
    /* New notes, `strum` apart in the strum direction (and humanized). */
    bool down = tcount > 1 && part->strum_ms && strum_down(part, st);
    uint32_t strum = 0;
    for (uint8_t k = 0; k < tcount; k++) {
        uint8_t i = strum_index(down, k, tcount);
        if (!contains(st->notes, st->count, target[i]) && !pending(st, target[i])) {
            start_note(e, p, ch, target[i], e->harmony.velocity, voice_offset(part, i, tcount), strum, 0);
            strum += (uint32_t)part->strum_ms * 1000u;
        }
    }
}

/* ---- stepping (shared by arps and the ensemble) --------------------------------- */

enum { MODE_HOLD = 0, MODE_STEPS, MODE_ENSEMBLE, MODE_ECHO, MODE_PATTERN };

static uint32_t rate_ticks(uint8_t rate)
{
    return chord_rate_ticks[rate < CHORD_NUM_RATES ? rate : CHORD_RATE_DEFAULT];
}

static uint8_t clamp_span(uint8_t span)
{
    return span < 1 ? 1 : span > CHORD_MAX_SPAN ? CHORD_MAX_SPAN : span;
}

static uint32_t next_boundary(uint32_t now_tick, uint32_t rate)
{
    return (now_tick / rate + 1u) * rate;
}

/* Start: the first step is now; the next on the grid (playing) or one step on. */
static void stepper_start(const chord_engine_t *e, chord_stepper_t *s, uint32_t rate, uint32_t now_tick)
{
    s->running = true;
    s->on_grid = e->tr->playing;
    s->next_tick = s->on_grid ? next_boundary(now_tick, rate) : now_tick + rate;
}

/* Is a step due now? Locks to the grid when the transport starts, resyncs after
 * the host jumps (loop/locate), skips steps missed while nothing ticked. */
static bool stepper_due(const chord_engine_t *e, chord_stepper_t *s, uint32_t rate, uint32_t now_tick,
                        uint32_t *step_tick)
{
    if (e->tr->playing && !s->on_grid) {
        s->on_grid = true;
        s->next_tick = next_boundary(now_tick, rate);
    } else if (!e->tr->playing) {
        s->on_grid = false;
    }
    if ((int32_t)(s->next_tick - now_tick) > (int32_t)rate) {
        s->next_tick = s->on_grid ? next_boundary(now_tick, rate) : now_tick + rate;
    }
    int32_t late = (int32_t)(now_tick - s->next_tick);
    if (late < 0) {
        return false;
    }
    *step_tick = s->next_tick;
    if ((uint32_t)late >= rate) {
        *step_tick = now_tick - (uint32_t)late % rate;
    }
    s->next_tick = *step_tick + rate;
    return true;
}

/* Gate: a fraction of the step, never past the next step. 100% = legato (the
 * next step, or the end of the chord, turns it off). */
static void schedule_gate(chord_part_state_t *st, uint8_t gate_pct, uint32_t rate, uint32_t step_tick,
                          uint32_t next_tick)
{
    uint32_t gate = gate_pct == 0 ? 1u : gate_pct > 100 ? 100u : gate_pct;
    uint32_t len = (uint32_t)(next_tick - step_tick);
    uint32_t off = rate * gate / 100u;
    st->off_pending = gate < 100u;
    st->off_tick = step_tick + (off < len ? off : len);
}

/* Swing: every second step of the grid starts later, by (swing - 50)% of two steps
 * (swing 66 ~ triplet feel). */
static uint32_t swing_delay_us(const chord_engine_t *e, uint8_t swing, uint32_t rate, uint32_t step_tick)
{
    if (swing <= 50 || !((step_tick / rate) & 1u)) {
        return 0;
    }
    uint32_t extra = 2u * rate * (uint32_t)((swing > 75 ? 75 : swing) - 50) / 100u;
    return transport_duration_us(e->tr, extra);
}

static void gate_tick(chord_engine_t *e, uint8_t p, uint32_t now_tick)
{
    chord_part_state_t *st = &e->parts[p];
    if (st->off_pending && (int32_t)(now_tick - st->off_tick) >= 0) {
        all_off(e, p);
        st->off_pending = false; /* (all_off also drops notes still waiting to strum) */
    }
}

static uint32_t xorshift(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *s = x;
}

/* Index into a pattern of `len` notes for step `step`: up / down / up-down
 * (ends not repeated) / random. *period = steps before it repeats. */
static uint8_t pattern_index(uint8_t pattern, uint8_t step, uint8_t len, uint32_t *rng, uint8_t *period)
{
    *period = (pattern == CHORD_ENS_UPDOWN && len > 1) ? (uint8_t)(2u * (len - 1u)) : len;
    switch (pattern) {
    case CHORD_ENS_DOWN:
        return (uint8_t)(len - 1u - step % len);
    case CHORD_ENS_UPDOWN: {
        if (len < 2) return 0;
        uint8_t s = (uint8_t)(step % *period);
        return s < len ? s : (uint8_t)(*period - s);
    }
    case CHORD_ENS_RANDOM:
        return (uint8_t)(xorshift(rng) % len);
    default:
        return (uint8_t)(step % len);
    }
}

/* ---- arp / chord rhythms (one part, its own steps) ------------------------------- */

static uint8_t clamp_harmony(uint8_t h)
{
    return h < 1 ? 1 : h > CHORD_MAX_VOICES ? CHORD_MAX_VOICES : h;
}

static bool is_arp_rhythm(uint8_t r)
{
    return r == CHORD_RHYTHM_UP || r == CHORD_RHYTHM_DOWN || r == CHORD_RHYTHM_UPDOWN ||
           r == CHORD_RHYTHM_PLAYED || r == CHORD_RHYTHM_RANDOM;
}

/* Sorted unique chord-tone ladder from `v[0..n-1]`, extending into upper octaves (and
 * into lower octaves if the upper octaves hit the MIDI 127 ceiling). */
static uint8_t build_ladder(const uint8_t *v, uint8_t n, uint8_t need, uint8_t *out, uint8_t cap)
{
    if (need > cap) need = cap;
    uint8_t tmp[40], m = 0;
    uint8_t max_oct = (uint8_t)(need / n + 3u);
    for (uint8_t oct = 0; oct <= max_oct && m < sizeof tmp; oct++) {
        bool any = false;
        for (uint8_t i = 0; i < n && m < sizeof tmp; i++) {
            uint16_t note = (uint16_t)(v[i] + 12u * oct);
            if (note < MIDI_NOTE_COUNT) {
                any = true;
                if (!contains(tmp, m, (uint8_t)note)) tmp[m++] = (uint8_t)note;
            }
        }
        if (!any) break;
    }
    sort_u8(tmp, m);
    if (m > need) m = need;
    for (uint8_t oct = 1; m < need && oct <= max_oct; oct++) {
        bool any = false;
        for (uint8_t i = n; i-- > 0 && m < need;) {
            int16_t note = (int16_t)v[i] - (int16_t)(12 * oct);
            if (note >= 0) {
                any = true;
                if (!contains(tmp, m, (uint8_t)note)) tmp[m++] = (uint8_t)note;
            }
        }
        if (!any) break;
    }
    sort_u8(tmp, m);
    memcpy(out, tmp, m);
    return m;
}

/* Per-voice random note for multi-note arp steps: each voice rolls independently and
 * swaps to another chord tone without duplicating another note in the same step. */
static void arp_rand_note_multi(const uint8_t *v, uint8_t n, uint8_t pct, uint32_t *rng,
                                uint8_t *out, uint8_t m)
{
    if (pct == 0 || n <= 1 || m == 0) return;
    static const int8_t k_do[3] = {0, 1, -1};
    for (uint8_t i = 0; i < m; i++) {
        if (!roll(rng, pct)) continue;
        int16_t rel = (int16_t)((int)out[i] - (int)v[0]);
        int16_t oct = rel >= 0 ? (int16_t)(rel / 12) : (int16_t)((rel - 11) / 12);
        uint8_t choices[CHORD_MAX_VOICES * 3], cn = 0;
        for (uint8_t pass = 0; pass < 3; pass++) {
            for (uint8_t t = 0; t < n; t++) {
                int16_t cand = (int16_t)(v[t] + 12 * (oct + k_do[pass]));
                if (cand < 0 || cand >= MIDI_NOTE_COUNT) continue;
                if ((uint8_t)cand == out[i]) continue;
                if (!contains(out, m, (uint8_t)cand) && !contains(choices, cn, (uint8_t)cand)) {
                    choices[cn++] = (uint8_t)cand;
                }
            }
            if (pass == 0 && cn > 0) break;
        }
        if (cn > 0) out[i] = choices[xorshift(rng) % cn];
    }
    sort_u8(out, m);
}

/* The notes step `step` plays (ascending); 0 = a rest (e.g. octave above MIDI).
 * *period = the pattern's length in steps, so the caller can wrap `step`.
 * Fills `offs[0..m-1]` with per-voice Balance velocity offsets. */
static uint8_t step_notes(chord_engine_t *e, uint8_t p, uint8_t step, bool plays,
                          uint8_t out[CHORD_MAX_VOICES], uint8_t *period, int8_t offs[CHORD_MAX_VOICES])
{
    const chord_part_t *part = &e->cfg->parts[p];
    memset(offs, 0, CHORD_MAX_VOICES * sizeof offs[0]);
    uint8_t asc[CHORD_MAX_VOICES], v[CHORD_MAX_VOICES];
    uint8_t n = chord_voice(&e->harmony, part, asc);
    *period = 1;
    if (n == 0) {
        return 0;
    }
    memcpy(v, asc, n);
    uint8_t span = clamp_span(part->span);
    if (part->rhythm == CHORD_RHYTHM_CHORD) {
        *period = span;
        uint8_t shift = (uint8_t)(12u * (step % span));
        uint8_t m = 0;
        for (uint8_t i = 0; i < n; i++) {
            if (v[i] + shift < MIDI_NOTE_COUNT) out[m++] = (uint8_t)(v[i] + shift);
        }
        for (uint8_t i = 0; i < m; i++) offs[i] = voice_offset(part, i, m);
        return m;
    }
    if (part->rhythm == CHORD_RHYTHM_PLAYED) {
        /* Reorder the voicing by when each note's pitch class was pressed; notes
         * nobody pressed (e.g. an added 5th) go last, low to high. */
        uint8_t rank[CHORD_MAX_VOICES];
        for (uint8_t i = 0; i < n; i++) {
            rank[i] = (uint8_t)(32u + i);
            for (uint8_t k = 0; k < e->order_count; k++) {
                if (e->order[k] % 12u == v[i] % 12u) {
                    rank[i] = k;
                    break;
                }
            }
        }
        for (uint8_t i = 1; i < n; i++) { /* insertion sort by rank */
            uint8_t x = v[i], r = rank[i], j = i;
            for (; j > 0 && rank[j - 1] > r; j--) {
                v[j] = v[j - 1];
                rank[j] = rank[j - 1];
            }
            v[j] = x;
            rank[j] = r;
        }
    }
    uint8_t harm = clamp_harmony(part->harmony);
    /* The arp rhythms share the ensemble's pattern shapes (same order of enum values). */
    uint8_t pattern = part->rhythm == CHORD_RHYTHM_DOWN     ? CHORD_ENS_DOWN
                      : part->rhythm == CHORD_RHYTHM_UPDOWN ? CHORD_ENS_UPDOWN
                      : part->rhythm == CHORD_RHYTHM_RANDOM ? CHORD_ENS_RANDOM
                                                            : CHORD_ENS_UP;
    uint8_t len = (uint8_t)(n * span); /* the pattern's notes: voicing, then octaves up */
    uint32_t *rng = part_rng(e, p);

    if (harm == 1) {
        uint8_t idx = pattern_index(pattern, step, len, rng, period);
        if (plays && n > 1 && roll(rng, part->rand_note)) {
            idx = (uint8_t)(idx / n * n + xorshift(rng) % n); /* another tone, same octave */
        }
        uint16_t note = (uint16_t)(v[idx % n] + 12u * (idx / n));
        if (note >= MIDI_NOTE_COUNT) {
            return 0;
        }
        /* Its voice (bass / inner / top) by pitch in the ascending voicing */
        for (uint8_t i = 0; i < n; i++) {
            if (asc[i] % 12u == note % 12u) {
                offs[0] = voice_offset(part, i, n);
                break;
            }
        }
        out[0] = (uint8_t)note;
        return 1;
    }

    uint8_t m = 0;
    if (part->rhythm == CHORD_RHYTHM_RANDOM) {
        /* Random leapfrog: keep H-1 voices from the previous step, jump 1 voice to a
         * random unused note in the candidate pool (upper/lower octaves as needed). */
        *period = len;
        if (!plays) return 0;
        uint8_t cand[24];
        uint8_t need = (uint8_t)(len + harm - 1u);
        if (need <= harm) need = (uint8_t)(harm + 1u);
        uint8_t cand_n = build_ladder(asc, n, need, cand, sizeof cand);
        if (cand_n == 0) return 0;
        chord_part_state_t *st = &e->parts[p];
        uint8_t cur[CHORD_MAX_VOICES], cur_n = 0;
        for (uint8_t i = 0; i < st->rand_prev_count && cur_n < harm; i++) {
            if (contains(cand, cand_n, st->rand_prev[i]) && !contains(cur, cur_n, st->rand_prev[i])) {
                cur[cur_n++] = st->rand_prev[i];
            }
        }
        uint8_t target = harm < cand_n ? harm : cand_n;
        if (cur_n == target && cand_n > target) {
            uint8_t unused[24], un = 0;
            for (uint8_t i = 0; i < cand_n; i++) {
                if (!contains(cur, cur_n, cand[i])) unused[un++] = cand[i];
            }
            if (un > 0) {
                uint8_t drop = (uint8_t)(xorshift(rng) % cur_n);
                cur[drop] = unused[xorshift(rng) % un];
            }
        } else {
            while (cur_n < target) {
                uint8_t unused[24], un = 0;
                for (uint8_t i = 0; i < cand_n; i++) {
                    if (!contains(cur, cur_n, cand[i])) unused[un++] = cand[i];
                }
                if (un == 0) break;
                cur[cur_n++] = unused[xorshift(rng) % un];
            }
        }
        sort_u8(cur, cur_n);
        memcpy(st->rand_prev, cur, cur_n);
        st->rand_prev_count = cur_n;
        memcpy(out, cur, cur_n);
        m = cur_n;
    } else if (part->rhythm == CHORD_RHYTHM_PLAYED) {
        /* Press-order sliding window: drop the oldest pressed note, add the next. */
        uint8_t idx = pattern_index(CHORD_ENS_UP, step, len, rng, period);
        for (uint8_t j = 0; j < harm; j++) {
            uint8_t k = (uint8_t)(idx + j);
            int16_t note = (int16_t)(v[k % n] + 12 * (k / n));
            while (note >= MIDI_NOTE_COUNT) note = (int16_t)(note - 12);
            if (note >= 0 && !contains(out, m, (uint8_t)note)) out[m++] = (uint8_t)note;
        }
        /* Near MIDI ceiling where wrapping collided: fill remaining voices from lower octaves. */
        for (uint8_t oct = 1; m < harm && oct <= 4; oct++) {
            for (uint8_t i = n; i-- > 0 && m < harm;) {
                int16_t note = (int16_t)v[i] - (int16_t)(12 * oct);
                if (note >= 0 && !contains(out, m, (uint8_t)note)) out[m++] = (uint8_t)note;
            }
        }
        sort_u8(out, m);
    } else {
        /* UP / DOWN / UP-DOWN: sliding window of `harm` adjacent chord tones over the
         * ascending ladder (bottom moves to top going up; top moves to bottom going down). */
        uint8_t idx = pattern_index(pattern, step, len, rng, period);
        uint8_t ladder[24];
        uint8_t need = (uint8_t)(len + harm - 1u);
        uint8_t ladder_n = build_ladder(asc, n, need, ladder, sizeof ladder);
        if (ladder_n == 0) return 0;
        if (idx + harm > ladder_n) {
            idx = ladder_n > harm ? (uint8_t)(ladder_n - harm) : 0;
        }
        for (uint8_t j = 0; j < harm && idx + j < ladder_n; j++) {
            out[m++] = ladder[idx + j];
        }
    }

    if (plays && m > 0) {
        arp_rand_note_multi(asc, n, part->rand_note, rng, out, m);
    }
    if (m == 1) {
        for (uint8_t i = 0; i < n; i++) {
            if (asc[i] % 12u == out[0] % 12u) {
                offs[0] = voice_offset(part, i, n);
                break;
            }
        }
    } else {
        for (uint8_t i = 0; i < m; i++) offs[i] = voice_offset(part, i, m);
    }
    return m;
}

/* Random octave (M14): the whole step an octave up or down, if it fits in MIDI. */
static void rand_octave(chord_engine_t *e, uint8_t p, uint8_t *notes, uint8_t n)
{
    uint32_t *rng = part_rng(e, p);
    if (n == 0 || !roll(rng, e->cfg->parts[p].rand_oct)) {
        return;
    }
    int shift = (xorshift(rng) & 1u) ? 12 : -12;
    for (int tries = 0; tries < 2; tries++, shift = -shift) {
        bool fits = true;
        for (uint8_t i = 0; i < n; i++) {
            int x = notes[i] + shift;
            if (x < 0 || x > MIDI_NOTE_COUNT - 1) fits = false;
        }
        if (fits) {
            for (uint8_t i = 0; i < n; i++) notes[i] = (uint8_t)(notes[i] + shift);
            return;
        }
    }
}

#ifndef MR_NO_PART_PATTERNS
static void seq_note_on(chord_engine_t *e, uint8_t p, uint8_t ch, uint8_t note, uint8_t vel, uint32_t delay_us,
                        uint32_t off_tick);
#endif

/* Maybe ratchet a step that just started: repeat it 2..ratchet_max times inside `rate`
 * (the first hit is the one just played). False: no ratchet this time. `vels`: per-note
 * velocities of a sequence step (seq = true), else the step's velocity `vel` + `offs`. */
static bool try_ratchet(chord_engine_t *e, uint8_t p, const uint8_t *notes, const int8_t *offs,
                        const uint8_t *vels, uint8_t n, uint8_t vel, uint8_t gate, uint32_t rate,
                        uint32_t step_tick, uint32_t delay_us, bool seq)
{
    const chord_part_t *part = &e->cfg->parts[p];
    chord_part_state_t *st = &e->parts[p];
    uint32_t *rng = part_rng(e, p);
    st->rat_left = 0;
    if (n == 0 || !roll(rng, part->ratchet)) {
        return false;
    }
    uint8_t max = part->ratchet_max < 2 ? 2 : part->ratchet_max > 4 ? 4 : part->ratchet_max;
    uint8_t hits = (uint8_t)(2u + xorshift(rng) % (max - 1u));
    uint32_t sub = rate / hits;
    if (sub == 0) {
        return false;
    }
    st->rat_left = (uint8_t)(hits - 1u);
    st->rat_len = sub;
    st->rat_tick = step_tick + sub;
    st->rat_gate = gate;
    st->rat_delay_us = delay_us;
    st->rat_n = n;
    st->rat_vel = vel;
    st->rat_seq = seq;
    memcpy(st->rat_notes, notes, n);
    if (offs) memcpy(st->rat_offs, offs, n);
    else memset(st->rat_offs, 0, sizeof st->rat_offs);
    if (vels) memcpy(st->rat_vels, vels, n);
    return true;
}

#ifndef MR_NO_PART_PATTERNS
/* A ratchet hit's length: the gate % of the hit, at least a tick. */
static uint32_t hit_len(uint8_t gate, uint32_t sub)
{
    uint32_t g = gate == 0 ? 1u : gate > 100 ? 100u : gate;
    uint32_t len = sub * g / 100u;
    return len ? len : 1u;
}
#endif

/* After a step's first hit: maybe ratchet it (repeat it 2..ratchet_max times inside
 * the step, each hit gated), else gate it normally. */
static void gate_or_ratchet(chord_engine_t *e, uint8_t p, const uint8_t *notes, const int8_t *offs,
                            uint8_t n, uint8_t gate, uint32_t rate, uint32_t step_tick, uint32_t delay_us)
{
    chord_part_state_t *st = &e->parts[p];
    if (try_ratchet(e, p, notes, offs, NULL, n, e->harmony.velocity, gate, rate, step_tick, delay_us, false)) {
        schedule_gate(st, gate, st->rat_len, step_tick, step_tick + st->rat_len);
        return;
    }
    schedule_gate(st, gate, rate, step_tick, step_tick + rate);
}

/* The next ratchet hit, if it's due: end the last one, play the notes again. */
static void ratchet_tick(chord_engine_t *e, uint8_t p, uint32_t now_tick)
{
    chord_part_state_t *st = &e->parts[p];
    if (!st->rat_left || (int32_t)(now_tick - st->rat_tick) < 0) {
        return;
    }
    uint32_t hit = st->rat_tick;
    uint8_t ch = part_channel(e, &e->cfg->parts[p]);
#ifndef MR_NO_PART_PATTERNS
    if (st->rat_seq) {
        /* sequence notes end on their own: each hit restarts them, gated */
        for (uint8_t i = 0; i < st->rat_n; i++) {
            seq_note_on(e, p, ch, st->rat_notes[i], st->rat_vels[i], st->rat_delay_us,
                        hit + hit_len(st->rat_gate, st->rat_len));
        }
    } else
#endif
    {
        all_off(e, p);
        for (uint8_t i = 0; i < st->rat_n; i++) {
            start_note(e, p, ch, st->rat_notes[i], st->rat_vel, st->rat_offs[i], st->rat_delay_us, 0);
        }
        schedule_gate(st, st->rat_gate, st->rat_len, hit, hit + st->rat_len);
    }
    st->rat_tick = hit + st->rat_len;
    st->rat_left--;
}

/* Emit one stepped rhythm's notes (`notes[0..n-1]`, ascending), applying strum when
 * multiple new notes start together. With `legato` (Tie / Leapfrog or Pattern TIE),
 * common tones stay sustained without retriggering and only leaving notes turn off. */
static void emit_step_notes(chord_engine_t *e, uint8_t p, uint8_t ch, const uint8_t *notes,
                            const int8_t *offs, uint8_t n, uint8_t vel, uint32_t delay_us, bool legato)
{
    const chord_part_t *part = &e->cfg->parts[p];
    chord_part_state_t *st = &e->parts[p];
    uint8_t old[CHORD_MAX_VOICES], old_n = 0, old_ch = st->channel;
    if (legato && st->channel == ch) {
        for (uint8_t i = st->pend_count; i-- > 0;) {
            if (!contains(notes, n, st->pend[i].note)) pend_remove(st, i);
        }
        uint8_t kept = 0;
        for (uint8_t i = 0; i < st->count; i++) {
            if (contains(notes, n, st->notes[i])) st->notes[kept++] = st->notes[i];
            else old[old_n++] = st->notes[i];
        }
        st->count = kept;
#ifndef MR_NO_PART_PATTERNS
        st->seq_off_count = 0;
#endif
    } else {
        all_off(e, p);
    }

    /* Multi-note steps release leaving notes first so a poly synth frees voices before new
     * ones arrive; mono tie with no delay releases after for legato glide (Pattern TIE). */
    bool off_after = legato && n == 1 && delay_us == 0 && part->humanize == 0;
    if (!off_after) {
        for (uint8_t i = 0; i < old_n; i++) out_note(e, p, old_ch, old[i], 0, 0);
    }
    uint8_t new_n = 0;
    for (uint8_t i = 0; i < n; i++) {
        if (!contains(st->notes, st->count, notes[i]) && !pending(st, notes[i])) new_n++;
    }
    bool down = new_n > 1 && part->strum_ms && strum_down(part, st);
    uint32_t strum = 0;
    for (uint8_t k = 0; k < n; k++) {
        uint8_t i = strum_index(down, k, n);
        if (!contains(st->notes, st->count, notes[i]) && !pending(st, notes[i])) {
            start_note(e, p, ch, notes[i], vel, offs[i], delay_us + strum, 0);
            strum += (uint32_t)part->strum_ms * 1000u;
        }
    }
    if (off_after) {
        for (uint8_t i = 0; i < old_n; i++) out_note(e, p, old_ch, old[i], 0, 0);
    }
}

/* Play one step at `step_tick`: end the previous notes, start this step's
 * (unless chance skips it: then the step is silent, but the pattern moves on). */
static void play_step(chord_engine_t *e, uint8_t p, uint32_t step_tick)
{
    const chord_part_t *part = &e->cfg->parts[p];
    chord_part_state_t *st = &e->parts[p];
    bool plays = part_plays(e, p);
    uint8_t notes[CHORD_MAX_VOICES];
    int8_t offs[CHORD_MAX_VOICES];
    uint8_t period;
    uint8_t n = step_notes(e, p, st->step, plays, notes, &period, offs);
    uint8_t ch = part_channel(e, part);
    bool tie = is_arp_rhythm(part->rhythm) && part->harmony_mode == CHORD_HARMONY_TIE;

    st->rat_left = 0;
    st->off_pending = false;
    st->step = (uint8_t)((st->step + 1u) % period); /* wrap on the pattern, never mid-way */
    if (!plays || n == 0) {
        all_off(e, p);
        return;
    }
    rand_octave(e, p, notes, n);

    uint32_t rate = rate_ticks(part->rate);
    uint32_t swing = swing_delay_us(e, part->swing, rate, step_tick);
    emit_step_notes(e, p, ch, notes, offs, n, e->harmony.velocity, swing, tie);
    /* never past the next step (the stepper may have resynced) */
    uint32_t len = (uint32_t)(st->steps.next_tick - step_tick);
    uint32_t step_len = len < rate ? len : rate;
    if (tie) {
        if (try_ratchet(e, p, notes, offs, NULL, n, e->harmony.velocity, part->gate, step_len, step_tick, swing,
                        false)) {
            schedule_gate(st, part->gate, st->rat_len, step_tick, step_tick + st->rat_len);
        }
    } else {
        gate_or_ratchet(e, p, notes, offs, n, part->gate, step_len, step_tick, swing);
    }
}

#ifndef MR_NO_PART_PATTERNS
static int16_t member_note(const chord_part_t *part, int16_t note);

/* ---- pattern clock (M13a): the arp moves on the pattern's trigs ------------------ */

static uint8_t pat_length(const chord_part_t *part)
{
    return part->pat_length < 1 ? 1 : part->pat_length > CHORD_PAT_MAX_STEPS ? CHORD_PAT_MAX_STEPS
                                                                              : part->pat_length;
}

/* floor(a / b) for a signed a */
static int64_t floor_div(int64_t a, int64_t b)
{
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

/* Where part p's steps count from: the pass origin, or a Held sequence's chord. */
static uint32_t part_origin(chord_engine_t *e, uint8_t p)
{
    (void)current_pass(e); /* a host loop back before the origin moves it */
    return e->parts[p].own_origin ? e->parts[p].origin : e->pass_origin;
}

const uint8_t chord_pat_reset_bars[CHORD_NUM_PAT_RESETS] = {0, 1, 2, 4, 8, 16};

uint32_t chord_pat_swing(const chord_part_t *part, int64_t k)
{
    if (part->swing <= 50 || !(k & 1)) return 0;
    uint32_t rate = rate_ticks(part->rate);
    return 2u * rate * (uint32_t)((part->swing > 75 ? 75 : part->swing) - 50) / 100u;
}

/* When step k's trig plays, relative to the origin: its step, micro, swing. */
static int64_t trig_rel(const chord_part_t *part, int64_t k, const chord_pat_step_t *s)
{
    int64_t rate = rate_ticks(part->rate);
    return k * rate + (int64_t)s->micro * rate / 128 + (int64_t)chord_pat_swing(part, k);
}

/* Pattern reset (M13d): ticks between restarts, 0 = never. */
static uint32_t reset_ticks(const chord_engine_t *e)
{
    uint8_t r = e->cfg->pat_reset < CHORD_NUM_PAT_RESETS ? e->cfg->pat_reset : 0;
    return (uint32_t)chord_pat_reset_bars[r] * BAR_TICKS;
}

/* `origin` moved on by the whole reset blocks before tick t. */
static uint32_t reset_base(const chord_engine_t *e, uint32_t origin, uint32_t t)
{
    uint32_t r = reset_ticks(e);
    int32_t rel = (int32_t)(t - origin);
    if (r == 0 || rel < 0) return origin;
    return origin + (uint32_t)rel / r * r;
}

/* Where part p's steps count from at tick t: its origin, moved on by whole reset blocks. */
static uint32_t pat_base(chord_engine_t *e, uint8_t p, uint32_t t)
{
    return reset_base(e, part_origin(e, p), t);
}

/* The first trig of part p's pattern at or after `from` (transport ticks): when, which
 * step, which loop of the pattern. Steps count from pat_base; a trig's time is its step
 * + micro + swing (so not always in step order: take the earliest). A reset block only
 * plays the steps that start inside it; then the next block starts at step 1. */
static bool pat_find(chord_engine_t *e, uint8_t p, uint32_t from, uint32_t *at, uint8_t *step, uint32_t *loop)
{
    const chord_part_t *part = &e->cfg->parts[p];
    if (e->patterns == NULL) return false;
    const chord_pattern_t *pat = &e->patterns[p];
    int64_t rate = rate_ticks(part->rate), len = pat_length(part), r = reset_ticks(e);
    uint32_t base = pat_base(e, p, from);
    for (int block = 0; block < 2; block++) {
        int64_t rel = (int32_t)(from - base);
        int64_t k0 = block ? 0 : floor_div(rel, rate) - 1;
        bool found = false;
        int64_t best = 0, best_k = 0;
        for (int64_t k = k0; k <= k0 + len + 2; k++) {
            if (r && k * rate >= r) break; /* that step belongs to the next block */
            const chord_pat_step_t *s = &pat->steps[((k % len) + len) % len];
            if (!(s->flags & CHORD_PAT_TRIG)) continue;
            int64_t t = trig_rel(part, k, s);
            if (t >= rel && (!found || t < best)) {
                found = true;
                best = t;
                best_k = k;
            }
        }
        if (found) {
            *at = base + (uint32_t)(int32_t)best;
            *step = (uint8_t)(((best_k % len) + len) % len);
            *loop = (uint32_t)floor_div(best_k, len);
            return true;
        }
        if (!r) return false;
        base += (uint32_t)r;
    }
    return false;
}

/* Schedule the next trig after the last one played (and not before `from`). */
static void pat_schedule(chord_engine_t *e, uint8_t p, uint32_t from)
{
    chord_part_state_t *st = &e->parts[p];
    const chord_part_t *part = &e->cfg->parts[p];
    if ((int32_t)(st->pat_last + 1u - from) > 0) from = st->pat_last + 1u;
    bool found = pat_find(e, p, from, &st->steps.next_tick, &st->pat_next, &st->pat_loop);
    st->pat_origin = part_origin(e, p);
    if (!found) {
        /* an empty pattern: look again in a loop's time (it may get trigs) */
        st->pat_next = CHORD_PAT_MAX_STEPS;
        st->steps.next_tick = from + rate_ticks(part->rate) * pat_length(part);
    }
}

/* Play the part's next arp note (or Chord strike) now: accent `vel` (100 = as played),
 * gated `gate` ticks (0 = until something else ends it). `legato` (the last trig was
 * TIE): the new notes start before the old ones end, and a note in both just goes on.
 * Returns whether it played (a condition / chance can skip it). */
static bool pattern_trig(chord_engine_t *e, uint8_t p, uint32_t t, uint8_t vel, uint32_t gate, bool legato)
{
    const chord_part_t *part = &e->cfg->parts[p];
    chord_part_state_t *st = &e->parts[p];
    bool plays = part_plays(e, p);
    uint8_t notes[CHORD_MAX_VOICES];
    int8_t offs[CHORD_MAX_VOICES];
    uint8_t period;
    uint8_t n = step_notes(e, p, st->step, plays, notes, &period, offs);
    uint8_t ch = part_channel(e, part);

    st->rat_left = 0;
    st->off_pending = false;
    st->pat_live = false;
    st->step = (uint8_t)((st->step + 1u) % period);
    if (!plays || n == 0) {
        all_off(e, p);
        return false;
    }
    rand_octave(e, p, notes, n);

    uint32_t v = (uint32_t)e->harmony.velocity * (vel ? vel : CHORD_PAT_VEL_DEFAULT) / 100u;
    v = v < 1 ? 1 : v > 127 ? 127 : v;
    emit_step_notes(e, p, ch, notes, offs, n, (uint8_t)v, 0, legato);
    if (try_ratchet(e, p, notes, offs, NULL, n, (uint8_t)v, part->gate, rate_ticks(part->rate), t, 0, false)) {
        schedule_gate(st, part->gate, st->rat_len, t, t + st->rat_len);
    } else if (gate) {
        st->off_pending = true;
        st->off_tick = t + gate;
    }
    return true;
}

/* ---- sequences (M13b): a part plays its pattern's own notes ---------------------- */

/* The root sequences transpose against: the harmony's, else the last one played. */
static bool seq_root(const chord_engine_t *e, uint8_t *root)
{
    if (e->harmony.count) {
        *root = e->harmony.root;
        return true;
    }
    if (e->last.count) {
        *root = e->last.root;
        return true;
    }
    return false;
}

/* End one sequence note now (or forget it if it hasn't sounded yet). */
static void seq_note_off(chord_engine_t *e, uint8_t p, uint8_t note)
{
    chord_part_state_t *st = &e->parts[p];
    for (uint8_t i = 0; i < st->seq_off_count; i++) {
        if (st->seq_off[i].note == note) {
            st->seq_off_count--;
            memmove(&st->seq_off[i], &st->seq_off[i + 1], (size_t)(st->seq_off_count - i) * sizeof st->seq_off[0]);
            break;
        }
    }
    for (uint8_t i = 0; i < st->pend_count; i++) {
        if (st->pend[i].note == note) {
            pend_remove(st, i);
            return;
        }
    }
    for (uint8_t i = 0; i < st->count; i++) {
        if (st->notes[i] == note) {
            st->count--;
            memmove(&st->notes[i], &st->notes[i + 1], (size_t)(st->count - i));
            out_note(e, p, st->channel, note, 0, 0);
            return;
        }
    }
}

static void seq_gate_tick(chord_engine_t *e, uint8_t p, uint32_t now_tick)
{
    chord_part_state_t *st = &e->parts[p];
    for (uint8_t i = 0; i < st->seq_off_count;) {
        if ((int32_t)(now_tick - st->seq_off[i].off_tick) >= 0) {
            seq_note_off(e, p, st->seq_off[i].note); /* removes entry i */
        } else {
            i++;
        }
    }
}

/* Start one sequence note, until `off_tick`: the same pitch restarts, and a full
 * part gives up its oldest note first. */
static void seq_note_on(chord_engine_t *e, uint8_t p, uint8_t ch, uint8_t note, uint8_t vel, uint32_t delay_us,
                        uint32_t off_tick)
{
    chord_part_state_t *st = &e->parts[p];
    if (contains(st->notes, st->count, note) || pending(st, note)) {
        seq_note_off(e, p, note);
    }
    while (st->count + st->pend_count >= CHORD_MAX_VOICES) {
        if (st->seq_off_count) {
            seq_note_off(e, p, st->seq_off[0].note); /* the oldest */
        } else {
            all_off(e, p);
        }
    }
    if (st->count && st->channel != ch) {
        all_off(e, p); /* a channel change: start clean */
    }
    start_note(e, p, ch, note, vel, 0, delay_us, 0);
    if (st->seq_off_count < CHORD_MAX_VOICES) {
        st->seq_off[st->seq_off_count].note = note;
        st->seq_off[st->seq_off_count].off_tick = off_tick;
        st->seq_off_count++;
    }
}

/* A sounding sequence note goes on until `off_tick` instead (a tie into it). */
static bool seq_extend(chord_engine_t *e, uint8_t p, uint8_t note, uint32_t off_tick)
{
    chord_part_state_t *st = &e->parts[p];
    if (!contains(st->notes, st->count, note)) return false;
    for (uint8_t i = 0; i < st->seq_off_count; i++) {
        if (st->seq_off[i].note == note) {
            if ((int32_t)(off_tick - st->seq_off[i].off_tick) > 0) st->seq_off[i].off_tick = off_tick;
            return true;
        }
    }
    return false;
}

/* Sounding sequence note `note` ends at `off_tick` (a ratchet's first hit). */
static void seq_set_off(chord_engine_t *e, uint8_t p, uint8_t note, uint32_t off_tick)
{
    chord_part_state_t *st = &e->parts[p];
    for (uint8_t i = 0; i < st->seq_off_count; i++) {
        if (st->seq_off[i].note == note) st->seq_off[i].off_tick = off_tick;
    }
}

/* Random note on a sequence (M13d): a tone of the current chord, at or below `note`
 * within the octave. */
static int16_t seq_rand_note(chord_engine_t *e, uint8_t p, int16_t note)
{
    const chord_harmony_t *h = e->harmony.count ? &e->harmony : &e->last;
    uint32_t *rng = part_rng(e, p);
    if (h->count == 0 || !roll(rng, e->cfg->parts[p].rand_note)) return note;
    int16_t pc = (int16_t)((h->root + h->intervals[xorshift(rng) % h->count]) % 12u);
    int16_t down = (int16_t)(((note % 12) - pc + 12) % 12);
    return note - down >= 0 ? (int16_t)(note - down) : (int16_t)(note - down + 12);
}

/* A sequence step: its notes, transposed to the harmony, in the part's register.
 * `tie_off` (0 = none): a TIE step's notes last until then (just past the next trig).
 * `legato`: the step before was tied: a note it's still sounding goes on. */
static bool seq_trig(chord_engine_t *e, uint8_t p, uint32_t t, const chord_pat_step_t *s, uint32_t tie_off,
                     bool legato)
{
    const chord_part_t *part = &e->cfg->parts[p];
    const chord_pattern_t *pat = &e->patterns[p];
    if (!part_plays(e, p) || s->count == 0) {
        return false;
    }
    uint8_t root;
    bool have_root = seq_root(e, &root);
    uint32_t rate = rate_ticks(part->rate), loop = rate * pat_length(part);
    uint32_t def_len = rate * (part->gate == 0 ? 1u : part->gate > 100 ? 100u : part->gate) / 100u;
    uint8_t ch = part_channel(e, part);
    uint8_t n = s->count > CHORD_MAX_VOICES ? CHORD_MAX_VOICES : s->count;
    uint8_t notes[CHORD_MAX_VOICES], vels[CHORD_MAX_VOICES], m = 0;
    uint32_t offs[CHORD_MAX_VOICES];
    for (uint8_t k = 0; k < n; k++) {
        const chord_pat_note_t *pn = &s->notes[k];
        int16_t note = pn->note;
        if (have_root && pat->has_ref) {
            note = chord_seq_transpose(part->seq_mode, pn->note, pat->ref_note, pat->ref_key, pat->ref_scale, root,
                                       e->cfg->key, e->cfg->scale);
        }
        if (note < 0) continue;
        note = chord_seq_shift(part->seq_mode, note, part->seq_shift, e->cfg->key, e->cfg->scale);
        if (note >= 0 && part->seq_mode == CHORD_SEQ_CHORD) {
            note = chord_seq_fit(note, e->harmony.count ? &e->harmony : &e->last);
        }
        if (note < 0) continue;
        note = seq_rand_note(e, p, note);
        note = member_note(part, note); /* its octave, folded into its range */
        if (note < 0) continue;
        uint32_t len = pn->len ? pn->len : def_len;
        uint32_t off = t + (len > loop ? loop : len);
        if (tie_off && (int32_t)(tie_off - off) > 0) off = tie_off;
        notes[m] = (uint8_t)note;
        vels[m] = pn->vel ? pn->vel : 100;
        offs[m] = off;
        m++;
    }
    rand_octave(e, p, notes, m);
    for (uint8_t k = 0; k < m; k++) {
        if (legato && seq_extend(e, p, notes[k], offs[k])) continue; /* tied over: goes on */
        seq_note_on(e, p, ch, notes[k], vels[k], (uint32_t)part->strum_ms * 1000u * k, offs[k]);
    }
    if (try_ratchet(e, p, notes, NULL, vels, m, 0, part->gate, rate, t, 0, true)) {
        for (uint8_t k = 0; k < m; k++) seq_set_off(e, p, notes[k], t + hit_len(part->gate, e->parts[p].rat_len));
    }
    return m > 0;
}

/* Play every trig that's due, then schedule the next. */
static void pattern_tick(chord_engine_t *e, uint8_t p, uint32_t now_tick)
{
    const chord_part_t *part = &e->cfg->parts[p];
    chord_part_state_t *st = &e->parts[p];
    uint32_t rate = rate_ticks(part->rate), loop = rate * pat_length(part);
    gate_tick(e, p, now_tick);
    seq_gate_tick(e, p, now_tick);
    ratchet_tick(e, p, now_tick);
    /* far from where we expected (a host jump, a new origin): start looking from now */
    if (st->pat_origin != part_origin(e, p) || (int32_t)(st->pat_last - now_tick) > 0 ||
        (int32_t)(st->steps.next_tick - now_tick) > (int32_t)(loop + rate) ||
        (int32_t)(now_tick - st->steps.next_tick) > (int32_t)rate) {
        st->pat_last = now_tick - 1u;
        pat_schedule(e, p, now_tick);
    }
    for (int guard = 0; guard < 4 && (int32_t)(now_tick - st->steps.next_tick) >= 0; guard++) {
        uint32_t t = st->steps.next_tick;
        const chord_pat_step_t *s = NULL;
        if (e->patterns && st->pat_next < CHORD_PAT_MAX_STEPS) s = &e->patterns[p].steps[st->pat_next];
        if (s && !(s->flags & CHORD_PAT_TRIG)) s = NULL; /* edited away since */
        st->pat_last = t;
        if (s && !step_plays(e, p, s->cond, st->pat_loop)) s = NULL; /* its condition: a rest */
        if (!s && st->tied) {
            st->tied = false;
            if (part->rhythm != CHORD_RHYTHM_SEQ) all_off(e, p); /* a tie into a rest ends there */
        }
        bool tie = s && (s->flags & CHORD_PAT_TIE);
        if (s && part->rhythm == CHORD_RHYTHM_SEQ) {
            uint32_t next = 0, nl;
            uint8_t ns;
            if (tie && !pat_find(e, p, t + 1u, &next, &ns, &nl)) next = t + loop;
            bool played = seq_trig(e, p, t, s, tie ? next + 1u : 0u, st->tied);
            st->tied = played && tie && !st->rat_left;
        } else if (s) {
            bool htie = is_arp_rhythm(part->rhythm) && part->harmony_mode == CHORD_HARMONY_TIE;
            uint32_t gate = s->len ? s->len : rate * (part->gate == 0 ? 1u : part->gate > 100 ? 100u : part->gate) / 100u;
            if ((part->gate >= 100 && !s->len) || tie || htie) gate = 0; /* legato to the next trig */
            bool played = pattern_trig(e, p, t, s->vel, gate > loop ? loop : gate, st->tied || htie);
            st->tied = played && (tie || htie) && !st->rat_left;
        }
        pat_schedule(e, p, t + 1u);
    }
}

static void pattern_start(chord_engine_t *e, uint8_t p)
{
    chord_part_state_t *st = &e->parts[p];
    uint32_t now_tick = transport_ticks(e->tr, e->now_us);
    st->step = 0;
    st->rand_prev_count = 0;
    st->steps.running = true;
    st->pat_last = now_tick - 1u;
    pat_schedule(e, p, now_tick);
    pattern_tick(e, p, now_tick); /* a trig on the first key plays right away */
}
#endif /* MR_NO_PART_PATTERNS */

static void arp_start(chord_engine_t *e, uint8_t p)
{
    chord_part_state_t *st = &e->parts[p];
    uint32_t now_tick = transport_ticks(e->tr, e->now_us);
#ifndef MR_NO_PART_PATTERNS
    if (st->mode == MODE_PATTERN) {
        pattern_start(e, p);
        return;
    }
#endif
    st->step = 0;
    st->rand_prev_count = 0;
    stepper_start(e, &st->steps, rate_ticks(e->cfg->parts[p].rate), now_tick);
    play_step(e, p, now_tick);
}

static void echo_drop(chord_engine_t *e, uint8_t follower);

/* Silence a part and stop anything it was stepping or strumming (its echo queue stays). */
static void part_halt(chord_engine_t *e, uint8_t p)
{
    chord_part_state_t *st = &e->parts[p];
    all_off(e, p);
    st->steps.running = false;
    st->off_pending = false;
    st->rat_left = 0;
    st->hold_skip = false;
#ifndef MR_NO_PART_PATTERNS
    st->pat_live = false;
#endif
    st->rand_prev_count = 0;
}

/* ... and what it was echoing. */
static void part_stop(chord_engine_t *e, uint8_t p)
{
    echo_drop(e, p);
    part_halt(e, p);
}

static void arp_tick(chord_engine_t *e, uint8_t p)
{
    const chord_part_t *part = &e->cfg->parts[p];
    chord_part_state_t *st = &e->parts[p];
    uint32_t now_tick = transport_ticks(e->tr, e->now_us);

#ifndef MR_NO_PART_PATTERNS
    if (st->mode == MODE_PATTERN) {
        pattern_tick(e, p, now_tick);
        return;
    }
#endif
    gate_tick(e, p, now_tick);
    ratchet_tick(e, p, now_tick);
    uint32_t step_tick;
    if (stepper_due(e, &st->steps, rate_ticks(part->rate), now_tick, &step_tick)) {
        play_step(e, p, step_tick);
    }
}

/* ---- ensemble (M5): one pattern dealt out to the member parts --------------------- */

static uint8_t ensemble_members(const chord_engine_t *e, uint8_t members[CHORD_MAX_PARTS])
{
    uint8_t n = 0;
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        if (((e->part_mask >> p) & 1u) && e->cfg->parts[p].rhythm == CHORD_RHYTHM_ENSEMBLE) {
            members[n++] = p;
        }
    }
    return n;
}

/* A note in a member's register: its octave shift, folded into its range. */
static int16_t member_note(const chord_part_t *part, int16_t note)
{
    note = (int16_t)(note + 12 * part->octave);
    if (note < 0 || note > MIDI_NOTE_COUNT - 1) {
        return -1;
    }
    int16_t lo = part->low < part->high ? part->low : part->high;
    int16_t hi = part->low < part->high ? part->high : part->low;
    while (note < lo) note = (int16_t)(note + 12);
    while (note > hi) note = (int16_t)(note - 12);
    return note < lo || note > MIDI_NOTE_COUNT - 1 ? -1 : note;
}

#ifndef MR_NO_PART_PATTERNS
/* Has member p's own pattern a trig (that plays) in the step at `tick`? Its accent. */
static bool member_trig(chord_engine_t *e, uint8_t p, uint32_t tick, uint8_t *accent)
{
    const chord_part_t *part = &e->cfg->parts[p];
    int64_t rate = rate_ticks(part->rate), len = pat_length(part);
    int64_t k = floor_div((int32_t)(tick - pat_base(e, p, tick)), rate);
    const chord_pat_step_t *s = &e->patterns[p].steps[((k % len) + len) % len];
    if (!(s->flags & CHORD_PAT_TRIG) || !step_plays(e, p, s->cond, (uint32_t)floor_div(k, len))) return false;
    *accent = s->vel ? s->vel : CHORD_PAT_VEL_DEFAULT;
    return true;
}
#endif

static void ens_play_step(chord_engine_t *e, uint32_t step_tick)
{
    const chord_ensemble_t *ens = &e->cfg->ensemble;
    const chord_harmony_t *h = &e->harmony;
    uint8_t members[CHORD_MAX_PARTS];
    uint8_t n = ensemble_members(e, members);
    if (n == 0 || h->count == 0) {
        return;
    }
    /* Members on the pattern clock (M13d) only join the deal on steps where their own
     * pattern has a trig (that plays: its condition), with the trig's accent. */
    uint8_t accent[CHORD_MAX_PARTS];
    uint8_t open = 0;
    for (uint8_t i = 0; i < n; i++) {
        uint8_t a = CHORD_PAT_VEL_DEFAULT;
#ifndef MR_NO_PART_PATTERNS
        if (e->cfg->parts[members[i]].clock == CHORD_CLOCK_PATTERN && e->patterns &&
            !member_trig(e, members[i], step_tick, &a)) {
            continue;
        }
#endif
        accent[open] = a;
        members[open++] = members[i];
    }
    n = open;

    uint8_t tones = h->count < CHORD_MAX_VOICES ? h->count : CHORD_MAX_VOICES;
    uint8_t tone;
    int16_t base;
    chord_mask_t chosen = 0; /* bit i = members[i] */

    if (ens->deal == CHORD_DEAL_STEPS) {
        /* Explicit list: this step names the member and the chord tone. */
        uint8_t len = ens->length < 1 ? 1 : ens->length > CHORD_MAX_STEPS ? CHORD_MAX_STEPS : ens->length;
        const chord_step_t *step = &ens->steps[e->ens_step % len];
        e->ens_step = (uint8_t)((e->ens_step + 1u) % len);
        tone = (uint8_t)(step->tone % 4u);
        if (tone >= tones || step->port == CHORD_STEP_REST) {
            return; /* a rest (or a 7th the chord doesn't have): the others ring on */
        }
        base = (int16_t)(h->root + h->intervals[tone] + 12 * (step->tone / 4u));
        for (uint8_t i = 0; i < n; i++) {
            if (step->port == CHORD_STEP_ALL || step->port == members[i]) chosen |= (chord_mask_t)(1u << i);
        }
        if (!chosen) {
            return; /* names a port that isn't an ensemble member: a rest */
        }
    } else {
        /* The pattern's note: chord tone `tone`, `idx / tones` octaves up */
        uint8_t len = (uint8_t)(tones * clamp_span(ens->span));
        uint8_t period;
        uint8_t idx = pattern_index(ens->pattern, e->ens_step, len, &e->rng, &period);
        e->ens_step = (uint8_t)((e->ens_step + 1u) % period);
        tone = (uint8_t)(idx % tones);
        base = (int16_t)(h->root + h->intervals[tone] + 12 * (idx / tones));
    }

    if (n == 0) {
        return; /* every member's pattern rests here: the pattern moved on, nobody plays */
    }

    /* Who plays it */
    uint8_t density = ens->density < 1 ? 1 : ens->density > n ? n : ens->density;
    if (ens->deal == CHORD_DEAL_STEPS) {
        /* chosen above */
    } else if (ens->deal == CHORD_DEAL_BY_PART) {
        for (uint8_t i = 0; i < n; i++) {
            if ((e->cfg->parts[members[i]].tones >> tone) & 1u) chosen |= (chord_mask_t)(1u << i);
        }
    } else if (ens->deal == CHORD_DEAL_RANDOM) {
        while (density > 0) {
            uint8_t i = (uint8_t)(xorshift(&e->rng) % n);
            if (!((chosen >> i) & 1u)) {
                chosen |= (chord_mask_t)(1u << i);
                density--;
            }
        }
    } else {
        uint8_t first;
        if (ens->deal == CHORD_DEAL_PING_PONG && n > 1) {
            uint8_t pp = (uint8_t)(2u * (n - 1u));
            uint8_t pos = (uint8_t)(e->ens_deal % pp);
            first = pos < n ? pos : (uint8_t)(pp - pos);
            e->ens_deal = (uint8_t)((e->ens_deal + 1u) % pp);
        } else {
            first = (uint8_t)(e->ens_deal % n);
            e->ens_deal = (uint8_t)((e->ens_deal + 1u) % n);
        }
        for (uint8_t k = 0; k < density; k++) chosen |= (chord_mask_t)(1u << ((first + k) % n));
    }

    uint32_t rate = rate_ticks(ens->rate);
    uint32_t swing = swing_delay_us(e, ens->swing, rate, step_tick);
    for (uint8_t i = 0; i < n; i++) {
        if (!((chosen >> i) & 1u)) {
            continue; /* the others keep sounding until their gate ends */
        }
        uint8_t p = members[i];
        const chord_part_t *part = &e->cfg->parts[p];
        if (!part_plays(e, p)) {
            continue; /* chance: this member sits the step out (its last note rings on) */
        }
        all_off(e, p);
        uint32_t *rng = part_rng(e, p);
        int16_t b = base;
        if (tones > 1 && roll(rng, part->rand_note)) {
            b = (int16_t)(b - h->intervals[tone] + h->intervals[xorshift(rng) % tones]);
        }
        int16_t note = member_note(part, b);
        uint8_t played[1] = {0};
        const int8_t offs[1] = {0};
        uint8_t count = 0;
        if (note >= 0) {
            played[0] = (uint8_t)note;
            count = 1;
            rand_octave(e, p, played, 1);
            uint32_t v = (uint32_t)h->velocity * accent[i] / 100u;
            start_note(e, p, part_channel(e, part), played[0], (uint8_t)(v < 1 ? 1 : v > 127 ? 127 : v), 0, swing, 0);
        }
        uint32_t len = (uint32_t)(e->ens.next_tick - step_tick);
        gate_or_ratchet(e, p, played, offs, count, ens->gate, len < rate ? len : rate, step_tick, swing);
    }
}

static void ens_tick(chord_engine_t *e)
{
    uint32_t now_tick = transport_ticks(e->tr, e->now_us);
    uint32_t step_tick;
    if (stepper_due(e, &e->ens, rate_ticks(e->cfg->ensemble.rate), now_tick, &step_tick)) {
        ens_play_step(e, step_tick);
    }
}

/* ---- echo (M5): a part replays another part's notes, later and shifted ---------- */

/* A leader's note as follower `part` plays it: shifted, in its register. -1 = doesn't fit. */
static int16_t echo_note(const chord_part_t *part, uint8_t note)
{
    return member_note(part, (int16_t)(note + part->transpose));
}

static void echo_remove(chord_engine_t *e, uint8_t i)
{
    e->echo_count--;
    memmove(&e->echo[i], &e->echo[i + 1], (size_t)(e->echo_count - i) * sizeof e->echo[0]);
}

static void echo_drop(chord_engine_t *e, uint8_t follower)
{
    for (uint8_t i = e->echo_count; i-- > 0;) {
        if (e->echo[i].part == follower) echo_remove(e, i);
    }
}

/* Replay one queued event on follower f (only notes it can track). */
static void echo_apply(chord_engine_t *e, uint8_t f, uint8_t note, uint8_t vel, uint8_t depth)
{
    const chord_part_t *part = &e->cfg->parts[f];
    chord_part_state_t *st = &e->parts[f];
    int16_t n = echo_note(part, note);
    if (n < 0) {
        return;
    }
    if (vel) {
        if (!part_plays(e, f)) {
            return; /* chance: this echo is skipped (its note-off will find nothing) */
        }
        /* Decay: each echo plays at `level` % of what it replays (so chains fade).
         * Two leader notes folding onto one are kept once (start_note dedups). */
        uint32_t lv = (uint32_t)vel * (part->level == 0 ? 1u : part->level > 100 ? 100u : part->level) / 100u;
        start_note(e, f, part_channel(e, part), (uint8_t)n, (uint8_t)(lv < 1u ? 1u : lv), 0, 0, depth);
    } else {
        for (uint8_t i = 0; i < st->pend_count; i++) {
            if (st->pend[i].note == (uint8_t)n) {
                pend_remove(st, i); /* never sounded: nothing to turn off */
                return;
            }
        }
        for (uint8_t i = 0; i < st->count; i++) {
            if (st->notes[i] == (uint8_t)n) {
                st->notes[i] = st->notes[--st->count];
                out_note(e, f, st->channel, (uint8_t)n, 0, depth);
                return;
            }
        }
    }
}

/* Leader `leader` just played `note`: queue it for every part that echoes it. */
static void echo_record(chord_engine_t *e, uint8_t leader, uint8_t note, uint8_t vel, uint8_t depth)
{
    if (e->tr == NULL || depth >= CHORD_MAX_PARTS) {
        return; /* echoes of echoes around a ring of parts die out */
    }
    for (uint8_t f = 0; f < CHORD_MAX_PARTS; f++) {
        const chord_part_t *part = &e->cfg->parts[f];
        if (f == leader || !((e->part_mask >> f) & 1u) || part->rhythm != CHORD_RHYTHM_ECHO ||
            part->follow != leader) {
            continue;
        }
        uint8_t d = part->delay < CHORD_NUM_DELAYS ? part->delay : CHORD_DELAY_DEFAULT;
        /* Exactly `delay` after the leader's note (not rounded to a tick). */
        uint32_t due = e->now_us + transport_duration_us(e->tr, chord_delay_ticks[d]);
        if (e->echo_count < CHORD_ECHO_QUEUE) {
            e->echo[e->echo_count++].due_us = due;
            e->echo[e->echo_count - 1].part = f;
            e->echo[e->echo_count - 1].note = note;
            e->echo[e->echo_count - 1].vel = vel;
            e->echo[e->echo_count - 1].depth = (uint8_t)(depth + 1u);
            continue;
        }
        /* Queue full. A note-on is simply lost. A note-off must not be: cancel its
         * queued note-on if there is one, else end the echoed note right now. */
        if (vel == 0) {
            bool cancelled = false;
            for (uint8_t i = e->echo_count; i-- > 0;) {
                if (e->echo[i].part == f && e->echo[i].note == note && e->echo[i].vel) {
                    echo_remove(e, i);
                    cancelled = true;
                    break;
                }
            }
            if (!cancelled) {
                echo_apply(e, f, note, 0, (uint8_t)(depth + 1u));
            }
        }
    }
}

/* Replay everything that's due, in the order it was played. */
static void echo_tick(chord_engine_t *e)
{
    for (uint8_t i = 0; i < e->echo_count;) {
        if ((int32_t)(e->now_us - e->echo[i].due_us) < 0) {
            i++;
            continue;
        }
        uint8_t f = e->echo[i].part, note = e->echo[i].note, vel = e->echo[i].vel, depth = e->echo[i].depth;
        echo_remove(e, i);
        if (e->parts[f].mode == MODE_ECHO) {
            echo_apply(e, f, note, vel, depth); /* may queue more (chains): they're due later */
        }
    }
}

/* ---- rendering: bring each part (and the ensemble) in line with the harmony ------ */

static uint8_t mode_of(const chord_engine_t *e, const chord_part_t *part)
{
    if (e->tr == NULL || part->rhythm == CHORD_RHYTHM_HOLD || part->rhythm >= CHORD_NUM_RHYTHMS) {
        return MODE_HOLD;
    }
    if (part->rhythm == CHORD_RHYTHM_ENSEMBLE) return MODE_ENSEMBLE;
    if (part->rhythm == CHORD_RHYTHM_ECHO) return MODE_ECHO;
#ifndef MR_NO_PART_PATTERNS
    if (part->rhythm == CHORD_RHYTHM_SEQ) return MODE_PATTERN; /* always on its pattern */
    return part->clock == CHORD_CLOCK_PATTERN && e->patterns ? MODE_PATTERN : MODE_STEPS;
#else
    if (part->rhythm == CHORD_RHYTHM_SEQ) return MODE_HOLD;
    return MODE_STEPS;
#endif
}

static void render_part(chord_engine_t *e, uint8_t p)
{
    chord_part_state_t *st = &e->parts[p];
    uint8_t mode = mode_of(e, &e->cfg->parts[p]);

    if (mode != st->mode) {
        /* e.g. Hold -> Arp: held notes off; Arp -> Ensemble: arp stops. Becoming an echo keeps
         * its queue: leaders queue by the config's rhythm, so an earlier part in this very pass
         * may already have queued this chord's echo (the first chord after new settings). */
        if (mode != MODE_ECHO) echo_drop(e, p);
        part_halt(e, p);
        st->mode = mode;
    }
#ifndef MR_NO_PART_PATTERNS
    const chord_part_t *part = &e->cfg->parts[p];
    bool seq = part->rhythm == CHORD_RHYTHM_SEQ;
    bool held = seq && part->seq_gate == CHORD_SEQ_HELD;
    /* A Free sequence plays on with the transport rolling, keys or not. */
    bool sounding = e->harmony.count > 0 || (seq && !held && e->tr && e->tr->playing);
#else
    bool sounding = e->harmony.count > 0;
#endif
    if (mode == MODE_HOLD) {
        render_hold(e, p);
    } else if (mode == MODE_ECHO) {
        /* driven by its leader's notes; keeps its tail after the keys are released */
    } else if (!sounding) {
        part_stop(e, p);
#ifndef MR_NO_PART_PATTERNS
        st->own_origin = false;
    } else if (held && e->new_chord) {
        /* Held: every new chord starts the sequence again, from its first step */
        all_off(e, p);
        st->own_origin = true;
        st->origin = transport_ticks(e->tr, e->now_us);
        st->steps.running = false;
        arp_start(e, p);
#endif
    } else if ((mode == MODE_STEPS || mode == MODE_PATTERN) && !st->steps.running) {
        arp_start(e, p);
#ifndef MR_NO_PART_PATTERNS
    } else if (mode == MODE_PATTERN) {
        pat_schedule(e, p, transport_ticks(e->tr, e->now_us)); /* length / rate may have changed */
#endif
    }
    /* else: running steps / the ensemble pick the new harmony up at their next step */
}

static void render_all(chord_engine_t *e)
{
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        if ((e->part_mask >> p) & 1u) {
            render_part(e, p);
        }
    }
    uint8_t members[CHORD_MAX_PARTS];
    if (e->harmony.count == 0 || e->tr == NULL || ensemble_members(e, members) == 0) {
        e->ens.running = false;
    } else if (!e->ens.running) {
        uint32_t now_tick = transport_ticks(e->tr, e->now_us);
        e->ens_step = 0;
        e->ens_deal = 0;
        stepper_start(e, &e->ens, rate_ticks(e->cfg->ensemble.rate), now_tick);
        ens_play_step(e, now_tick);
    }
}

/* ---- detection ------------------------------------------------------------ */

/* Casio: the key count picks a shape, the lowest key is the root. */
static void detect_casio(const chord_engine_t *e, chord_harmony_t *h)
{
    uint8_t idx = e->held_count > CHORD_NUM_SHAPES ? CHORD_NUM_SHAPES - 1 : e->held_count - 1;
    const chord_shape_t *shape = &e->cfg->shapes[idx];
    h->root = held_lowest(e);
    h->count = shape->count < CHORD_MAX_VOICES ? shape->count : CHORD_MAX_VOICES;
    memcpy(h->intervals, shape->intervals, h->count);
}

/* Fingered: chord templates, intervals in part-tone order (R, 3rd slot, 5th slot,
 * 7th slot). Order matters for ties: simpler chords first. */
static const chord_shape_t k_fingered[] = {
    {3, {0, 4, 7, 0}},  {3, {0, 3, 7, 0}},  {3, {0, 3, 6, 0}},  {3, {0, 4, 8, 0}},  /* maj min dim aug */
    {3, {0, 5, 7, 0}},  {3, {0, 2, 7, 0}},                                          /* sus4 sus2       */
    {4, {0, 4, 7, 10}}, {4, {0, 4, 7, 11}}, {4, {0, 3, 7, 10}}, {4, {0, 3, 6, 10}}, /* 7 maj7 m7 m7b5  */
    {4, {0, 3, 6, 9}},  {4, {0, 4, 7, 9}},  {4, {0, 3, 7, 9}},  {4, {0, 3, 7, 11}}, /* dim7 6 m6 mMaj7 */
    {4, {0, 5, 7, 10}},                                                             /* 7sus4           */
};
#define NUM_FINGERED (sizeof k_fingered / sizeof k_fingered[0])

static uint16_t pitch_classes(const chord_engine_t *e)
{
    uint16_t pcs = 0;
    for (uint8_t n = 0; n < MIDI_NOTE_COUNT; n++) {
        if (held_test(e, n)) pcs |= (uint16_t)(1u << (n % 12u));
    }
    return pcs;
}

static uint8_t popcount12(uint16_t x)
{
    uint8_t c = 0;
    for (; x; x &= (uint16_t)(x - 1u)) c++;
    return c;
}

/* Recognise the chord: every held pitch class must belong to the template (at
 * some root among the held notes); the fewest missing template notes wins,
 * then a root that's the bass note, then the simpler template. Returns false
 * (fall back to Casio) for 1-2 pitch classes or an unrecognised cluster. */
static bool detect_fingered(const chord_engine_t *e, chord_harmony_t *h)
{
    uint16_t pcs = pitch_classes(e);
    if (popcount12(pcs) < 3) {
        return false;
    }
    uint8_t bass = held_lowest(e);
    int best_score = 1000;
    uint8_t best_root = 0, best_t = 0;
    for (uint8_t r = 0; r < 12; r++) {
        if (!((pcs >> r) & 1u)) continue;
        uint16_t rel = (uint16_t)(((pcs >> r) | (pcs << (12u - r))) & 0x0FFFu); /* rotate: r -> 0 */
        for (uint8_t t = 0; t < NUM_FINGERED; t++) {
            uint16_t tpl = 0;
            for (uint8_t i = 0; i < k_fingered[t].count; i++) tpl |= (uint16_t)(1u << k_fingered[t].intervals[i]);
            if (rel & (uint16_t)~tpl) continue; /* a held note the chord doesn't have */
            int missing = popcount12((uint16_t)(tpl & (uint16_t)~rel));
            if (!(rel & (1u << k_fingered[t].intervals[1])) && k_fingered[t].intervals[1] != 0) {
                missing += 2; /* no 3rd (or sus note): it's barely this chord */
            }
            int score = missing * 4 + (r == bass % 12u ? 0 : 2) + (t > 5 ? 1 : 0);
            if (score < best_score) {
                best_score = score;
                best_root = r;
                best_t = t;
            }
        }
    }
    if (best_score >= 1000) {
        return false;
    }
    /* The root at or below the bass note, so the chord stays where the hands are. */
    h->root = (uint8_t)(bass - (uint8_t)((bass % 12u + 12u - best_root) % 12u));
    h->count = k_fingered[best_t].count;
    memcpy(h->intervals, k_fingered[best_t].intervals, h->count);
    return true;
}

/* Diatonic: the lowest key picks a scale degree (snapping down to the scale);
 * 1 key = the degree's triad, 2+ keys = its 7th chord. */
static const uint8_t k_scales[CHORD_NUM_SCALES][7] = {
    {0, 2, 4, 5, 7, 9, 11}, /* major          */
    {0, 2, 3, 5, 7, 8, 10}, /* natural minor  */
    {0, 2, 3, 5, 7, 9, 10}, /* dorian         */
    {0, 2, 4, 5, 7, 9, 10}, /* mixolydian     */
    {0, 2, 3, 5, 7, 8, 11}, /* harmonic minor */
};

/* Diatonic reach: how far the inversion shifts. Count the chord tones strictly
 * between the root and the reach key, plus one for the next tone at or past it:
 * C triad, reach D or E -> +1, F or G -> +2, A..C' -> +3 (an octave up), on and
 * on. Below the root the same counting goes down and the shift is negative. */
static int8_t reach_shift(const chord_harmony_t *h, uint8_t reach_key)
{
    uint16_t pcs = 0;
    for (uint8_t k = 0; k < h->count; k++) pcs |= (uint16_t)(1u << (h->intervals[k] % 12u));
    int dist = (int)reach_key - (int)h->root;
    int down = dist < 0;
    if (down) dist = -dist;
    if (dist == 0) return 0;
    int n = 1;
    for (int s = 1; s < dist; s++) {
        int pc = down ? (12 - s % 12) % 12 : s % 12;
        if ((pcs >> pc) & 1u) n++;
    }
    return (int8_t)(down ? -n : n);
}

static void detect_diatonic(chord_engine_t *e, chord_harmony_t *h)
{
    const uint8_t *sc = k_scales[e->cfg->scale < CHORD_NUM_SCALES ? e->cfg->scale : 0];
    bool reach = e->cfg->reach == CHORD_REACH_INVERSION;
    uint8_t low = held_lowest(e);
    if (reach) {
        /* The root is the key that was down first: a key held alone keeps the job
         * while others come and go; keys pressed together give it to the lowest. */
        if (e->reach_root == 0xFF || !held_test(e, e->reach_root)) {
            e->reach_root = low;
        }
        low = e->reach_root;
    }
    uint8_t rel = (uint8_t)((low % 12u + 12u - e->cfg->key % 12u) % 12u);
    uint8_t d = 0;
    for (uint8_t i = 0; i < 7; i++) {
        if (sc[i] <= rel) d = i; /* snap down to the scale */
    }
    h->root = (uint8_t)(low - (rel - sc[d]));
    h->count = e->held_count >= (reach ? 3 : 2) ? 4 : 3;
    for (uint8_t k = 0; k < h->count; k++) {
        uint8_t deg = (uint8_t)(d + 2u * k);
        h->intervals[k] = (uint8_t)(sc[deg % 7u] + 12u * (deg / 7u) - sc[d]);
    }
    if (reach && e->held_count >= 2) {
        /* The reach key: the held key farthest from the root (above wins a tie) */
        uint8_t best = low;
        int best_dist = 0;
        for (uint16_t n = 0; n < MIDI_NOTE_COUNT; n++) {
            if (n == low || !held_test(e, (uint8_t)n)) continue;
            int dist = n > low ? n - low : low - n;
            if (dist > best_dist || (dist == best_dist && n > low)) {
                best = (uint8_t)n;
                best_dist = dist;
            }
        }
        h->inversion = reach_shift(h, best);
    }
}

/* Chord memory: 2+ keys = capture that chord (the lowest 4 notes, relative to the
 * lowest) and play it; 1 key = the captured chord on that key (major if none yet). */
static void detect_memory(chord_engine_t *e, chord_harmony_t *h)
{
    h->root = held_lowest(e);
    if (e->held_count >= 2) {
        uint8_t n = 0;
        for (uint16_t k = h->root; k < MIDI_NOTE_COUNT && n < CHORD_MAX_VOICES; k++) {
            if (held_test(e, (uint8_t)k)) e->memory.intervals[n++] = (uint8_t)(k - h->root);
        }
        e->memory.count = n;
    }
    if (e->memory.count == 0) {
        detect_casio(e, h); /* nothing captured yet: one key plays major, as in Casio */
        return;
    }
    h->count = e->memory.count;
    memcpy(h->intervals, e->memory.intervals, h->count);
}

/* The held keys have settled (or all been released): work out the harmony. */
static void detect(chord_engine_t *e)
{
    chord_harmony_t *h = &e->harmony;
    bool from_silence = h->count == 0;
    bool was_pending = e->pending;
    e->pending = false;
    if (e->hold || e->song_active) {
        return; /* recording or song engine owns the harmony */
    }
    h->count = 0;
    h->inversion = 0;
    if (e->held_count == 0) {
        e->reach_root = 0xFF; /* a new gesture picks a new root */
    } else {
        if (e->cfg->mode == CHORD_MODE_DIATONIC) {
            detect_diatonic(e, h);
        } else if (e->cfg->mode == CHORD_MODE_MEMORY) {
            detect_memory(e, h);
        } else if (e->cfg->mode != CHORD_MODE_FINGERED || !detect_fingered(e, h)) {
            detect_casio(e, h);
        }
        h->velocity = e->velocity;
        h->channel = e->in_ch;
        if (from_silence && e->tr && !e->tr->playing && !e->phase_lock) {
            restart_passes(e, transport_ticks(e->tr, e->now_us)); /* stopped: passes from this key */
        }
    }
    if (h->count) e->last = *h;
    e->harmony_at_us = (was_pending && h->count) ? e->gesture_us : e->now_us;
    e->harmony_rev++;
    e->new_chord = true;
    render_all(e);
    e->new_chord = false;
}

/* ---- public API ---------------------------------------------------------- */

bool chord_handle(chord_engine_t *e, const midi_msg_t *msg, uint32_t now_us)
{
    e->now_us = now_us;
    if (!midi_is_channel_msg(msg->status)) {
        return false;
    }
    uint8_t ch = midi_channel(msg->status);
    if (e->cfg->in_channel != CHORD_CHANNEL_OMNI && ch != e->cfg->in_channel) {
        return false;
    }

    if (midi_type(msg->status) == MIDI_CONTROL_CHANGE &&
        (msg->data1 == MIDI_CC_ALL_NOTES_OFF || msg->data1 == MIDI_CC_ALL_SOUND_OFF)) {
        chord_panic(e);
        return false; /* still forward it downstream */
    }

    uint8_t note = msg->data1 & 0x7Fu;

    if (midi_is_note_on(msg)) {
        if (down_test(e, note)) {
            return true; /* duplicate note-on: swallow */
        }
        if (e->cfg->latch && e->down_count == 0 && e->held_count > 0) {
            /* Latched chord: the first key of a new gesture replaces it. */
            memset(e->held, 0, sizeof e->held);
            e->held_count = 0;
            e->order_count = 0;
            e->reach_root = 0xFF;
        }
        down_set(e, note);
        e->down_count++;
        if (held_test(e, note)) {
            return true; /* (latch) already part of this chord */
        }
        if (e->held_count == 0) {
            e->velocity = msg->data2;
            e->in_ch = ch;
        }
        held_set(e, note);
        e->held_count++;
        if (e->order_count < sizeof e->order) e->order[e->order_count++] = note;
    } else if (midi_is_note_off(msg)) {
        if (!down_test(e, note)) {
            return false; /* not ours (e.g. key held before boot): pass it on */
        }
        down_clear(e, note);
        e->down_count--;
        if (e->cfg->latch) {
            return true; /* latch: releasing changes nothing; the next press replaces */
        }
        held_clear(e, note);
        e->held_count--;
        order_remove(e, note);
        if (e->held_count == 0) {
            detect(e); /* releasing everything should be instant */
            return true;
        }
    } else {
        return false;
    }

    if (!e->pending) e->gesture_us = now_us;
    e->pending = true;
    e->changed_at = now_us;
    if (e->cfg->settle_ms == 0) {
        detect(e);
    }
    return true;
}

/* Latch was switched off: the chord goes back to the keys physically down. */
static void unlatch(chord_engine_t *e)
{
    memcpy(e->held, e->down, sizeof e->held);
    e->held_count = e->down_count;
    for (uint8_t i = e->order_count; i-- > 0;) {
        if (!down_test(e, e->order[i])) order_remove(e, e->order[i]);
    }
    detect(e);
}

void chord_tick(chord_engine_t *e, uint32_t now_us)
{
    e->now_us = now_us;
    if (e->nudge_count) {
        nudge_run(e, false);
    }
    if (!e->cfg->latch && !e->hold && !e->song_active && e->held_count != e->down_count) {
        unlatch(e);
    }
    if (e->pending && !e->song_active && (uint32_t)(now_us - e->changed_at) >= (uint32_t)e->cfg->settle_ms * 1000u) {
        detect(e);
    }
    if (e->tr == NULL) {
        return;
    }
    uint32_t now_tick = transport_ticks(e->tr, e->now_us);
    bool edge = e->tr->playing != e->was_playing;
    if (e->tr->playing && !e->was_playing) {
        restart_passes(e, now_tick - now_tick % BAR_TICKS); /* Start: pass 0 is this bar */
    }
    e->was_playing = e->tr->playing;
    if (edge) {
        if (!e->tr->playing && e->cfg->latch && !e->hold && !e->song_active && e->held_count != e->down_count) {
            unlatch(e); /* transport stopped: release held chord (HOLD stays armed) */
        } else {
            render_all(e); /* Free sequences start / stop with the transport */
        }
    }
    if (e->echo_count) {
        echo_tick(e);
    }
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        if (!((e->part_mask >> p) & 1u)) {
            continue;
        }
        if (e->parts[p].pend_count) {
            pend_tick(e, p);
        }
        if (e->parts[p].steps.running) {
            arp_tick(e, p);
        } else if (e->parts[p].mode == MODE_ENSEMBLE) {
            gate_tick(e, p, now_tick);
            ratchet_tick(e, p, now_tick);
        }
    }
    if (e->ens.running) {
        ens_tick(e);
    }
}

static void earliest(bool *have, uint32_t *best, uint32_t now, uint32_t t)
{
    if (!*have || (int32_t)(t - now) < (int32_t)(*best - now)) {
        *best = t;
        *have = true;
    }
}

bool chord_next_due(const chord_engine_t *e, uint32_t *due_us)
{
    bool have = false;
    uint32_t best = 0;
    uint32_t now = e->now_us;
    if (e->pending) {
        earliest(&have, &best, now, e->changed_at + (uint32_t)e->cfg->settle_ms * 1000u);
    }
    for (uint8_t i = 0; i < e->nudge_count; i++) {
        earliest(&have, &best, now, e->nudge[i].due_us);
    }
    if (e->tr == NULL) {
        if (have) *due_us = best;
        return have;
    }
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        const chord_part_state_t *st = &e->parts[p];
        if (!((e->part_mask >> p) & 1u)) {
            continue;
        }
        if (st->steps.running) {
            earliest(&have, &best, now, transport_time_of(e->tr, st->steps.next_tick));
        }
        if (st->off_pending) {
            earliest(&have, &best, now, transport_time_of(e->tr, st->off_tick));
        }
        if (st->rat_left) {
            earliest(&have, &best, now, transport_time_of(e->tr, st->rat_tick));
        }
#ifndef MR_NO_PART_PATTERNS
        for (uint8_t i = 0; i < st->seq_off_count; i++) {
            earliest(&have, &best, now, transport_time_of(e->tr, st->seq_off[i].off_tick));
        }
#endif
        for (uint8_t i = 0; i < st->pend_count; i++) {
            earliest(&have, &best, now, st->pend[i].due_us);
        }
    }
    if (e->ens.running) {
        earliest(&have, &best, now, transport_time_of(e->tr, e->ens.next_tick));
    }
    for (uint8_t i = 0; i < e->echo_count; i++) {
        earliest(&have, &best, now, e->echo[i].due_us);
    }
    if (have) {
        *due_us = best;
    }
    return have;
}

void chord_refresh(chord_engine_t *e, uint32_t now_us)
{
    e->now_us = now_us;
    render_all(e);
}

void chord_panic(chord_engine_t *e)
{
    e->hold = false;
    e->song_active = false;
    memset(e->held, 0, sizeof e->held);
    e->held_count = 0;
    memset(e->down, 0, sizeof e->down);
    e->down_count = 0;
    e->order_count = 0;
    detect(e);
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        if (((e->part_mask >> p) & 1u) && e->parts[p].mode == MODE_ECHO) {
            all_off(e, p);
        }
    }
    e->echo_count = 0; /* last: silencing the leaders queued offs for their echoes */
    nudge_run(e, true); /* nudged notes (and their offs) go now: nothing hangs */
}

const chord_shape_t *chord_memory(const chord_engine_t *e)
{
    return &e->memory;
}

void chord_set_memory(chord_engine_t *e, const chord_shape_t *shape)
{
    e->memory = *shape;
    if (e->memory.count > CHORD_MAX_VOICES) e->memory.count = CHORD_MAX_VOICES;
}

/* ---- Song Engine direct harmony injection + chord snapshot helpers (plan/05) ---- */

void chord_set_song_harmony(chord_engine_t *e, const chord_harmony_t *h, uint32_t now_us)
{
    e->now_us = now_us;
    e->pending = false;
    e->song_active = true;
    bool from_silence = e->harmony.count == 0;
    if (h && h->count > 0) {
        e->harmony = *h;
        if (e->harmony.count > CHORD_MAX_VOICES) e->harmony.count = CHORD_MAX_VOICES;
        e->last = e->harmony;
        /* Populate press order ascending so CHORD_RHYTHM_PLAYED works on song chords. */
        e->order_count = 0;
        for (uint8_t i = 0; i < e->harmony.count && e->order_count < sizeof e->order; i++) {
            uint16_t n = (uint16_t)(e->harmony.root + e->harmony.intervals[i]);
            if (n < MIDI_NOTE_COUNT) e->order[e->order_count++] = (uint8_t)n;
        }
        if (from_silence && e->tr && !e->tr->playing && !e->phase_lock) {
            restart_passes(e, transport_ticks(e->tr, e->now_us));
        }
    } else {
        e->harmony.count = 0;
        e->harmony.inversion = 0;
        e->order_count = 0;
    }
    e->new_chord = true;
    render_all(e);
    e->new_chord = false;
}

void chord_release_song(chord_engine_t *e, uint32_t now_us)
{
    if (!e->song_active) return;
    e->now_us = now_us;
    e->song_active = false;
    e->harmony.count = 0;
    e->harmony.inversion = 0;
    e->order_count = 0;
    if (e->held_count > 0) {
        detect(e);
    } else {
        e->new_chord = true;
        render_all(e);
        e->new_chord = false;
    }
}

const chord_shape_t *chord_quality_shape(uint8_t idx)
{
    return &k_fingered[idx < NUM_FINGERED ? idx : 0];
}

const char *chord_quality_name(uint8_t idx)
{
    static const char k_qnames[] =
        "Maj\0Min\0Dim\0Aug\0Sus4\0Sus2\0" "7\0Maj7\0m7\0m7b5\0Dim7\0" "6\0m6\0mMaj7\0" "7sus4";
    uint8_t n = idx < NUM_FINGERED ? idx : 0;
    const char *p = k_qnames;
    while (n) {
        if (!*p++) n--;
    }
    return p;
}

void chord_snapshot_root(const chord_config_t *cfg, const chord_shape_t *memory,
                         uint8_t root, uint8_t vel, chord_harmony_t *out)
{
    memset(out, 0, sizeof *out);
    out->root = root & 0x7Fu;
    out->velocity = vel ? vel : 100u;
    if (cfg && cfg->mode == CHORD_MODE_DIATONIC) {
        const uint8_t *sc = k_scales[cfg->scale < CHORD_NUM_SCALES ? cfg->scale : 0];
        uint8_t rel = (uint8_t)((out->root % 12u + 12u - cfg->key % 12u) % 12u);
        uint8_t d = 0;
        for (uint8_t i = 0; i < 7; i++) {
            if (sc[i] <= rel) d = i;
        }
        out->root = (uint8_t)(out->root - (rel - sc[d]));
        out->count = 3;
        for (uint8_t k = 0; k < 3; k++) {
            uint8_t deg = (uint8_t)(d + 2u * k);
            out->intervals[k] = (uint8_t)(sc[deg % 7u] + 12u * (deg / 7u) - sc[d]);
        }
        return;
    }
    if (cfg && cfg->mode == CHORD_MODE_MEMORY && memory && memory->count > 0) {
        out->count = memory->count > CHORD_MAX_VOICES ? CHORD_MAX_VOICES : memory->count;
        memcpy(out->intervals, memory->intervals, out->count);
        return;
    }
    const chord_shape_t *sh = cfg ? &cfg->shapes[0] : &k_default_shapes[0];
    out->count = sh->count > CHORD_MAX_VOICES ? CHORD_MAX_VOICES : (sh->count ? sh->count : 3u);
    memcpy(out->intervals, sh->intervals, out->count);
}

/* ---- patterns + recording (M13) ---------------------------------------------- */
#ifndef MR_NO_PART_PATTERNS

void chord_set_patterns(chord_engine_t *e, const chord_pattern_t *patterns)
{
    e->patterns = patterns;
}

void chord_pattern_changed(chord_engine_t *e, uint8_t p)
{
    if (p < CHORD_MAX_PARTS && e->parts[p].mode == MODE_PATTERN && e->parts[p].steps.running) {
        pat_schedule(e, p, transport_ticks(e->tr, e->now_us));
    }
}

bool chord_pattern_pos(const chord_engine_t *e, uint8_t p, uint8_t *step)
{
    if (p >= CHORD_MAX_PARTS || e->tr == NULL || e->parts[p].mode != MODE_PATTERN || !e->parts[p].steps.running) {
        return false;
    }
    const chord_part_t *part = &e->cfg->parts[p];
    int64_t rate = rate_ticks(part->rate), len = pat_length(part);
    uint32_t now_tick = transport_ticks(e->tr, e->now_us);
    uint32_t origin = reset_base(e, e->parts[p].own_origin ? e->parts[p].origin : e->pass_origin, now_tick);
    int64_t k = floor_div((int32_t)(now_tick - origin), rate);
    *step = (uint8_t)(((k % len) + len) % len);
    return true;
}

uint32_t chord_part_origin(chord_engine_t *e, uint8_t p)
{
    p = p < CHORD_MAX_PARTS ? p : 0;
    return e->tr ? pat_base(e, p, transport_ticks(e->tr, e->now_us)) : part_origin(e, p);
}

bool chord_seq_root(const chord_engine_t *e, uint8_t *root)
{
    return seq_root(e, root);
}

void chord_live_note(chord_engine_t *e, uint8_t p, uint8_t note, uint8_t vel, uint32_t skip_until)
{
    if (p >= CHORD_MAX_PARTS || !((e->part_mask >> p) & 1u) || e->parts[p].mode != MODE_PATTERN ||
        !e->parts[p].steps.running) {
        return;
    }
    chord_part_state_t *st = &e->parts[p];
    const chord_part_t *part = &e->cfg->parts[p];
    int16_t n = member_note(part, note);
    if (n < 0) return;
    uint32_t now_tick = transport_ticks(e->tr, e->now_us);
    /* until the key is up (chord_live_note_off); a loop's time at most */
    seq_note_on(e, p, part_channel(e, part), (uint8_t)n, vel, 0,
                now_tick + rate_ticks(part->rate) * pat_length(part));
    if ((int32_t)(skip_until - st->pat_last) > 0) st->pat_last = skip_until;
    pat_schedule(e, p, now_tick);
}

void chord_live_note_off(chord_engine_t *e, uint8_t p, uint8_t note)
{
    if (p >= CHORD_MAX_PARTS || e->parts[p].mode != MODE_PATTERN) return;
    int16_t n = member_note(&e->cfg->parts[p], note);
    if (n >= 0) seq_note_off(e, p, (uint8_t)n);
}

void chord_set_phase_lock(chord_engine_t *e, bool on) { e->phase_lock = on; }

void chord_set_hold(chord_engine_t *e, bool on)
{
    if (e->hold == on) return;
    e->hold = on;
    if (on && e->harmony.count == 0 && e->last.count) {
        e->harmony = e->last; /* the chord comes back for the recording */
        e->new_chord = true;
        render_all(e);
        e->new_chord = false;
    }
}

void chord_resync(chord_engine_t *e, uint32_t tick)
{
    restart_passes(e, tick);
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        chord_part_state_t *st = &e->parts[p];
        if (((e->part_mask >> p) & 1u) && st->mode == MODE_PATTERN && st->steps.running) {
            st->pat_last = tick - 1u;
            st->step = 0;
            st->own_origin = false;
            pat_schedule(e, p, tick);
        }
    }
}

void chord_live_trig(chord_engine_t *e, uint8_t p, uint8_t vel, uint32_t skip_until)
{
    if (p >= CHORD_MAX_PARTS || !((e->part_mask >> p) & 1u) || e->parts[p].mode != MODE_PATTERN ||
        !e->parts[p].steps.running || e->harmony.count == 0) {
        return;
    }
    chord_part_state_t *st = &e->parts[p];
    uint32_t now_tick = transport_ticks(e->tr, e->now_us);
    pattern_trig(e, p, now_tick, vel, 0, false);
    st->pat_live = true;
    if ((int32_t)(skip_until - st->pat_last) > 0) st->pat_last = skip_until;
    pat_schedule(e, p, now_tick);
}

void chord_live_release(chord_engine_t *e, uint8_t p)
{
    if (p < CHORD_MAX_PARTS && e->parts[p].pat_live) {
        all_off(e, p);
        e->parts[p].pat_live = false;
    }
}

/* ---- sequence transposition (M13b, R8: key/scale apply in every chord mode) ------- */

/* `note` as a degree of key/scale counted from MIDI's lowest tonic (7 per octave),
 * plus how far above that scale note it is (an off-scale note: 1, rarely 2). */
static void degree_of(uint8_t note, uint8_t key, uint8_t scale, int *deg, int *alt)
{
    const uint8_t *sc = k_scales[scale < CHORD_NUM_SCALES ? scale : 0];
    int rel = (int)note - (int)(key % 12u);
    int oct = (int)floor_div(rel, 12);
    int r = rel - 12 * oct, d = 0;
    for (int i = 0; i < 7; i++) {
        if (sc[i] <= r) d = i; /* snap down */
    }
    *deg = oct * 7 + d;
    *alt = r - sc[d];
}

static int note_of_degree(int deg, uint8_t key, uint8_t scale)
{
    const uint8_t *sc = k_scales[scale < CHORD_NUM_SCALES ? scale : 0];
    int oct = (int)floor_div(deg, 7);
    return (int)(key % 12u) + 12 * oct + sc[deg - 7 * oct];
}

int16_t chord_seq_shift(uint8_t mode, int16_t note, int8_t shift, uint8_t key, uint8_t scale)
{
    if (shift == 0 || note < 0) return note;
    int out = note + shift;
    if (mode == CHORD_SEQ_IN_KEY) {
        int d, a;
        degree_of((uint8_t)note, key, scale, &d, &a);
        out = note_of_degree(d + shift, key, scale) + a;
    }
    return (int16_t)(out < 0 || out > MIDI_NOTE_COUNT - 1 ? -1 : out);
}

int16_t chord_seq_fit(int16_t note, const chord_harmony_t *h)
{
    if (note < 0 || h == NULL || h->count == 0) return note;
    int best = note, dist = 99;
    for (uint8_t i = 0; i < h->count && i < CHORD_MAX_VOICES; i++) {
        int pc = (h->root + h->intervals[i]) % 12;
        int down = (note % 12 - pc + 12) % 12, up = (pc - note % 12 + 12) % 12;
        const int cand[2] = {note - down, note + up}, d[2] = {down, up};
        for (int k = 0; k < 2; k++) {
            if (d[k] < dist || (d[k] == dist && cand[k] < best)) { /* a tie goes down */
                best = cand[k];
                dist = d[k];
            }
        }
    }
    if (best < 0) best += 12;
    if (best > MIDI_NOTE_COUNT - 1) best -= 12;
    return (int16_t)best;
}

int16_t chord_seq_transpose(uint8_t mode, uint8_t note, uint8_t ref, uint8_t ref_key, uint8_t ref_scale,
                            uint8_t root, uint8_t key, uint8_t scale)
{
    int out = note;
    if (mode == CHORD_SEQ_CHROMATIC) {
        out = (int)note + (int)root - (int)ref;
    } else if (mode == CHORD_SEQ_IN_KEY) {
        /* the note's degree in the recorded key, moved by as many degrees as the root
         * is from the reference; off-scale notes (and an off-scale root) keep their
         * alteration */
        int dn, an, dref, aref, droot, aroot;
        degree_of(note, ref_key, ref_scale, &dn, &an);
        degree_of(ref, ref_key, ref_scale, &dref, &aref);
        degree_of(root, key, scale, &droot, &aroot);
        out = note_of_degree(dn - dref + droot, key, scale) + an - aref + aroot;
    }
    return (int16_t)(out < 0 || out > MIDI_NOTE_COUNT - 1 ? -1 : out);
}
#endif /* MR_NO_PART_PATTERNS */
