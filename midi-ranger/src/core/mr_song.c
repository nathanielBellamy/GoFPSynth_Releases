/*
 * mr_song.c - Song Patterns, Pattern Chaining, Live Recording & Live P-Locks (plan/05).
 *
 * All static symbols use the `song_` prefix to stay collision-free in FM-1's unity build.
 */
#include "mr_song.h"

#include <string.h>

#include "settings.h"

/* ---- tables & formatting --------------------------------------------------- */

const uint16_t mr_song_dur_ticks[MR_SONG_NUM_DURS] = {
    12u, 24u, 36u, 48u, 72u, 96u, 144u, 192u, 384u, 768u
};
const uint8_t mr_song_bar_opts[MR_SONG_NUM_BAR_OPTS] = {1u, 2u, 4u, 8u, 16u};

static const char song_dur_pool[] =
    "1/16\0" "1/8\0" "1/8.\0" "1/4\0" "1/4.\0" "1/2\0" "3/4\0" "1 bar\0" "2 bars\0" "4 bars";
static const char song_quant_pool[] =
    "Off\0" "1/16\0" "1/8\0" "1/4\0" "1/2\0" "1 bar";
static const uint16_t song_quant_ticks[MR_SONG_NUM_QUANTS] = {1u, 12u, 24u, 48u, 96u, 192u};

static const char *song_nth_str(const char *pool, uint8_t n)
{
    while (n) {
        if (!*pool++) n--;
    }
    return pool;
}

const char *mr_song_dur_name(uint8_t idx)
{
    return song_nth_str(song_dur_pool, idx < MR_SONG_NUM_DURS ? idx : 0u);
}

uint8_t mr_song_dur_nearest(uint16_t ticks)
{
    uint8_t best = 0;
    uint32_t best_d = 0xFFFFFFFFu;
    for (uint8_t i = 0; i < MR_SONG_NUM_DURS; i++) {
        uint32_t d = ticks > mr_song_dur_ticks[i] ? (uint32_t)(ticks - mr_song_dur_ticks[i])
                                                  : (uint32_t)(mr_song_dur_ticks[i] - ticks);
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

const char *mr_song_quant_name(uint8_t q)
{
    return song_nth_str(song_quant_pool, q < MR_SONG_NUM_QUANTS ? q : 0u);
}

/* ---- helpers --------------------------------------------------------------- */

static uint16_t song_clamp_len(uint16_t len)
{
    if (len < MR_SONG_BAR_TICKS) return MR_SONG_BAR_TICKS;
    if (len > (uint16_t)(MR_SONG_MAX_BARS * MR_SONG_BAR_TICKS)) {
        return (uint16_t)(MR_SONG_MAX_BARS * MR_SONG_BAR_TICKS);
    }
    return len;
}

static uint32_t song_pat_len_tr(const mr_song_pat_t *p)
{
    uint16_t len = p->length ? p->length : (uint16_t)(4u * MR_SONG_BAR_TICKS);
    return (uint32_t)len * MR_SONG_TICK_DIV;
}

static void song_sanitize_pat(mr_song_pat_t *p)
{
    p->length = song_clamp_len(p->length ? p->length : (uint16_t)(4u * MR_SONG_BAR_TICKS));
    if (p->event_count > MR_SONG_PAT_EVENTS) p->event_count = MR_SONG_PAT_EVENTS;
    if (p->lock_count > MR_SONG_PAT_LOCKS) p->lock_count = MR_SONG_PAT_LOCKS;
    for (uint8_t i = 0; i < p->event_count; i++) {
        mr_song_event_t *e = &p->events[i];
        e->root &= 0x7Fu;
        if (e->vel == 0 || e->vel > 127u) e->vel = 100u;
        if (e->count == 0 || e->count > CHORD_MAX_VOICES) e->count = 3u;
        if (e->start >= p->length) e->start = (uint16_t)(p->length - 1u);
        if (e->len == 0) e->len = 1u;
        if ((uint32_t)e->start + e->len > p->length) e->len = (uint16_t)(p->length - e->start);
    }
}

/* ---- shadow-restore P-Lock overlay ----------------------------------------- */

bool mr_song_is_lockable(uint16_t param_id)
{
    if (param_id == PARAM_ID_LATCH || param_id == 2u) return false; /* Hold / Settle */
    uint8_t inst = 0;
    const param_desc_t *d = param_find(param_id, &inst);
    if (!d) return false;
    if (d->apply != PARAM_APPLY_LIVE && d->apply != PARAM_APPLY_PART && d->apply != PARAM_APPLY_ENSEMBLE) {
        return false;
    }
    if (d->flags & (PARAM_FLAG_MOMENTARY | PARAM_FLAG_BYPASS | PARAM_FLAG_PANEL)) {
        return false;
    }
    /* Exclude app-level M13 recorder settings (IDs 615..617). */
    if (d->id >= 615u && d->id <= 617u) return false;
    return true;
}

static int song_active_lock_find(const mr_song_t *s, uint16_t param_id)
{
    for (uint8_t i = 0; i < s->active_lock_count; i++) {
        if (s->active_locks[i].param_id == param_id) return (int)i;
    }
    return -1;
}

static void song_restore_param(mr_song_t *s, uint16_t id, uint8_t base)
{
    if (s->host.restore_param) {
        s->host.restore_param(s->host.ctx, id, base);
    } else if (s->host.set_param) {
        s->host.set_param(s->host.ctx, id, base);
    }
}

/* Make the engine's locks those of `want` (MR_SONG_NO_PAT: none), touching only what
 * differs (or everything on a relock). Runs inside mr_song_tick only. */
static void song_sync_locks(mr_song_t *s, uint8_t want)
{
    const mr_song_pat_t *p = want < MR_SONG_MAX_PATTERNS ? &s->bank.pats[want] : NULL;
    bool all = s->relock;
    s->relock = false;
    s->locks_dirty = false;
    s->applied_pat = want;

    /* 1. locks the pattern no longer has go back to the Base Rig (newest first) */
    for (uint8_t i = s->active_lock_count; i-- > 0;) {
        uint16_t id = s->active_locks[i].param_id;
        if (p && mr_song_lock_find(p, id) >= 0) continue;
        uint8_t base = s->active_locks[i].base_val;
        memmove(&s->active_locks[i], &s->active_locks[i + 1u],
                (size_t)(s->active_lock_count - i - 1u) * sizeof s->active_locks[0]);
        s->active_lock_count--;
        song_restore_param(s, id, base);
    }
    /* 2. the pattern's locks go on (new ones remember the base they cover) */
    if (p && s->host.set_param) {
        for (uint8_t i = 0; i < p->lock_count; i++) {
            uint16_t id = p->locks[i].param_id;
            uint8_t val = p->locks[i].value;
            if (!mr_song_is_lockable(id)) continue;
            int a = song_active_lock_find(s, id);
            if (a < 0) {
                if (s->active_lock_count >= MR_SONG_PAT_LOCKS) continue;
                a = s->active_lock_count++;
                s->active_locks[a].param_id = id;
                s->active_locks[a].base_val = s->host.get_param ? s->host.get_param(s->host.ctx, id) : val;
            } else if (!all && s->active_locks[a].locked_val == val) {
                continue;
            }
            s->active_locks[a].locked_val = val;
            s->host.set_param(s->host.ctx, id, val);
        }
    }
    /* 3. the FM-1's 808 drum mutes */
    bool drum = p && p->has_drum_mute;
    uint16_t mask = drum ? p->drum_mute_mask : 0u;
    if (drum != s->active_drum_override || (drum && (all || mask != s->active_drum_mask))) {
        if (s->host.set_drum_mute) s->host.set_drum_mute(s->host.ctx, drum, mask);
    }
    s->active_drum_override = drum;
    s->active_drum_mask = mask;
}

void mr_song_relock(mr_song_t *s)
{
    if (s->active_lock_count || s->active_drum_override) s->relock = true;
}

void mr_song_engine_reset(mr_song_t *s)
{
    /* The new rig has its own bases and no locks: re-capture on the next tick. */
    s->active_lock_count = 0;
    s->applied_pat = MR_SONG_NO_PAT;
    s->locks_dirty = true;
    if (s->active_drum_override) s->relock = true; /* the drum mutes live outside the rig */
    s->reharm = true;
}

bool mr_song_locked_value(const mr_song_t *s, uint16_t param_id, uint8_t *val)
{
    int a = song_active_lock_find(s, param_id);
    if (a < 0) return false;
    if (val) *val = s->active_locks[a].locked_val;
    return true;
}

/* ---- lifecycle ------------------------------------------------------------- */

void mr_song_bank_defaults(mr_song_bank_t *b)
{
    memset(b, 0, sizeof *b);
    b->ver = MR_SONG_BANK_VER;
    b->chain_len = 0;
    b->chain_loop = 1;
    b->solo_port = 1; /* Out 1 / Internal */
    b->solo_ch = 6;   /* Ch 7 / Voice 7 */
    b->rec_bars = 4;
    b->rec_quantize = MR_SONG_Q_1_16;
    for (uint8_t i = 0; i < MR_SONG_MAX_PATTERNS; i++) {
        b->pats[i].length = (uint16_t)(4u * MR_SONG_BAR_TICKS);
    }
}

void mr_song_init(mr_song_t *s, const mr_song_host_t *host)
{
    memset(s, 0, sizeof *s);
    mr_song_bank_defaults(&s->bank);
    if (host) s->host = *host;
    s->mode = MR_SONG_OFF;
    s->active_pat = 0;
    s->queued_pat = MR_SONG_NO_PAT;
    s->applied_pat = MR_SONG_NO_PAT;
    s->applied_ev_uid = 0xFFFFFFFFu;
    s->rec_open_idx = -1;
}

static void song_sanitize_bank(mr_song_bank_t *b)
{
    b->ver = MR_SONG_BANK_VER;
    if (b->chain_len > MR_SONG_CHAIN_MAX) b->chain_len = MR_SONG_CHAIN_MAX;
    if (b->chain_loop > 1u) b->chain_loop = 1;
    if (b->solo_port > APP_MAX_PORTS) b->solo_port = 1;
    if (b->solo_ch > 15u) b->solo_ch = 6;
    if (b->rec_bars == 0 || b->rec_bars > MR_SONG_MAX_BARS) b->rec_bars = 4;
    if (b->rec_quantize >= MR_SONG_NUM_QUANTS) b->rec_quantize = MR_SONG_Q_1_16;
    for (uint8_t i = 0; i < MR_SONG_MAX_PATTERNS; i++) {
        song_sanitize_pat(&b->pats[i]);
    }
    for (uint8_t i = 0; i < b->chain_len; i++) {
        if (b->chain[i].pat >= MR_SONG_MAX_PATTERNS) b->chain[i].pat = 0;
        if (b->chain[i].repeats == 0) b->chain[i].repeats = 1;
        if (b->chain[i].repeats > 16u) b->chain[i].repeats = 16u;
    }
}

void mr_song_load_bank(mr_song_t *s, const mr_song_bank_t *bank)
{
    if (!bank) return;
    mr_song_stop(s);
    s->bank = *bank;
    song_sanitize_bank(&s->bank);
    s->dirty_eval = true;
    s->locks_dirty = true;
    s->rev++;
}

void mr_song_update_bank(mr_song_t *s, const mr_song_bank_t *bank)
{
    if (!bank) return;
    bool taking = s->rec_state == MR_SONG_REC_RECORDING && s->rec_pat < MR_SONG_MAX_PATTERNS;
    mr_song_pat_t rec;
    if (taking) rec = s->bank.pats[s->rec_pat];
    s->bank = *bank;
    song_sanitize_bank(&s->bank);
    if (taking) {
        s->bank.pats[s->rec_pat] = rec; /* the take owns it until it ends */
    } else if (s->rec_state == MR_SONG_REC_IDLE) {
        s->rec_open_idx = -1;
    }
    s->chain_done = false;
    s->dirty_eval = true;
    s->locks_dirty = true;
    s->rev++;
}

/* Tick only (host calls). */
static void song_deactivate(mr_song_t *s)
{
    s->release_pending = false;
    if (s->applied_pat != MR_SONG_NO_PAT || s->active_lock_count > 0 || s->active_drum_override) {
        song_sync_locks(s, MR_SONG_NO_PAT);
    }
    if (s->playing_active) {
        s->playing_active = false;
        if (s->host.release_harmony) s->host.release_harmony(s->host.ctx);
    }
    s->applied_ev_uid = 0xFFFFFFFFu;
    memset(&s->applied_ev, 0, sizeof s->applied_ev);
}

void mr_song_stop(mr_song_t *s)
{
    s->rec_state = MR_SONG_REC_IDLE;
    s->rec_open_idx = -1;
    s->rec_resync = false;
    s->chain_done = false;
    s->queued_pat = MR_SONG_NO_PAT;
    s->release_pending = true;
    s->rev++;
}

void mr_song_set_mode(mr_song_t *s, mr_song_mode_t mode)
{
    if (mode >= MR_SONG_NUM_MODES) mode = MR_SONG_OFF;
    if (s->mode == (uint8_t)mode) return;
    s->mode = (uint8_t)mode;
    s->chain_done = false;
    s->queued_pat = MR_SONG_NO_PAT;
    if (mode == MR_SONG_OFF) {
        s->release_pending = true;
    } else {
        s->dirty_eval = true;
        s->locks_dirty = true;
    }
    s->rev++;
}

void mr_song_select_pat(mr_song_t *s, uint8_t pat)
{
    if (pat >= MR_SONG_MAX_PATTERNS) return;
    if (s->playing_active && s->mode == MR_SONG_PATTERN && pat != s->active_pat) {
        s->queued_pat = pat;
    } else {
        s->active_pat = pat;
        s->queued_pat = MR_SONG_NO_PAT;
        s->dirty_eval = true;
    }
    s->rev++;
}

void mr_song_select_pat_now(mr_song_t *s, uint8_t pat)
{
    if (pat >= MR_SONG_MAX_PATTERNS) return;
    s->active_pat = pat;
    s->queued_pat = MR_SONG_NO_PAT;
    s->dirty_eval = true;
    s->rev++;
}

bool mr_song_is_solo_active(const mr_song_t *s)
{
    return s->playing_active && !s->release_pending && s->mode != MR_SONG_OFF &&
           s->rec_state == MR_SONG_REC_IDLE;
}

/* ---- Builder API ----------------------------------------------------------- */

void mr_song_event_from_harmony(mr_song_event_t *ev, uint16_t start, uint16_t len, const chord_harmony_t *h)
{
    memset(ev, 0, sizeof *ev);
    ev->start = start;
    ev->len = len ? len : 1u;
    if (!h || h->count == 0) return;
    ev->root = h->root & 0x7Fu;
    ev->vel = h->velocity ? h->velocity : 100u;
    ev->inv = h->inversion;
    ev->count = h->count > CHORD_MAX_VOICES ? CHORD_MAX_VOICES : h->count;
    for (uint8_t i = 1; i < ev->count; i++) {
        ev->iv[i - 1u] = h->intervals[i];
    }
}

void mr_song_event_to_harmony(const mr_song_event_t *ev, chord_harmony_t *h)
{
    memset(h, 0, sizeof *h);
    if (!ev || ev->count == 0) return;
    h->root = ev->root & 0x7Fu;
    h->velocity = ev->vel ? ev->vel : 100u;
    h->inversion = ev->inv;
    h->count = ev->count > CHORD_MAX_VOICES ? CHORD_MAX_VOICES : ev->count;
    h->intervals[0] = 0;
    for (uint8_t i = 1; i < h->count; i++) {
        h->intervals[i] = ev->iv[i - 1u];
    }
}

void mr_song_event_set_quality(mr_song_event_t *ev, uint8_t quality_idx)
{
    const chord_shape_t *sh = chord_quality_shape(quality_idx);
    ev->count = sh->count > CHORD_MAX_VOICES ? CHORD_MAX_VOICES : sh->count;
    ev->iv[0] = ev->iv[1] = ev->iv[2] = 0;
    for (uint8_t i = 1; i < ev->count; i++) {
        ev->iv[i - 1u] = sh->intervals[i];
    }
}

uint8_t mr_song_event_quality(const mr_song_event_t *ev)
{
    for (uint8_t q = 0; q < CHORD_QUALITY_COUNT; q++) {
        const chord_shape_t *sh = chord_quality_shape(q);
        if (sh->count != ev->count) continue;
        bool same = true;
        for (uint8_t i = 1; i < sh->count; i++) {
            if (sh->intervals[i] != ev->iv[i - 1u]) {
                same = false;
                break;
            }
        }
        if (same) return q;
    }
    return 0;
}

static void song_sort_and_trim(mr_song_pat_t *p)
{
    /* Insertion sort by start ascending. */
    for (uint8_t i = 1; i < p->event_count; i++) {
        mr_song_event_t x = p->events[i];
        uint8_t j = i;
        while (j > 0 && p->events[j - 1u].start > x.start) {
            p->events[j] = p->events[j - 1u];
            j--;
        }
        p->events[j] = x;
    }
    /* Deduplicate identical starts (keep later entry) and enforce non-overlap. */
    uint8_t out = 0;
    for (uint8_t i = 0; i < p->event_count; i++) {
        mr_song_event_t e = p->events[i];
        if (e.start >= p->length || e.count == 0) continue;
        if (e.len == 0) e.len = 1u;
        if ((uint32_t)e.start + e.len > p->length) e.len = (uint16_t)(p->length - e.start);
        if (out > 0 && p->events[out - 1u].start == e.start) {
            p->events[out - 1u] = e;
            continue;
        }
        if (out > 0 && (uint32_t)p->events[out - 1u].start + p->events[out - 1u].len > e.start) {
            p->events[out - 1u].len = (uint16_t)(e.start - p->events[out - 1u].start);
            if (p->events[out - 1u].len == 0) p->events[out - 1u].len = 1u;
        }
        p->events[out++] = e;
    }
    p->event_count = out;
}

int mr_song_pat_add_event(mr_song_t *s, uint8_t pat, const mr_song_event_t *ev)
{
    if (pat >= MR_SONG_MAX_PATTERNS || !ev || ev->count == 0) return -1;
    mr_song_pat_t *p = &s->bank.pats[pat];
    mr_song_event_t e = *ev;
    if (e.start >= p->length) return -1;
    if (e.len == 0) e.len = 1u;
    if ((uint32_t)e.start + e.len > p->length) e.len = (uint16_t)(p->length - e.start);
    e.root &= 0x7Fu;
    if (e.vel == 0 || e.vel > 127u) e.vel = 100u;
    if (e.count > CHORD_MAX_VOICES) e.count = CHORD_MAX_VOICES;

    /* Replace existing event at exact same start if present. */
    int replace = -1;
    for (uint8_t i = 0; i < p->event_count; i++) {
        if (p->events[i].start == e.start) {
            replace = (int)i;
            break;
        }
    }
    if (replace >= 0) {
        p->events[replace] = e;
    } else {
        if (p->event_count >= MR_SONG_PAT_EVENTS) return -1;
        p->events[p->event_count++] = e;
    }
    song_sort_and_trim(p);
    s->dirty_eval = true;
    s->rev++;
    for (uint8_t i = 0; i < p->event_count; i++) {
        if (p->events[i].start == e.start) return (int)i;
    }
    return -1;
}

int mr_song_pat_append_event(mr_song_t *s, uint8_t pat, uint16_t len, const chord_harmony_t *h)
{
    if (pat >= MR_SONG_MAX_PATTERNS || !h || h->count == 0) return -1;
    mr_song_pat_t *p = &s->bank.pats[pat];
    uint32_t start = 0;
    if (p->event_count > 0) {
        const mr_song_event_t *last = &p->events[p->event_count - 1u];
        start = (uint32_t)last->start + last->len;
    }
    if (start >= p->length) return -1;
    uint32_t clamped = len ? len : MR_SONG_BAR_TICKS;
    if (start + clamped > p->length) clamped = p->length - start;
    mr_song_event_t ev;
    mr_song_event_from_harmony(&ev, (uint16_t)start, (uint16_t)clamped, h);
    return mr_song_pat_add_event(s, pat, &ev);
}

bool mr_song_pat_update_event(mr_song_t *s, uint8_t pat, uint8_t idx, const mr_song_event_t *ev)
{
    if (pat >= MR_SONG_MAX_PATTERNS || !ev || ev->count == 0) return false;
    mr_song_pat_t *p = &s->bank.pats[pat];
    if (idx >= p->event_count) return false;
    p->events[idx] = *ev;
    song_sort_and_trim(p);
    s->dirty_eval = true;
    s->rev++;
    return true;
}

bool mr_song_pat_delete_event(mr_song_t *s, uint8_t pat, uint8_t idx)
{
    if (pat >= MR_SONG_MAX_PATTERNS) return false;
    mr_song_pat_t *p = &s->bank.pats[pat];
    if (idx >= p->event_count) return false;
    memmove(&p->events[idx], &p->events[idx + 1u],
            (size_t)(p->event_count - idx - 1u) * sizeof p->events[0]);
    p->event_count--;
    s->dirty_eval = true;
    s->rev++;
    return true;
}

void mr_song_pat_clear(mr_song_t *s, uint8_t pat)
{
    if (pat >= MR_SONG_MAX_PATTERNS) return;
    uint16_t len = s->bank.pats[pat].length;
    s->locks_dirty = true;
    memset(&s->bank.pats[pat], 0, sizeof s->bank.pats[pat]);
    s->bank.pats[pat].length = song_clamp_len(len);
    s->dirty_eval = true;
    s->rev++;
}

void mr_song_pat_copy(mr_song_t *s, uint8_t src, uint8_t dst)
{
    if (src >= MR_SONG_MAX_PATTERNS || dst >= MR_SONG_MAX_PATTERNS || src == dst) return;
    s->bank.pats[dst] = s->bank.pats[src];
    s->locks_dirty = true;
    s->dirty_eval = true;
    s->rev++;
}

void mr_song_pat_set_length(mr_song_t *s, uint8_t pat, uint16_t length_ticks)
{
    if (pat >= MR_SONG_MAX_PATTERNS) return;
    mr_song_pat_t *p = &s->bank.pats[pat];
    p->length = song_clamp_len(length_ticks);
    song_sort_and_trim(p);
    s->dirty_eval = true;
    s->rev++;
}

int mr_song_chain_add(mr_song_t *s, uint8_t pat, uint8_t repeats)
{
    if (pat >= MR_SONG_MAX_PATTERNS || s->bank.chain_len >= MR_SONG_CHAIN_MAX) return -1;
    if (repeats == 0) repeats = 1;
    if (repeats > 16u) repeats = 16u;
    uint8_t idx = s->bank.chain_len++;
    s->bank.chain[idx].pat = pat;
    s->bank.chain[idx].repeats = repeats;
    s->chain_done = false;
    s->dirty_eval = true;
    s->rev++;
    return (int)idx;
}

bool mr_song_chain_set(mr_song_t *s, uint8_t idx, uint8_t pat, uint8_t repeats)
{
    if (idx >= s->bank.chain_len || pat >= MR_SONG_MAX_PATTERNS) return false;
    if (repeats == 0) repeats = 1;
    if (repeats > 16u) repeats = 16u;
    s->bank.chain[idx].pat = pat;
    s->bank.chain[idx].repeats = repeats;
    s->chain_done = false;
    s->dirty_eval = true;
    s->rev++;
    return true;
}

bool mr_song_chain_delete(mr_song_t *s, uint8_t idx)
{
    if (idx >= s->bank.chain_len) return false;
    memmove(&s->bank.chain[idx], &s->bank.chain[idx + 1u],
            (size_t)(s->bank.chain_len - idx - 1u) * sizeof s->bank.chain[0]);
    s->bank.chain_len--;
    s->dirty_eval = true;
    s->rev++;
    return true;
}

void mr_song_chain_clear(mr_song_t *s)
{
    s->bank.chain_len = 0;
    s->chain_pos = 0;
    s->chain_rep = 0;
    s->dirty_eval = true;
    s->rev++;
}

uint32_t mr_song_chain_total_ticks(const mr_song_bank_t *b)
{
    uint32_t total = 0;
    for (uint8_t i = 0; i < b->chain_len && i < MR_SONG_CHAIN_MAX; i++) {
        uint8_t pi = b->chain[i].pat < MR_SONG_MAX_PATTERNS ? b->chain[i].pat : 0u;
        uint8_t rep = b->chain[i].repeats ? b->chain[i].repeats : 1u;
        uint16_t len = b->pats[pi].length ? b->pats[pi].length : (uint16_t)(4u * MR_SONG_BAR_TICKS);
        total += (uint32_t)len * rep;
    }
    return total;
}

/* ---- Live Parameter Locks API ---------------------------------------------- */

int mr_song_lock_find(const mr_song_pat_t *p, uint16_t param_id)
{
    for (uint8_t i = 0; i < p->lock_count; i++) {
        if (p->locks[i].param_id == param_id) return (int)i;
    }
    return -1;
}

void mr_song_plock_arm(mr_song_t *s, bool on, uint8_t pat)
{
    if (pat >= MR_SONG_MAX_PATTERNS) pat = 0;
    s->plock_armed = on;
    s->plock_pat = pat;
    s->rev++;
}

bool mr_song_lock_set(mr_song_t *s, uint8_t pat, uint16_t param_id, uint8_t val)
{
    if (pat >= MR_SONG_MAX_PATTERNS || !mr_song_is_lockable(param_id)) return false;
    mr_song_pat_t *p = &s->bank.pats[pat];
    int at = mr_song_lock_find(p, param_id);
    if (at >= 0) {
        p->locks[at].value = val;
    } else {
        if (p->lock_count >= MR_SONG_PAT_LOCKS) return false;
        p->locks[p->lock_count].param_id = param_id;
        p->locks[p->lock_count].value = val;
        p->locks[p->lock_count].pad = 0;
        p->lock_count++;
    }
    s->locks_dirty = true; /* live on the engine at the next tick if `pat` is playing */
    s->rev++;
    return true;
}

bool mr_song_lock_remove(mr_song_t *s, uint8_t pat, uint16_t param_id)
{
    if (pat >= MR_SONG_MAX_PATTERNS) return false;
    mr_song_pat_t *p = &s->bank.pats[pat];
    int at = mr_song_lock_find(p, param_id);
    if (at < 0) return false;
    memmove(&p->locks[at], &p->locks[at + 1],
            (size_t)(p->lock_count - (uint8_t)at - 1u) * sizeof p->locks[0]);
    p->lock_count--;
    s->locks_dirty = true;
    s->rev++;
    return true;
}

void mr_song_locks_clear(mr_song_t *s, uint8_t pat)
{
    if (pat >= MR_SONG_MAX_PATTERNS) return;
    s->bank.pats[pat].lock_count = 0;
    s->bank.pats[pat].has_drum_mute = 0;
    s->bank.pats[pat].drum_mute_mask = 0;
    s->locks_dirty = true;
    s->rev++;
}

bool mr_song_plock_intercept(mr_song_t *s, uint16_t param_id, uint8_t val)
{
    if (s->plock_armed && mr_song_is_lockable(param_id)) {
        (void)mr_song_lock_set(s, s->plock_pat, param_id, val);
        return true;
    }
    /* Not in P-Lock mode: the user edits the Base Rig. The platform applies it to the
     * engine, so a lock on it is sent again at the next tick (the lock stays audible). */
    int a = song_active_lock_find(s, param_id);
    if (a >= 0) {
        s->active_locks[a].base_val = val;
        s->relock = true;
    }
    return false;
}

void mr_song_lock_drum_mute(mr_song_t *s, uint8_t pat, bool enable, uint16_t mute_mask)
{
    if (pat >= MR_SONG_MAX_PATTERNS) return;
    mr_song_pat_t *p = &s->bank.pats[pat];
    p->has_drum_mute = enable ? 1u : 0u;
    p->drum_mute_mask = enable ? (mute_mask & 0x7FFu) : 0u;
    s->locks_dirty = true;
    s->rev++;
}

/* ---- Live Recording -------------------------------------------------------- */

static uint16_t song_quantize_pos(const mr_song_t *s, int32_t rel_tr)
{
    int32_t rel_song = rel_tr >= 0 ? (rel_tr + (int32_t)(MR_SONG_TICK_DIV / 2u)) / (int32_t)MR_SONG_TICK_DIV
                                   : -((-rel_tr + (int32_t)(MR_SONG_TICK_DIV / 2u)) / (int32_t)MR_SONG_TICK_DIV);
    uint16_t q = song_quant_ticks[s->bank.rec_quantize < MR_SONG_NUM_QUANTS ? s->bank.rec_quantize : 0u];
    if (rel_song < 0) rel_song = 0;
    if (q > 1u) {
        rel_song = ((rel_song + (int32_t)(q / 2u)) / (int32_t)q) * (int32_t)q;
    }
    return (uint16_t)rel_song;
}

static void song_rec_begin_now(mr_song_t *s, uint32_t origin_tr)
{
    mr_song_pat_t *p = &s->bank.pats[s->rec_pat];
    p->length = s->rec_len_ticks;
    p->event_count = 0; /* preserve any existing P-locks on the pattern */
    s->rec_origin_tr = origin_tr;
    s->rec_open_idx = -1;
    s->rec_wait_key = false;
    s->rec_state = MR_SONG_REC_RECORDING;
    s->rec_resync = true; /* a chord already held at the downbeat is the take's first */
    s->rev++;
}

void mr_song_rec_start(mr_song_t *s, uint8_t pat, const transport_t *tr, uint32_t now_us, uint32_t harmony_rev)
{
    if (pat >= MR_SONG_MAX_PATTERNS) return;
    /* Release song playback (next tick) so the keyboard conducts during the take. */
    s->release_pending = true;
    s->queued_pat = MR_SONG_NO_PAT;
    s->rec_pat = pat;
    uint8_t bars = s->bank.rec_bars ? s->bank.rec_bars : 4u;
    if (bars > MR_SONG_MAX_BARS) bars = MR_SONG_MAX_BARS;
    s->rec_len_ticks = (uint16_t)((uint32_t)bars * MR_SONG_BAR_TICKS);
    s->rec_seen_rev = harmony_rev;
    s->rec_open_idx = -1;

    uint32_t bar_tr = 4u * TRANSPORT_PPQ;
    if (tr && tr->playing) {
        uint32_t now_tr = transport_ticks(tr, now_us);
        uint32_t rem = now_tr % bar_tr;
        if (rem == 0) {
            song_rec_begin_now(s, now_tr);
        } else {
            s->rec_origin_tr = now_tr - rem + bar_tr;
            s->rec_wait_key = false;
            s->rec_state = MR_SONG_REC_CUED;
            s->rev++;
        }
    } else {
        s->rec_wait_key = true;
        s->rec_origin_tr = tr ? transport_ticks(tr, now_us) : 0u;
        s->rec_state = MR_SONG_REC_CUED;
        s->rev++;
    }
}

void mr_song_rec_stop(mr_song_t *s, const transport_t *tr, uint32_t now_us, bool auto_play)
{
    if (s->rec_state == MR_SONG_REC_IDLE) return;
    bool was_rec = s->rec_state == MR_SONG_REC_RECORDING;
    if (was_rec && s->rec_open_idx >= 0) {
        mr_song_pat_t *p = &s->bank.pats[s->rec_pat];
        if ((uint8_t)s->rec_open_idx < p->event_count) {
            uint32_t now_tr = tr ? transport_ticks(tr, now_us) : s->rec_origin_tr;
            uint16_t end_song = song_quantize_pos(s, (int32_t)(now_tr - s->rec_origin_tr));
            if (end_song > s->rec_len_ticks || end_song == 0) end_song = s->rec_len_ticks;
            mr_song_event_t *ev = &p->events[s->rec_open_idx];
            if (end_song > ev->start) ev->len = (uint16_t)(end_song - ev->start);
            else ev->len = 1u;
        }
    }
    s->rec_state = MR_SONG_REC_IDLE;
    s->rec_open_idx = -1;
    s->rec_wait_key = false;
    s->rec_resync = false;
    if (was_rec && auto_play) {
        s->active_pat = s->rec_pat;
        s->queued_pat = MR_SONG_NO_PAT;
        s->mode = MR_SONG_PATTERN;
        s->pat_origin_tr = s->rec_origin_tr + (uint32_t)s->rec_len_ticks * MR_SONG_TICK_DIV;
        s->origin_pinned = true; /* beat 1 of the loop = the bar after the take */
        s->dirty_eval = true;
        s->locks_dirty = true;
    }
    s->rev++;
}

static uint32_t song_ticks_at_us(const transport_t *tr, uint32_t target_us, uint32_t now_us)
{
    uint32_t now_tr = transport_ticks(tr, now_us);
    int32_t dt_us = (int32_t)(now_us - target_us);
    if (dt_us <= 0) return now_tr;
    uint32_t back = (uint32_t)(((uint64_t)(uint32_t)dt_us * TRANSPORT_PPQ + tr->us_per_quarter / 2u) /
                               tr->us_per_quarter);
    return now_tr - back;
}

void mr_song_rec_observe(mr_song_t *s, const chord_harmony_t *h, uint32_t harmony_rev,
                         uint32_t harmony_at_us, const transport_t *tr, uint32_t now_us)
{
    if (s->rec_state == MR_SONG_REC_IDLE || !tr) return;
    if (s->rec_resync && s->rec_state == MR_SONG_REC_RECORDING) {
        /* The take began at the downbeat without a new gesture: what's held now counts
         * (from its gesture time, i.e. clamped to step 0). */
        s->rec_resync = false;
        s->rec_seen_rev = harmony_rev - 1u;
    }
    if (harmony_rev == s->rec_seen_rev) return;
    s->rec_seen_rev = harmony_rev;

    uint32_t ev_tr = song_ticks_at_us(tr, harmony_at_us, now_us);
    if (s->rec_state == MR_SONG_REC_CUED) {
        if (!s->rec_wait_key) {
            /* Cued to next bar while playing: catch a slightly-early hit within 1/16 of the downbeat. */
            int32_t early = (int32_t)(s->rec_origin_tr - ev_tr);
            if (h && h->count > 0 && early >= 0 && early <= (int32_t)(12u * MR_SONG_TICK_DIV)) {
                song_rec_begin_now(s, s->rec_origin_tr);
                s->rec_resync = false; /* this gesture is the first chord */
                ev_tr = s->rec_origin_tr;
            } else {
                return;
            }
        } else {
            if (!h || h->count == 0) return; /* wait for first real chord */
            song_rec_begin_now(s, ev_tr);
            s->rec_resync = false;
        }
    }

    uint16_t pos = song_quantize_pos(s, (int32_t)(ev_tr - s->rec_origin_tr));
    mr_song_pat_t *p = &s->bank.pats[s->rec_pat];

    /* Close currently held chord event at `pos`. */
    if (s->rec_open_idx >= 0 && (uint8_t)s->rec_open_idx < p->event_count) {
        mr_song_event_t *open = &p->events[s->rec_open_idx];
        uint16_t end_p = pos > s->rec_len_ticks ? s->rec_len_ticks : pos;
        if (end_p > open->start) open->len = (uint16_t)(end_p - open->start);
        else open->len = 1u;
        s->rec_open_idx = -1;
    }

    if (h && h->count > 0 && pos < s->rec_len_ticks) {
        mr_song_event_t ev;
        mr_song_event_from_harmony(&ev, pos, (uint16_t)(s->rec_len_ticks - pos), h);
        int idx = mr_song_pat_add_event(s, s->rec_pat, &ev);
        s->rec_open_idx = (int8_t)idx;
    }
    (void)now_us;
}

/* ---- playback tick & next_due ---------------------------------------------- */

/* Resolve current (pat_idx, pat_start_tr, pos_in_pat, chain_pos, chain_rep) at `now_tr`. */
static bool song_resolve_chain(const mr_song_t *s, uint32_t now_tr, uint8_t *pat_out,
                               uint32_t *pat_start_tr, uint16_t *pos_out,
                               uint8_t *cpos_out, uint8_t *crep_out)
{
    uint32_t total = mr_song_chain_total_ticks(&s->bank);
    if (total == 0) return false;
    uint32_t abs_song = now_tr / MR_SONG_TICK_DIV;
    uint32_t cycle_base = 0;
    uint32_t t_song = abs_song;
    if (t_song >= total) {
        if (!s->bank.chain_loop) return false;
        t_song = abs_song % total;
        cycle_base = abs_song - t_song;
    }
    uint32_t off = 0;
    for (uint8_t i = 0; i < s->bank.chain_len && i < MR_SONG_CHAIN_MAX; i++) {
        uint8_t pi = s->bank.chain[i].pat < MR_SONG_MAX_PATTERNS ? s->bank.chain[i].pat : 0u;
        uint8_t rep = s->bank.chain[i].repeats ? s->bank.chain[i].repeats : 1u;
        uint16_t len = s->bank.pats[pi].length ? s->bank.pats[pi].length : (uint16_t)(4u * MR_SONG_BAR_TICKS);
        uint32_t span = (uint32_t)len * rep;
        if (t_song < off + span) {
            uint32_t rel = t_song - off;
            uint8_t r = (uint8_t)(rel / len);
            uint16_t pos = (uint16_t)(rel % len);
            *pat_out = pi;
            *pat_start_tr = (cycle_base + off + (uint32_t)r * len) * MR_SONG_TICK_DIV;
            *pos_out = pos;
            if (cpos_out) *cpos_out = i;
            if (crep_out) *crep_out = r;
            return true;
        }
        off += span;
    }
    return false;
}

static int song_find_event_at(const mr_song_pat_t *p, uint16_t pos)
{
    for (uint8_t i = 0; i < p->event_count; i++) {
        const mr_song_event_t *e = &p->events[i];
        if (pos >= e->start && (uint32_t)pos < (uint32_t)e->start + e->len) {
            return (int)i;
        }
        if (e->start > pos) break;
    }
    return -1;
}

void mr_song_tick(mr_song_t *s, const transport_t *tr, uint32_t now_us)
{
    if (!tr) return;
    uint32_t now_tr = transport_ticks(tr, now_us);

    /* 0. Deferred release (stop, mode Off, a take starting). */
    if (s->release_pending) song_deactivate(s);

    /* 1. Handle Live Recording deadlines first. */
    if (s->rec_state == MR_SONG_REC_CUED) {
        if (!s->rec_wait_key && tr->playing && (int32_t)(now_tr - s->rec_origin_tr) >= 0) {
            song_rec_begin_now(s, s->rec_origin_tr);
        }
        s->was_tr_playing = tr->playing;
        return;
    }
    if (s->rec_state == MR_SONG_REC_RECORDING) {
        uint32_t end_tr = s->rec_origin_tr + (uint32_t)s->rec_len_ticks * MR_SONG_TICK_DIV;
        if ((int32_t)(now_tr - end_tr) >= 0) {
            mr_song_rec_stop(s, tr, now_us, true);
            /* Fall through so Beat 1 of the newly recorded loop starts right now if playing. */
        } else {
            s->was_tr_playing = tr->playing;
            return;
        }
    }

    /* 2. Inactive if stopped or OFF. */
    if (!tr->playing || s->mode == MR_SONG_OFF) {
        if (s->was_tr_playing && !tr->playing) {
            s->chain_done = false;
        }
        if (s->playing_active || s->active_lock_count || s->active_drum_override) song_deactivate(s);
        s->was_tr_playing = tr->playing;
        return;
    }

    /* Detect transport start edge or backward DAW seek. */
    bool started = !s->was_tr_playing;
    bool jumped = s->playing_active && ((int32_t)(now_tr - s->last_eval_tr) < 0);
    s->was_tr_playing = tr->playing;
    s->last_eval_tr = now_tr;
    if (started || jumped) {
        s->chain_done = false;
        s->dirty_eval = true;
    }

    /* 3. Resolve active pattern and song-tick offset. */
    uint8_t target_pat = s->active_pat < MR_SONG_MAX_PATTERNS ? s->active_pat : 0u;
    uint32_t pat_start_tr = 0;
    uint16_t pos = 0;

    if (s->mode == MR_SONG_CHAIN) {
        uint8_t cpos = 0, crep = 0;
        if (!song_resolve_chain(s, now_tr, &target_pat, &pat_start_tr, &pos, &cpos, &crep)) {
            if (s->playing_active || s->active_lock_count || s->active_drum_override) song_deactivate(s);
            if (!s->chain_done) s->rev++;
            s->chain_done = true;
            return;
        }
        if (target_pat != s->active_pat || cpos != s->chain_pos || crep != s->chain_rep) {
            s->active_pat = target_pat;
            s->chain_pos = cpos;
            s->chain_rep = crep;
            s->rev++;
        }
    } else {
        uint32_t len_tr = song_pat_len_tr(&s->bank.pats[target_pat]);
        bool pinned = s->origin_pinned && !started && !jumped;
        s->origin_pinned = false;
        if ((!s->playing_active && !pinned) || started || jumped) {
            s->pat_origin_tr = now_tr - (now_tr % len_tr);
        }
        for (int g = 0; g < 16; g++) {
            len_tr = song_pat_len_tr(&s->bank.pats[s->active_pat]);
            int32_t rel = (int32_t)(now_tr - s->pat_origin_tr);
            if (rel < 0) {
                s->pat_origin_tr = now_tr - (now_tr % len_tr);
                break;
            }
            if ((uint32_t)rel < len_tr) break;
            s->pat_origin_tr += len_tr;
            if (s->queued_pat < MR_SONG_MAX_PATTERNS) {
                s->active_pat = s->queued_pat;
                s->queued_pat = MR_SONG_NO_PAT;
                s->rev++;
            }
        }
        target_pat = s->active_pat;
        len_tr = song_pat_len_tr(&s->bank.pats[target_pat]);
        if ((uint32_t)(now_tr - s->pat_origin_tr) >= len_tr) {
            s->pat_origin_tr = now_tr - (now_tr % len_tr);
        }
        pat_start_tr = s->pat_origin_tr;
        pos = (uint16_t)((now_tr - pat_start_tr) / MR_SONG_TICK_DIV);
    }

    s->play_pos = pos;

    /* 4. Apply pattern's P-Locks BEFORE firing its first chord so Beat 1 uses the new groove. */
    if (s->applied_pat != target_pat || s->locks_dirty || s->relock) {
        song_sync_locks(s, target_pat);
    }

    /* 5. Inject active chord event (or silence on a rest). An edit only re-sends the chord if
     * the one playing now changed (re-sending restarts arps). */
    const mr_song_pat_t *p = &s->bank.pats[target_pat];
    int ev_idx = song_find_event_at(p, pos);
    uint32_t ev_uid = ev_idx >= 0 ? (pat_start_tr + (uint32_t)p->events[ev_idx].start * MR_SONG_TICK_DIV)
                                  : 0xFFFFFFFFu;
    mr_song_event_t ev;
    if (ev_idx >= 0) {
        ev = p->events[ev_idx];
        ev.start = ev.len = 0; /* the chord, not where it sits */
    } else {
        memset(&ev, 0, sizeof ev);
    }
    bool changed = ev_uid != s->applied_ev_uid || memcmp(&ev, &s->applied_ev, sizeof ev) != 0;
    if (!s->playing_active || s->reharm || changed) {
        s->playing_active = true;
        s->reharm = false;
        s->applied_ev_uid = ev_uid;
        s->applied_ev = ev;
        if (s->host.set_harmony) {
            if (ev_idx >= 0) {
                chord_harmony_t h;
                mr_song_event_to_harmony(&ev, &h);
                s->host.set_harmony(s->host.ctx, &h);
            } else {
                s->host.set_harmony(s->host.ctx, NULL);
            }
        }
    }
    s->dirty_eval = false;
}

bool mr_song_next_due(const mr_song_t *s, const transport_t *tr, uint32_t now_us, uint32_t *due_us)
{
    if (!tr || !due_us) return false;
    if (s->release_pending) {
        *due_us = now_us;
        return true;
    }
    if (s->rec_state == MR_SONG_REC_CUED) {
        if (!s->rec_wait_key && tr->playing) {
            *due_us = transport_time_of(tr, s->rec_origin_tr);
            return true;
        }
        return false;
    }
    if (s->rec_state == MR_SONG_REC_RECORDING) {
        uint32_t end_tr = s->rec_origin_tr + (uint32_t)s->rec_len_ticks * MR_SONG_TICK_DIV;
        *due_us = transport_time_of(tr, end_tr);
        return true;
    }
    if (!tr->playing || s->mode == MR_SONG_OFF || s->chain_done) return false;
    if (!s->playing_active || s->dirty_eval || s->locks_dirty || s->relock || s->reharm) {
        *due_us = now_us;
        return true;
    }

    uint32_t now_tr = transport_ticks(tr, now_us);
    uint8_t pat_idx = s->active_pat < MR_SONG_MAX_PATTERNS ? s->active_pat : 0u;
    uint32_t pat_start_tr = s->pat_origin_tr;
    uint16_t pos = 0;

    if (s->mode == MR_SONG_CHAIN) {
        if (!song_resolve_chain(s, now_tr, &pat_idx, &pat_start_tr, &pos, NULL, NULL)) {
            *due_us = now_us;
            return true;
        }
    } else {
        uint32_t len_tr = song_pat_len_tr(&s->bank.pats[pat_idx]);
        int32_t rel = (int32_t)(now_tr - pat_start_tr);
        if (rel < 0 || (uint32_t)rel >= len_tr) {
            *due_us = now_us;
            return true;
        }
        pos = (uint16_t)((uint32_t)rel / MR_SONG_TICK_DIV);
    }

    const mr_song_pat_t *p = &s->bank.pats[pat_idx];
    uint16_t next_song = p->length ? p->length : (uint16_t)(4u * MR_SONG_BAR_TICKS);
    for (uint8_t i = 0; i < p->event_count; i++) {
        const mr_song_event_t *e = &p->events[i];
        if (e->start > pos && e->start < next_song) {
            next_song = e->start;
        }
        uint32_t end = (uint32_t)e->start + e->len;
        if (end > pos && end < next_song) {
            next_song = (uint16_t)end;
        }
    }
    uint32_t next_tr = pat_start_tr + (uint32_t)next_song * MR_SONG_TICK_DIV;
    *due_us = transport_time_of(tr, next_tr);
    return true;
}

/* ---- Binary & Chunked SysEx Serialization ---------------------------------- */

static bool song_put(uint8_t *buf, size_t cap, size_t *len, uint8_t b)
{
    if (*len >= cap) return false;
    buf[(*len)++] = b;
    return true;
}

static bool song_put16(uint8_t *buf, size_t cap, size_t *len, uint16_t v)
{
    return song_put(buf, cap, len, (uint8_t)(v & 0xFFu)) && song_put(buf, cap, len, (uint8_t)(v >> 8));
}

size_t mr_song_write_pat(const mr_song_pat_t *p, uint8_t *buf, size_t cap)
{
    size_t n = 0;
    if (!song_put(buf, cap, &n, 'S') || !song_put(buf, cap, &n, 'P') || !song_put(buf, cap, &n, MR_SONG_BANK_VER)) {
        return 0;
    }
    uint8_t ec = p->event_count > MR_SONG_PAT_EVENTS ? MR_SONG_PAT_EVENTS : p->event_count;
    uint8_t lc = p->lock_count > MR_SONG_PAT_LOCKS ? MR_SONG_PAT_LOCKS : p->lock_count;
    if (!song_put16(buf, cap, &n, p->length) || !song_put(buf, cap, &n, ec) || !song_put(buf, cap, &n, lc) ||
        !song_put(buf, cap, &n, p->has_drum_mute) || !song_put16(buf, cap, &n, p->drum_mute_mask)) {
        return 0;
    }
    for (uint8_t i = 0; i < ec; i++) {
        const mr_song_event_t *e = &p->events[i];
        if (!song_put16(buf, cap, &n, e->start) || !song_put16(buf, cap, &n, e->len) ||
            !song_put(buf, cap, &n, e->root) || !song_put(buf, cap, &n, e->vel) ||
            !song_put(buf, cap, &n, (uint8_t)e->inv) || !song_put(buf, cap, &n, e->count) ||
            !song_put(buf, cap, &n, e->iv[0]) || !song_put(buf, cap, &n, e->iv[1]) ||
            !song_put(buf, cap, &n, e->iv[2])) {
            return 0;
        }
    }
    for (uint8_t i = 0; i < lc; i++) {
        if (!song_put16(buf, cap, &n, p->locks[i].param_id) || !song_put(buf, cap, &n, p->locks[i].value)) {
            return 0;
        }
    }
    return n;
}

bool mr_song_read_pat(mr_song_pat_t *p, const uint8_t *buf, size_t len)
{
    if (len < 10u || buf[0] != 'S' || buf[1] != 'P' || buf[2] < 1u) return false;
    memset(p, 0, sizeof *p);
    size_t i = 3u;
    p->length = (uint16_t)(buf[i] | ((uint16_t)buf[i + 1u] << 8));
    i += 2u;
    uint8_t ec = buf[i++];
    uint8_t lc = buf[i++];
    p->has_drum_mute = buf[i++] ? 1u : 0u;
    p->drum_mute_mask = (uint16_t)((buf[i] | ((uint16_t)buf[i + 1u] << 8)) & 0x7FFu);
    i += 2u;
    if (i + (size_t)ec * 11u + (size_t)lc * 3u > len) return false;
    uint8_t kept = 0;
    for (uint8_t k = 0; k < ec; k++) {
        mr_song_event_t e = {0};
        e.start = (uint16_t)(buf[i] | ((uint16_t)buf[i + 1u] << 8));
        e.len = (uint16_t)(buf[i + 2u] | ((uint16_t)buf[i + 3u] << 8));
        e.root = buf[i + 4u] & 0x7Fu;
        e.vel = buf[i + 5u];
        e.inv = (int8_t)buf[i + 6u];
        e.count = buf[i + 7u];
        e.iv[0] = buf[i + 8u];
        e.iv[1] = buf[i + 9u];
        e.iv[2] = buf[i + 10u];
        i += 11u;
        if (kept < MR_SONG_PAT_EVENTS) p->events[kept++] = e;
    }
    p->event_count = kept;
    uint8_t lkept = 0;
    for (uint8_t k = 0; k < lc; k++) {
        uint16_t id = (uint16_t)(buf[i] | ((uint16_t)buf[i + 1u] << 8));
        uint8_t val = buf[i + 2u];
        i += 3u;
        if (lkept < MR_SONG_PAT_LOCKS) {
            p->locks[lkept].param_id = id;
            p->locks[lkept].value = val;
            lkept++;
        }
    }
    p->lock_count = lkept;
    song_sanitize_pat(p);
    song_sort_and_trim(p);
    return true;
}

size_t mr_song_write_chain(const mr_song_bank_t *b, uint8_t *buf, size_t cap)
{
    size_t n = 0;
    uint8_t cl = b->chain_len > MR_SONG_CHAIN_MAX ? MR_SONG_CHAIN_MAX : b->chain_len;
    if (!song_put(buf, cap, &n, 'S') || !song_put(buf, cap, &n, 'C') || !song_put(buf, cap, &n, MR_SONG_BANK_VER) ||
        !song_put(buf, cap, &n, cl) || !song_put(buf, cap, &n, b->chain_loop) ||
        !song_put(buf, cap, &n, b->solo_port) || !song_put(buf, cap, &n, b->solo_ch) ||
        !song_put(buf, cap, &n, b->rec_bars) || !song_put(buf, cap, &n, b->rec_quantize)) {
        return 0;
    }
    for (uint8_t i = 0; i < cl; i++) {
        if (!song_put(buf, cap, &n, b->chain[i].pat) || !song_put(buf, cap, &n, b->chain[i].repeats)) {
            return 0;
        }
    }
    return n;
}

bool mr_song_read_chain(mr_song_bank_t *b, const uint8_t *buf, size_t len)
{
    if (len < 9u || buf[0] != 'S' || buf[1] != 'C' || buf[2] < 1u) return false;
    uint8_t cl = buf[3];
    if (9u + (size_t)cl * 2u > len) return false;
    b->chain_loop = buf[4] ? 1u : 0u;
    b->solo_port = buf[5] <= APP_MAX_PORTS ? buf[5] : 1u;
    b->solo_ch = buf[6] & 0x0Fu;
    b->rec_bars = (buf[7] >= 1u && buf[7] <= MR_SONG_MAX_BARS) ? buf[7] : 4u;
    b->rec_quantize = buf[8] < MR_SONG_NUM_QUANTS ? buf[8] : MR_SONG_Q_1_16;
    uint8_t kept = 0;
    for (uint8_t i = 0; i < cl; i++) {
        uint8_t pat = buf[9u + i * 2u];
        uint8_t rep = buf[9u + i * 2u + 1u];
        if (pat >= MR_SONG_MAX_PATTERNS) continue; /* FM-1 drops pats >= 8 cleanly */
        if (rep == 0) rep = 1;
        if (rep > 16u) rep = 16u;
        if (kept < MR_SONG_CHAIN_MAX) {
            b->chain[kept].pat = pat;
            b->chain[kept].repeats = rep;
            kept++;
        }
    }
    b->chain_len = kept;
    return true;
}

/* 7-bit packing (same wire encoding as settings.c: 1 high-bit byte + up to 7 data bytes). */
static size_t song_pack7(const uint8_t *in, size_t n, uint8_t *out)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 7u) {
        size_t g = n - i < 7u ? n - i : 7u;
        uint8_t hi = 0;
        for (size_t k = 0; k < g; k++) {
            if (in[i + k] & 0x80u) hi |= (uint8_t)(1u << k);
        }
        out[o++] = hi;
        for (size_t k = 0; k < g; k++) out[o++] = in[i + k] & 0x7Fu;
    }
    return o;
}

static bool song_unpack7(const uint8_t *in, size_t n, uint8_t *out, size_t cap, size_t *out_len)
{
    size_t o = 0;
    for (size_t i = 0; i < n;) {
        uint8_t hi = in[i++];
        if (hi & 0x80u) return false;
        size_t g = n - i < 7u ? n - i : 7u;
        if (g == 0) return false;
        for (size_t k = 0; k < g; k++) {
            uint8_t b = in[i++];
            if ((b & 0x80u) || o >= cap) return false;
            out[o++] = (uint8_t)(b | ((hi & (1u << k)) ? 0x80u : 0u));
        }
    }
    *out_len = o;
    return true;
}

static size_t song_emit_chunked(uint8_t cmd, int pat, const uint8_t *blob, size_t n, uint8_t *out, size_t cap)
{
    uint8_t chunks = (uint8_t)((n + MR_SONG_SYSEX_CHUNK - 1u) / MR_SONG_SYSEX_CHUNK);
    if (chunks == 0) chunks = 1;
    size_t o = 0;
    for (uint8_t c = 0; c < chunks; c++) {
        size_t from = (size_t)c * MR_SONG_SYSEX_CHUNK;
        size_t k = n - from < MR_SONG_SYSEX_CHUNK ? n - from : MR_SONG_SYSEX_CHUNK;
        size_t hdr = pat >= 0 ? 8u : 7u;
        size_t need = hdr + (k * 8u + 6u) / 7u + 1u;
        if (o + need > cap) return 0;
        out[o++] = MIDI_SYSEX_START;
        out[o++] = SETTINGS_SYSEX_ID;
        out[o++] = 'M';
        out[o++] = 'R';
        out[o++] = cmd;
        if (pat >= 0) out[o++] = (uint8_t)(pat & 0x7Fu);
        out[o++] = c;
        out[o++] = chunks;
        o += song_pack7(blob + from, k, out + o);
        out[o++] = MIDI_SYSEX_END;
    }
    return o;
}

size_t mr_song_to_sysex(const mr_song_bank_t *b, uint8_t *out, size_t cap)
{
    uint8_t blob[MR_SONG_PAT_BLOB_MAX > MR_SONG_CHAIN_BLOB_MAX ? MR_SONG_PAT_BLOB_MAX : MR_SONG_CHAIN_BLOB_MAX];
    size_t o = 0;
    for (uint8_t p = 0; p < MR_SONG_MAX_PATTERNS; p++) {
        size_t n = mr_song_write_pat(&b->pats[p], blob, sizeof blob);
        if (n == 0) return 0;
        size_t w = song_emit_chunked(MR_SONG_SYSEX_PAT, (int)p, blob, n, out + o, cap - o);
        if (w == 0) return 0;
        o += w;
    }
    size_t cn = mr_song_write_chain(b, blob, sizeof blob);
    if (cn == 0) return 0;
    size_t cw = song_emit_chunked(MR_SONG_SYSEX_CHAIN, -1, blob, cn, out + o, cap - o);
    if (cw == 0) return 0;
    return o + cw;
}

bool mr_song_sysex_rx(mr_song_t *s, const uint8_t *msg, size_t len)
{
    if (!msg || len < 9u || msg[0] != MIDI_SYSEX_START || msg[len - 1u] != MIDI_SYSEX_END ||
        msg[1] != SETTINGS_SYSEX_ID || msg[2] != 'M' || msg[3] != 'R') {
        return false;
    }
    uint8_t cmd = msg[4];
    if (cmd != MR_SONG_SYSEX_PAT && cmd != MR_SONG_SYSEX_CHAIN) return false;

    uint8_t pat = 0, chunk = 0, count = 0;
    size_t pay_off = 0;
    if (cmd == MR_SONG_SYSEX_PAT) {
        if (len < 10u) return true;
        pat = msg[5];
        chunk = msg[6];
        count = msg[7];
        pay_off = 8u;
        if (pat >= MR_SONG_MAX_PATTERNS) return true; /* e.g. pats 8..15 sent to 8-pat FM-1: ignore */
    } else {
        chunk = msg[5];
        count = msg[6];
        pay_off = 7u;
    }
    if (count == 0 || chunk >= count) {
        s->rx.next = 0;
        return true;
    }
    uint8_t data[MR_SONG_SYSEX_CHUNK];
    size_t n = 0;
    if (!song_unpack7(msg + pay_off, len - pay_off - 1u, data, sizeof data, &n)) {
        s->rx.next = 0;
        return true;
    }
    if (chunk == 0) {
        s->rx.cmd = cmd;
        s->rx.pat = pat;
        s->rx.len = 0;
        s->rx.next = 0;
    } else if (s->rx.cmd != cmd || (cmd == MR_SONG_SYSEX_PAT && s->rx.pat != pat) || s->rx.next != chunk) {
        s->rx.next = 0;
        return true;
    }
    if (s->rx.len + n > sizeof s->rx.buf) {
        s->rx.next = 0;
        return true;
    }
    memcpy(s->rx.buf + s->rx.len, data, n);
    s->rx.len = (uint16_t)(s->rx.len + n);
    s->rx.next = (uint8_t)(chunk + 1u);
    if (s->rx.next < count) return true;
    s->rx.next = 0;

    if (cmd == MR_SONG_SYSEX_PAT) {
        mr_song_pat_t parsed;
        if (mr_song_read_pat(&parsed, s->rx.buf, s->rx.len)) {
            s->bank.pats[pat] = parsed;
            s->dirty_eval = true;
            s->locks_dirty = true;
            s->rev++;
            s->sysex_applied++;
        }
    } else {
        if (mr_song_read_chain(&s->bank, s->rx.buf, s->rx.len)) {
            s->chain_done = false;
            s->locks_dirty = true;
            s->dirty_eval = true;
            s->rev++;
            s->sysex_applied++;
        }
    }
    return true;
}
