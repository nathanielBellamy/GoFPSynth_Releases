/* gf_seq.c - see gf_seq.h. */
#include "gf_seq.h"

#include <math.h>
#include <string.h>

const float gf_seq_scale_mult[GF_NUM_SCALES] = {2.f, 1.5f, 1.f, 0.75f, 0.5f, 0.25f, 0.125f};
const char *const gf_seq_scale_names[GF_NUM_SCALES] = {"2x", "3/2x", "1x", "3/4x", "1/2x", "1/4x", "1/8x"};
const float gf_seq_rrate[GF_NUM_RRATES] = {1.f, 2.f, 3.f, 4.f, 6.f, 8.f, 12.f, 16.f};
const char *const gf_seq_rrate_names[GF_NUM_RRATES] = {"1/1", "1/2", "1/3", "1/4", "1/6", "1/8", "1/12", "1/16"};

/* ---- small helpers --------------------------------------------------------------------------- */
static uint32_t hash3(uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
    h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12, h *= 0x297A2D39u, h ^= h >> 15;
    return h ? h : 1u;
}
static uint32_t xs(uint32_t *s)
{
    uint32_t x = *s ? *s : 0x9E3779B9u;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return *s = x;
}
static double uni(uint32_t *s) { return (double)(xs(s) >> 8) / 16777216.0; } /* 0..1 */
static double bi(uint32_t *s) { return uni(s) * 2.0 - 1.0; }
static uint8_t clamp_vel(double v) { return (uint8_t)(v < 1 ? 1 : v > 127 ? 127 : (int)(v + 0.5)); }

bool gf_seq_cond_ab(uint8_t cond, uint8_t *a, uint8_t *b)
{
    if (cond < GF_COND_AB || cond >= GF_NUM_CONDS) return false;
    int k = cond - GF_COND_AB;
    for (int bb = 2; bb <= 8; bb++) {
        if (k < bb) {
            *a = (uint8_t)(k + 1);
            *b = (uint8_t)bb;
            return true;
        }
        k -= bb;
    }
    return false;
}

/* ---- data ------------------------------------------------------------------------------------ */
gf_seq_step_t gf_seq_step_default(void)
{
    gf_seq_step_t s;
    memset(&s, 0, sizeof s);
    s.vel = 100;
    s.prob = 100;
    return s;
}

static gf_seq_track_t track_default(void)
{
    gf_seq_track_t t;
    memset(&t, 0, sizeof t);
    t.length = 16;
    t.scale = GF_SCALE_1X;
    return t;
}

void gf_seq_pattern_clear(gf_seq_pattern_t *p)
{
    gf_seq_step_t s = gf_seq_step_default();
    for (int t = 0; t < GF_SEQ_TRACKS; t++) {
        p->trk[t] = track_default();
        for (int k = 0; k < GF_SEQ_STEPS; k++) p->step[t][k] = s;
    }
    p->nlocks = 0;
    p->master = 0;
    p->pad = 0;
}

void gf_seq_data_init(gf_seq_data_t *d)
{
    for (int i = 0; i < GF_SEQ_PATTERNS; i++) gf_seq_pattern_clear(&d->pat[i]);
    memset(d->chain, 0, sizeof d->chain);
    d->chain_len = 0;
    memset(d->pad, 0, sizeof d->pad);
}

bool gf_seq_pattern_empty(const gf_seq_pattern_t *p)
{
    if (p->nlocks || p->master) return false;
    gf_seq_track_t def = track_default();
    gf_seq_step_t sd = gf_seq_step_default();
    for (int t = 0; t < GF_SEQ_TRACKS; t++) {
        if (memcmp(&p->trk[t], &def, sizeof def) != 0) return false;
        for (int k = 0; k < GF_SEQ_STEPS; k++)
            if (memcmp(&p->step[t][k], &sd, sizeof sd) != 0) return false;
    }
    return true;
}

static uint32_t lock_key(uint8_t track, uint8_t step, uint16_t target)
{
    return (uint32_t)track << 24 | (uint32_t)step << 16 | target;
}

/* The first lock with key >= k. */
static uint16_t lock_find(const gf_seq_pattern_t *p, uint32_t k)
{
    uint16_t lo = 0, hi = p->nlocks;
    while (lo < hi) {
        uint16_t mid = (uint16_t)((lo + hi) / 2);
        const gf_seq_lock_t *l = &p->locks[mid];
        if (lock_key(l->track, l->step, l->target) < k) lo = (uint16_t)(mid + 1);
        else hi = mid;
    }
    return lo;
}

uint16_t gf_seq_locks_at(const gf_seq_pattern_t *p, uint8_t track, uint8_t step, uint16_t *first)
{
    uint16_t i = lock_find(p, lock_key(track, step, 0)), n = 0;
    *first = i;
    while (i + n < p->nlocks && p->locks[i + n].track == track && p->locks[i + n].step == step) n++;
    return n;
}

bool gf_seq_lock_get(const gf_seq_pattern_t *p, uint8_t track, uint8_t step, uint16_t target, uint16_t *value)
{
    uint16_t i = lock_find(p, lock_key(track, step, target));
    if (i < p->nlocks && p->locks[i].track == track && p->locks[i].step == step && p->locks[i].target == target) {
        *value = p->locks[i].value;
        return true;
    }
    return false;
}

static void lock_set(gf_seq_pattern_t *p, uint8_t track, uint8_t step, uint16_t target, uint16_t value)
{
    if (track >= GF_SEQ_TRACKS || step >= GF_SEQ_STEPS) return;
    uint32_t k = lock_key(track, step, target);
    uint16_t i = lock_find(p, k);
    if (i < p->nlocks && lock_key(p->locks[i].track, p->locks[i].step, p->locks[i].target) == k) {
        p->locks[i].value = value;
        return;
    }
    if (p->nlocks >= GF_SEQ_LOCKS) return; /* full: the lock is dropped */
    memmove(&p->locks[i + 1], &p->locks[i], (size_t)(p->nlocks - i) * sizeof p->locks[0]);
    p->locks[i] = (gf_seq_lock_t){track, step, target, value};
    p->nlocks++;
}

/* Remove the locks matching (track, step (0xFF any), target (0xFFFF any)). */
static void lock_remove(gf_seq_pattern_t *p, uint8_t track, uint8_t step, uint16_t target)
{
    uint16_t w = 0;
    for (uint16_t i = 0; i < p->nlocks; i++) {
        const gf_seq_lock_t *l = &p->locks[i];
        bool match = l->track == track && (step == 0xFF || l->step == step) && (target == 0xFFFF || l->target == target);
        if (!match) p->locks[w++] = *l;
    }
    p->nlocks = w;
}

static void lock_sort(gf_seq_pattern_t *p)
{
    for (uint16_t i = 1; i < p->nlocks; i++) { /* insertion sort: few locks move at once */
        gf_seq_lock_t l = p->locks[i];
        uint32_t k = lock_key(l.track, l.step, l.target);
        uint16_t j = i;
        for (; j > 0 && lock_key(p->locks[j - 1].track, p->locks[j - 1].step, p->locks[j - 1].target) > k; j--)
            p->locks[j] = p->locks[j - 1];
        p->locks[j] = l;
    }
}

bool gf_seq_euclid_hit(const gf_seq_track_t *t, uint8_t step)
{
    uint32_t n = t->length ? t->length : 16, p = t->pulses;
    if (!p) return false;
    if (p > n) p = n;
    uint32_t i = (step % n + n - t->rotate % n) % n;
    return (i * p) % n < p;
}

double gf_seq_step_beats(const gf_seq_track_t *t)
{
    uint8_t sc = t->scale < GF_NUM_SCALES ? t->scale : GF_SCALE_1X;
    return 0.25 / gf_seq_scale_mult[sc];
}

static bool track_used(const gf_seq_pattern_t *p, int t)
{
    if (p->trk[t].pulses || p->trk[t].density > 0) return true;
    for (int k = 0; k < p->trk[t].length && k < GF_SEQ_STEPS; k++)
        if (p->step[t][k].flags & (GF_STEP_TRIG | GF_STEP_LOCK)) return true;
    return false;
}

double gf_seq_pattern_beats(const gf_seq_pattern_t *p)
{
    if (p->master) return p->master * 0.25;
    double longest = 0;
    for (int t = 0; t < GF_SEQ_TRACKS; t++) {
        if (!track_used(p, t)) continue;
        double b = gf_seq_step_beats(&p->trk[t]) * (p->trk[t].length ? p->trk[t].length : 16);
        if (b > longest) longest = b;
    }
    return longest > 0 ? longest : 4.0;
}

/* ---- commands -------------------------------------------------------------------------------- */
void gf_seq_cmd_simple(uint8_t *cmd, uint8_t op, uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    memset(cmd, 0, GF_SEQ_CMD);
    cmd[0] = op, cmd[1] = a, cmd[2] = b, cmd[3] = c, cmd[4] = d;
}

void gf_seq_cmd_step(uint8_t *cmd, uint8_t pat, uint8_t track, uint8_t step, const gf_seq_step_t *s)
{
    gf_seq_cmd_simple(cmd, GF_SEQ_OP_STEP, pat, track, step, 0);
    memcpy(cmd + 4, s, sizeof *s);
}

void gf_seq_cmd_track(uint8_t *cmd, uint8_t pat, uint8_t track, const gf_seq_track_t *t)
{
    gf_seq_cmd_simple(cmd, GF_SEQ_OP_TRACK, pat, track, 0, 0);
    memcpy(cmd + 4, t, sizeof *t);
}

void gf_seq_cmd_lock(uint8_t *cmd, uint8_t pat, uint8_t track, uint8_t step, uint16_t target, uint16_t value)
{
    gf_seq_cmd_simple(cmd, GF_SEQ_OP_LOCK, pat, track, step, 0);
    memcpy(cmd + 4, &target, 2);
    memcpy(cmd + 6, &value, 2);
}

void gf_seq_cmd_unlock(uint8_t *cmd, uint8_t pat, uint8_t track, uint8_t step, uint16_t target)
{
    gf_seq_cmd_simple(cmd, GF_SEQ_OP_UNLOCK, pat, track, step, 0);
    memcpy(cmd + 4, &target, 2);
}

static void clear_track(gf_seq_pattern_t *p, uint8_t t)
{
    gf_seq_step_t s = gf_seq_step_default();
    for (int k = 0; k < GF_SEQ_STEPS; k++) p->step[t][k] = s;
    lock_remove(p, t, 0xFF, 0xFFFF);
}

static void copy_track(gf_seq_pattern_t *dst, uint8_t dt, const gf_seq_pattern_t *src, uint8_t st)
{
    gf_seq_lock_t tmp[GF_SEQ_STEPS * 4];
    uint16_t n = 0;
    for (uint16_t i = 0; i < src->nlocks && n < sizeof tmp / sizeof tmp[0]; i++)
        if (src->locks[i].track == st) tmp[n++] = src->locks[i];
    gf_seq_track_t trk = src->trk[st];
    gf_seq_step_t steps[GF_SEQ_STEPS];
    memcpy(steps, src->step[st], sizeof steps);
    clear_track(dst, dt);
    dst->trk[dt] = trk;
    memcpy(dst->step[dt], steps, sizeof steps);
    for (uint16_t i = 0; i < n; i++) lock_set(dst, dt, tmp[i].step, tmp[i].target, tmp[i].value);
}

static void shift_track(gf_seq_pattern_t *p, uint8_t t, int by)
{
    int n = p->trk[t].length ? p->trk[t].length : 16;
    if (n > GF_SEQ_STEPS) n = GF_SEQ_STEPS;
    by = ((by % n) + n) % n;
    if (!by) return;
    gf_seq_step_t tmp[GF_SEQ_STEPS];
    for (int k = 0; k < n; k++) tmp[(k + by) % n] = p->step[t][k];
    memcpy(p->step[t], tmp, (size_t)n * sizeof tmp[0]);
    for (uint16_t i = 0; i < p->nlocks; i++)
        if (p->locks[i].track == t && p->locks[i].step < n) p->locks[i].step = (uint8_t)((p->locks[i].step + by) % n);
    lock_sort(p);
}

/* A variation written into the steps (deterministic: the same seed gives the same result). */
static void mutate(gf_seq_pattern_t *p, uint8_t t, uint8_t seed, uint8_t amount)
{
    uint32_t r = hash3(seed, t, 0x6D757461u);
    double a = amount / 100.0;
    int n = p->trk[t].length ? p->trk[t].length : 16;
    for (int k = 0; k < n && k < GF_SEQ_STEPS; k++) {
        gf_seq_step_t *s = &p->step[t][k];
        double x = uni(&r), y = uni(&r), z = uni(&r), w = bi(&r);
        if (s->flags & GF_STEP_TRIG) {
            if (!(s->flags & GF_STEP_ACCENT) && x < a * 0.2) {
                s->flags &= (uint8_t)~GF_STEP_TRIG; /* drop */
                continue;
            }
            s->vel = clamp_vel(s->vel * (1.0 + w * a * 0.35));
            if (y < a * 0.15) s->retrig = (uint8_t)(2 + (int)(z * 2)), s->rrate = 1;
        } else if (x < a * 0.18) {
            gf_seq_step_t g = gf_seq_step_default();
            g.flags = GF_STEP_TRIG;
            g.vel = clamp_vel(40 + 50 * y);
            g.micro = (int8_t)(w * a * 6);
            *s = g;
        }
    }
}

void gf_seq_apply(gf_seq_data_t *d, const uint8_t *c)
{
    uint8_t op = c[0], pat = c[1];
    if (op != GF_SEQ_OP_CHAIN && op != GF_SEQ_OP_CHAIN_AT && pat >= GF_SEQ_PATTERNS) return;
    gf_seq_pattern_t *p = pat < GF_SEQ_PATTERNS ? &d->pat[pat] : NULL;
    uint8_t tr = c[2], sp = c[3];
    uint16_t target = 0, value = 0;
    switch (op) {
    case GF_SEQ_OP_STEP:
        if (tr < GF_SEQ_TRACKS && sp < GF_SEQ_STEPS) memcpy(&p->step[tr][sp], c + 4, sizeof(gf_seq_step_t));
        break;
    case GF_SEQ_OP_TRACK:
        if (tr < GF_SEQ_TRACKS) {
            gf_seq_track_t t;
            memcpy(&t, c + 4, sizeof t);
            if (t.length < 1) t.length = 1;
            if (t.length > GF_SEQ_STEPS) t.length = GF_SEQ_STEPS;
            if (t.scale >= GF_NUM_SCALES) t.scale = GF_SCALE_1X;
            if (t.pulses > t.length) t.pulses = t.length;
            if (t.role >= GF_NUM_ROLES) t.role = GF_ROLE_NONE;
            p->trk[tr] = t;
        }
        break;
    case GF_SEQ_OP_LOCK:
        memcpy(&target, c + 4, 2);
        memcpy(&value, c + 6, 2);
        lock_set(p, tr, sp, target, value);
        break;
    case GF_SEQ_OP_UNLOCK:
        memcpy(&target, c + 4, 2);
        if (tr < GF_SEQ_TRACKS) lock_remove(p, tr, sp, target);
        break;
    case GF_SEQ_OP_CLEAR_TRACK:
        if (tr < GF_SEQ_TRACKS) clear_track(p, tr);
        break;
    case GF_SEQ_OP_CLEAR_PAT: gf_seq_pattern_clear(p); break;
    case GF_SEQ_OP_COPY_PAT:
        if (tr < GF_SEQ_PATTERNS && tr != pat) d->pat[tr] = *p;
        break;
    case GF_SEQ_OP_COPY_TRACK: {
        uint8_t dp = c[3], dt = c[4];
        if (tr < GF_SEQ_TRACKS && dp < GF_SEQ_PATTERNS && dt < GF_SEQ_TRACKS && !(dp == pat && dt == tr))
            copy_track(&d->pat[dp], dt, p, tr);
        break;
    }
    case GF_SEQ_OP_CHAIN: {
        uint8_t len = c[1] > GF_SEQ_CHAIN ? GF_SEQ_CHAIN : c[1];
        d->chain_len = len;
        for (int i = 0; i < len && i < 12; i++) d->chain[i] = c[2 + i] < GF_SEQ_PATTERNS ? c[2 + i] : 0;
        break;
    }
    case GF_SEQ_OP_CHAIN_AT:
        if (c[1] < GF_SEQ_CHAIN && c[2] < GF_SEQ_PATTERNS) d->chain[c[1]] = c[2];
        break;
    case GF_SEQ_OP_MASTER: p->master = c[2]; break; /* 1/16 steps, up to 255 */
    case GF_SEQ_OP_SHIFT:
        if (tr < GF_SEQ_TRACKS) shift_track(p, tr, (int8_t)c[3]);
        break;
    case GF_SEQ_OP_MUTATE:
        if (tr < GF_SEQ_TRACKS) mutate(p, tr, c[3], c[4] > 100 ? 100 : c[4]);
        break;
    default: break;
    }
}

/* ---- serialization ----------------------------------------------------------------------------
 * "GS" 1, chain_len, chain[16], then per non-empty pattern: index, master, 32 x track (8 bytes),
 * u16 step count, (track, step, 12 bytes) each, u16 lock count, (track, step, u16, u16) each;
 * 0xFF ends it. Little-endian. */
typedef struct {
    uint8_t *b;
    size_t n, cap;
    bool ok;
} wr_t;
static void put(wr_t *w, const void *src, size_t n)
{
    if (w->n + n > w->cap) {
        w->ok = false;
        return;
    }
    memcpy(w->b + w->n, src, n);
    w->n += n;
}
static void put8(wr_t *w, uint8_t v) { put(w, &v, 1); }
static void put16(wr_t *w, uint16_t v)
{
    uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    put(w, b, 2);
}

size_t gf_seq_write(const gf_seq_data_t *d, uint8_t *buf, size_t cap)
{
    wr_t w = {buf, 0, cap, true};
    put8(&w, 'G'), put8(&w, 'S'), put8(&w, 1);
    put8(&w, d->chain_len);
    put(&w, d->chain, GF_SEQ_CHAIN);
    gf_seq_step_t sd = gf_seq_step_default();
    for (int i = 0; i < GF_SEQ_PATTERNS; i++) {
        const gf_seq_pattern_t *p = &d->pat[i];
        if (gf_seq_pattern_empty(p)) continue;
        put8(&w, (uint8_t)i);
        put8(&w, p->master);
        put8(&w, GF_SEQ_TRACKS);
        put(&w, p->trk, sizeof p->trk);
        uint16_t steps = 0;
        for (int t = 0; t < GF_SEQ_TRACKS; t++)
            for (int k = 0; k < GF_SEQ_STEPS; k++)
                if (memcmp(&p->step[t][k], &sd, sizeof sd) != 0) steps++;
        put16(&w, steps);
        for (int t = 0; t < GF_SEQ_TRACKS; t++)
            for (int k = 0; k < GF_SEQ_STEPS; k++)
                if (memcmp(&p->step[t][k], &sd, sizeof sd) != 0) {
                    put8(&w, (uint8_t)t), put8(&w, (uint8_t)k);
                    put(&w, &p->step[t][k], sizeof sd);
                }
        put16(&w, p->nlocks);
        for (uint16_t k = 0; k < p->nlocks; k++) {
            put8(&w, p->locks[k].track), put8(&w, p->locks[k].step);
            put16(&w, p->locks[k].target), put16(&w, p->locks[k].value);
        }
    }
    put8(&w, 0xFF);
    return w.ok ? w.n : 0;
}

typedef struct {
    const uint8_t *b;
    size_t n, len;
    bool ok;
} rd_t;
static void get(rd_t *r, void *dst, size_t n)
{
    if (r->n + n > r->len) {
        r->ok = false;
        memset(dst, 0, n);
        return;
    }
    memcpy(dst, r->b + r->n, n);
    r->n += n;
}
static uint8_t get8(rd_t *r)
{
    uint8_t v = 0;
    get(r, &v, 1);
    return v;
}
static uint16_t get16(rd_t *r)
{
    uint8_t b[2];
    get(r, b, 2);
    return (uint16_t)(b[0] | b[1] << 8);
}

bool gf_seq_read(gf_seq_data_t *d, const uint8_t *buf, size_t len)
{
    rd_t r = {buf, 0, len, true};
    if (get8(&r) != 'G' || get8(&r) != 'S' || get8(&r) < 1) return false;
    gf_seq_data_init(d);
    d->chain_len = get8(&r);
    get(&r, d->chain, GF_SEQ_CHAIN);
    if (d->chain_len > GF_SEQ_CHAIN) d->chain_len = GF_SEQ_CHAIN;
    for (int i = 0; i < GF_SEQ_CHAIN; i++)
        if (d->chain[i] >= GF_SEQ_PATTERNS) d->chain[i] = 0;
    while (r.ok) {
        uint8_t idx = get8(&r);
        if (!r.ok || idx == 0xFF) break;
        gf_seq_pattern_t scratch, *p = idx < GF_SEQ_PATTERNS ? &d->pat[idx] : &scratch; /* a bigger build's */
        gf_seq_pattern_clear(p);
        p->master = get8(&r);
        uint8_t tracks = get8(&r);
        for (int t = 0; t < tracks; t++) {
            gf_seq_track_t tk;
            get(&r, &tk, sizeof tk);
            if (t < GF_SEQ_TRACKS) {
                if (tk.length < 1) tk.length = 1;
                if (tk.length > GF_SEQ_STEPS) tk.length = GF_SEQ_STEPS;
                if (tk.scale >= GF_NUM_SCALES) tk.scale = GF_SCALE_1X;
                if (tk.pulses > tk.length) tk.pulses = tk.length;
                if (tk.role >= GF_NUM_ROLES) tk.role = GF_ROLE_NONE;
                p->trk[t] = tk;
            }
        }
        uint16_t steps = get16(&r);
        for (uint16_t k = 0; k < steps && r.ok; k++) {
            uint8_t t = get8(&r), s = get8(&r);
            gf_seq_step_t st;
            get(&r, &st, sizeof st);
            if (t < GF_SEQ_TRACKS && s < GF_SEQ_STEPS) p->step[t][s] = st;
        }
        uint16_t locks = get16(&r);
        for (uint16_t k = 0; k < locks && r.ok; k++) {
            uint8_t t = get8(&r), s = get8(&r);
            uint16_t target = get16(&r), value = get16(&r);
            lock_set(p, t, s, target, value);
        }
    }
    return r.ok;
}

/* ---- playing --------------------------------------------------------------------------------- */
void gf_seq_init(gf_seq_t *s)
{
    memset(s, 0, sizeof *s);
    s->queued = -1;
    s->swing = 0.5f;
}

void gf_seq_start(gf_seq_t *s, uint8_t pat, double origin)
{
    s->pat = pat < GF_SEQ_PATTERNS ? pat : 0;
    s->origin = origin;
    s->queued = -1;
    s->chain_pos = 0;
    memset(s->cond_last, 0, sizeof s->cond_last);
}

void gf_seq_queue(gf_seq_t *s, const gf_seq_data_t *d, uint8_t pat, bool now, double beat)
{
    (void)d;
    if (pat >= GF_SEQ_PATTERNS) return;
    if (now) {
        /* keep the place in the bar */
        double bar = floor((beat - s->origin) / 4.0) * 4.0;
        s->pat = pat;
        s->origin += bar;
        s->queued = -1;
    } else {
        s->queued = pat;
    }
}

bool gf_seq_fill_at(const gf_seq_t *s, double beat)
{
    if (s->fill) return true;
    if (!s->fill_every) return false;
    double bar = floor((beat - s->origin) / 4.0 + 1e-9);
    if (bar < 0) return false;
    return (long)bar % s->fill_every == s->fill_every - 1;
}

/* Where the steps of pattern `p` count from at beat b: the pattern's origin, or with a master
 * length, the start of the current master cycle. */
static double cycle_origin(const gf_seq_t *s, const gf_seq_pattern_t *p, double b)
{
    if (!p->master) return s->origin;
    double dur = gf_seq_pattern_beats(p);
    return s->origin + floor((b - s->origin) / dur + 1e-9) * dur;
}

typedef struct {
    gf_seq_t *s;
    const gf_seq_data_t *d;
    const gf_seq_pattern_t *p;
    gf_seq_emit_fn emit;
    void *ctx;
    bool switching; /* a pattern change at the end of this cycle (for LAST) */
} run_t;

static bool cond_ok(const run_t *r, uint8_t t, uint8_t cond, uint32_t loop, bool fill, bool last)
{
    uint8_t a, b;
    switch (cond) {
    case GF_COND_ALWAYS: return true;
    case GF_COND_FIRST: return loop == 0;
    case GF_COND_NOT_FIRST: return loop != 0;
    case GF_COND_FILL: return fill;
    case GF_COND_NOT_FILL: return !fill;
    case GF_COND_PRE: return r->s->cond_last[t];
    case GF_COND_NOT_PRE: return !r->s->cond_last[t];
    case GF_COND_NEI: return t > 0 && r->s->cond_last[t - 1];
    case GF_COND_NOT_NEI: return !(t > 0 && r->s->cond_last[t - 1]);
    case GF_COND_LAST: return last;
    default:
        if (gf_seq_cond_ab(cond, &a, &b)) return loop % b == (uint32_t)(a - 1);
        return true;
    }
}

static void emit_hits(const run_t *r, gf_seq_event_t e, uint8_t retrig, uint8_t rrate, int8_t rcurve, double L)
{
    if (retrig < 2) {
        r->emit(r->ctx, &e);
        return;
    }
    double spacing = L / gf_seq_rrate[rrate < GF_NUM_RRATES ? rrate : 0];
    double c = rcurve / 100.0, v0 = e.vel, t0 = e.time;
    if (e.gate > spacing * 0.9) e.gate = spacing * 0.9;
    for (uint8_t i = 0; i < retrig; i++) {
        double f = (double)i / (retrig - 1);
        double g = c >= 0 ? 1.0 - c * (1.0 - f) : 1.0 + c * f; /* fade in / out */
        e.time = t0 + i * spacing;
        e.vel = clamp_vel(v0 * (g < 0.05 ? 0.05 : g));
        e.hit = i;
        if (i > 0) e.flags &= (uint8_t)~GF_STEP_LOCK;
        r->emit(r->ctx, &e);
    }
}

/* Track t's steps with times in [a, e). */
static void run_track(const run_t *r, uint8_t t, double a, double e)
{
    const gf_seq_pattern_t *p = r->p;
    const gf_seq_track_t *tr = &p->trk[t];
    gf_seq_t *s = r->s;
    double L = gf_seq_step_beats(tr);
    int n = tr->length ? tr->length : 16;
    if (n > GF_SEQ_STEPS) n = GF_SEQ_STEPS;
    double org = cycle_origin(s, p, a), dur = gf_seq_pattern_beats(p);
    double cycle0 = s->origin + floor((a - s->origin) / dur + 1e-9) * dur;
    double swing = (2.0 * s->swing - 1.0) * L;
    long kmin = (long)floor((a - org) / L) - 1, kmax = (long)ceil((e - org) / L) + 1;
    if (kmin < 0) kmin = 0;
    bool muted = (s->mute >> t) & 1u;
    for (long k = kmin; k <= kmax; k++) {
        uint8_t step = (uint8_t)(k % n);
        uint32_t loop = (uint32_t)(k / n);
        const gf_seq_step_t *st = &p->step[t][step];
        double base = org + k * L + ((k & 1) ? swing : 0.0);
        double time = base + st->micro * L / 48.0;
        if (time < a - 1e-12 || time >= e - 1e-12) continue;
        bool fill = gf_seq_fill_at(s, base);
        bool last = (r->switching || p->master) && (double)(loop + 1) * n * L + org >= cycle0 + dur - 1e-6;
        uint32_t rng = hash3((uint32_t)tr->seed * 131u + t, loop, step);
        gf_seq_event_t ev;
        memset(&ev, 0, sizeof ev);
        ev.track = t, ev.step = step, ev.pat = s->pat;
        ev.time = time;
        ev.gate = st->len ? st->len * L / 8.0 : L * 0.5;
        ev.note = st->note;
        ev.flags = st->flags;
        bool manual = st->flags & GF_STEP_TRIG, lock_only = (st->flags & GF_STEP_LOCK) && !manual;
        bool hit = manual || gf_seq_euclid_hit(tr, step);
        uint8_t vel = manual ? st->vel : 100;
        uint8_t retrig = manual ? st->retrig : 0, rrate = st->rrate;
        int8_t rcurve = st->rcurve;
        bool added = false;
        s->playhead[t] = step;
        s->loops[t] = loop;
        if (muted) continue;
        /* density: thin out (not accents) / add ghost hits on empty steps */
        if (tr->density < 0 && hit && !(st->flags & GF_STEP_ACCENT) && uni(&rng) * 100 < -tr->density) hit = false;
        else if (tr->density > 0 && !hit && uni(&rng) * 100 < tr->density) {
            hit = added = true;
            vel = (uint8_t)(35 + uni(&rng) * 35);
            ev.flags = GF_STEP_TRIG;
        }
        /* generated fills */
        double inbar = fmod(base - s->origin, 4.0) / 4.0;
        if (inbar < 0) inbar += 1.0;
        double fs = s->fill_style / 100.0;
        if (fill && fs > 0) {
            switch (tr->role) {
            case GF_ROLE_KICK:
                if (inbar >= 0.75 && hit && uni(&rng) < fs) hit = false; /* drop out before the one */
                else if (inbar >= 0.9375 - 1e-9 && !hit && uni(&rng) < fs * 0.5) hit = added = true, vel = 110;
                break;
            case GF_ROLE_SNARE:
                if (inbar >= 0.5 && !hit && uni(&rng) < fs * (0.3 + 1.4 * (inbar - 0.5))) {
                    hit = added = true;
                    vel = (uint8_t)(40 + 80 * (inbar - 0.5) * 2);
                }
                if (inbar >= 0.75 && hit && uni(&rng) < fs) retrig = (uint8_t)(2 + (int)(fs * 3)), rrate = 1, rcurve = 60;
                break;
            case GF_ROLE_HAT:
                if (!hit && uni(&rng) < fs * 0.5) hit = added = true, vel = (uint8_t)(50 + uni(&rng) * 30);
                if (hit && uni(&rng) < fs * 0.3) retrig = 2, rrate = 1, rcurve = -40;
                break;
            case GF_ROLE_PERC:
                if (inbar >= 0.5 && !hit && uni(&rng) < fs * 0.6) {
                    hit = added = true;
                    vel = 90;
                    ev.note = (int8_t)(ev.note - (int)((inbar - 0.5) * 2 * 12 * fs)); /* falling toms */
                }
                break;
            case GF_ROLE_CYMBAL:
                hit = false; /* room for the crash on the one */
                break;
            default: break;
            }
        } else if (tr->role == GF_ROLE_CYMBAL && fs > 0 && inbar < 1e-6 && !hit && gf_seq_fill_at(s, base - 4.0) &&
                   !s->fill) {
            hit = added = true, vel = 112; /* the crash after a fill */
        }
        if (added) {
            ev.fill = true;
            ev.flags = (uint8_t)((ev.flags & GF_STEP_ACCENT) | GF_STEP_TRIG);
            ev.vel = vel;
            emit_hits(r, ev, retrig, rrate, rcurve, L);
            continue;
        }
        if (!hit && !lock_only) continue;
        /* conditions and chance (the step's own; euclid hits always) */
        if (manual && (st->cond != GF_COND_ALWAYS || st->prob < 100)) {
            bool ok = cond_ok(r, t, st->cond, loop, fill, last);
            ok = ok && (st->prob >= 100 || uni(&rng) * 100 < st->prob);
            if (st->cond != GF_COND_PRE && st->cond != GF_COND_NOT_PRE && st->cond != GF_COND_NEI &&
                st->cond != GF_COND_NOT_NEI)
                s->cond_last[t] = ok;
            if (!ok) continue;
        }
        if (lock_only) {
            ev.flags = GF_STEP_LOCK;
            ev.vel = 0;
            r->emit(r->ctx, &ev);
            continue;
        }
        if (!hit) continue;
        ev.flags |= GF_STEP_TRIG;
        /* variation: velocity, timing, the odd roll (the same every time for this loop) */
        double v = tr->variation / 100.0;
        if (v > 0) {
            vel = clamp_vel(vel * (1.0 + bi(&rng) * v * 0.35));
            ev.time += bi(&rng) * v * 0.06 * L;
            if (ev.time < a) ev.time = a;
            if (retrig < 2 && uni(&rng) < v * 0.12) retrig = 2, rrate = 1, rcurve = 0;
        }
        ev.vel = vel;
        emit_hits(r, ev, retrig, rrate, rcurve, L);
    }
}

void gf_seq_run(gf_seq_t *s, const gf_seq_data_t *d, double b0, double b1, gf_seq_emit_fn emit, void *ctx)
{
    for (int guard = 0; b0 < b1 && guard < 64; guard++) {
        const gf_seq_pattern_t *p = &d->pat[s->pat];
        double dur = gf_seq_pattern_beats(p);
        if (b0 < s->origin) { /* before the start (a locate backwards): play from the origin */
            if (b1 <= s->origin) return;
            b0 = s->origin;
        }
        double n = floor((b0 - s->origin) / dur + 1e-9);
        double end = s->origin + (n + 1) * dur; /* this cycle's end */
        bool switching = s->queued >= 0 || d->chain_len > 0;
        double e = (p->master || switching) && end < b1 ? end : b1;
        run_t r = {s, d, p, emit, ctx, switching};
        for (uint8_t t = 0; t < GF_SEQ_TRACKS; t++) run_track(&r, t, b0, e);
        if (e >= end - 1e-12 && switching) {
            if (s->queued >= 0) {
                s->pat = (uint8_t)s->queued;
                s->queued = -1;
                if (d->chain_len) s->chain_pos = 0;
            } else {
                s->chain_pos = (uint8_t)((s->chain_pos + 1) % d->chain_len);
                s->pat = d->chain[s->chain_pos];
            }
            s->origin = end;
            memset(s->cond_last, 0, sizeof s->cond_last);
        }
        b0 = e;
    }
}

void gf_seq_locate(const gf_seq_t *s, const gf_seq_data_t *d, uint8_t track, double beat, uint8_t *step,
                   int8_t *micro)
{
    const gf_seq_pattern_t *p = &d->pat[s->pat];
    const gf_seq_track_t *tr = &p->trk[track < GF_SEQ_TRACKS ? track : 0];
    double L = gf_seq_step_beats(tr), org = cycle_origin(s, p, beat);
    int n = tr->length ? tr->length : 16;
    double x = (beat - org) / L;
    long k = (long)floor(x + 0.5);
    if (k < 0) k = 0;
    double swing = (2.0 * s->swing - 1.0);
    if (k & 1) x -= swing; /* odd steps sit later */
    int m = (int)lround((x - (double)k) * 48.0);
    if (m > GF_SEQ_MICRO - 1) m = GF_SEQ_MICRO - 1;
    if (m < -(GF_SEQ_MICRO - 1)) m = -(GF_SEQ_MICRO - 1);
    *step = (uint8_t)(k % n);
    *micro = (int8_t)m;
}
