/* gf_mod.c - Audio-reactive modulation (gf_mod.h). */
#include "gf_mod.h"

#include <math.h>
#include <string.h>

#define GF_MOD_TWO_PI 6.28318531f

const char *const gf_mod_src_synth[GF_MOD_NSRC_SYNTH] = {
    "Off",    "In 1",    "In 2",    "In 3",    "In 4",    "Part 1",  "Part 2",  "Part 3",  "Part 4",  "Part 5",  "Part 6",
    "Part 7", "Part 8",  "Part 9",  "Part 10", "Part 11", "Part 12", "Part 13", "Part 14", "Part 15", "Part 16"};
const char *const gf_mod_src_drum[GF_MOD_NSRC_DRUM] = {
    "Off",      "In 1",     "In 2",     "In 3",     "In 4",     "Track 1",  "Track 2",  "Track 3",
    "Track 4",  "Track 5",  "Track 6",  "Track 7",  "Track 8",  "Track 9",  "Track 10", "Track 11",
    "Track 12", "Track 13", "Track 14", "Track 15", "Track 16", "Hit 1",    "Hit 2",    "Hit 3",
    "Hit 4",    "Hit 5",    "Hit 6",    "Hit 7",    "Hit 8",    "Hit 9",    "Hit 10",   "Hit 11",
    "Hit 12",   "Hit 13",   "Hit 14",   "Hit 15",   "Hit 16"};
const char *const gf_mod_band_names[GF_MOD_NBANDS] = {"Full", "Low", "Mid", "High"};
const char *const gf_out_names[GF_OUT_NAMES_COUNT] = {"Off", "Out 2", "Out 3", "Out 4", "Out 5", "Out 6", "Out 7", "Out 8"};

static inline float flush(float x) { return fabsf(x) < 1e-20f ? 0.f : x; }
static inline float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

void gf_mod_init(gf_mod_t *m, float sample_rate, uint32_t ctrl, const gf_param_table_t *t, const char *const *dests,
                 uint8_t ndests, const char *const *mdests, uint8_t nmdests)
{
    memset(m, 0, sizeof *m);
    if (sample_rate < 1000.f) sample_rate = 1000.f;
    m->sr = sample_rate;
    m->ctrl = ctrl ? ctrl : 1u;
    m->T = (float)m->ctrl / sample_rate;
    m->c_dc = 1.f - expf(-GF_MOD_TWO_PI * 20.f / sample_rate);
    m->c_lo = 1.f - expf(-GF_MOD_TWO_PI * 120.f / sample_rate);
    m->c_hi = 1.f - expf(-GF_MOD_TWO_PI * 4000.f / sample_rate);
    if (ndests > GF_MOD_MAX_DESTS) ndests = GF_MOD_MAX_DESTS;
    if (nmdests > GF_MOD_MAX_DESTS) nmdests = GF_MOD_MAX_DESTS;
    m->ndest[0] = ndests;
    m->ndest[1] = nmdests;
    for (uint8_t i = 0; i < ndests; i++) m->dest[0][i] = gf_param_by_key(t, dests[i]);
    for (uint8_t i = 0; i < nmdests; i++) m->dest[1][i] = gf_param_by_key(t, mdests[i]);
}

void gf_mod_audio_in(gf_mod_t *m, const float *const *in, uint32_t frames)
{
    if (!in) {
        memset(m->in, 0, sizeof m->in);
        m->in_len = m->in_read = m->in_pos = 0;
        return;
    }
    for (int i = 0; i < 2 * GF_MOD_INS; i++) m->in[i] = in[i];
    m->in_len = frames;
    m->in_read = m->in_pos = 0;
}

/* One sample into a detector: DC block, then bands, then peaks. */
static inline void det_sample(const gf_mod_t *m, gf_mod_det_t *d, float x)
{
    d->dc += (x - d->dc) * m->c_dc;
    float full = x - d->dc;
    d->lo1 += (full - d->lo1) * m->c_lo;
    d->lo2 += (d->lo1 - d->lo2) * m->c_lo;
    d->hi += (full - d->hi) * m->c_hi;
    float b[GF_MOD_NBANDS] = {fabsf(full), fabsf(d->lo2), fabsf(d->hi - d->lo2), fabsf(full - d->hi)};
    for (int k = 0; k < GF_MOD_NBANDS; k++)
        if (b[k] > d->pk[k]) d->pk[k] = b[k];
}

static void det_flush(gf_mod_det_t *d)
{
    d->dc = flush(d->dc), d->lo1 = flush(d->lo1), d->lo2 = flush(d->lo2), d->hi = flush(d->hi);
}

static void read_inputs(gf_mod_t *m, uint32_t until)
{
    if (until > m->in_len) until = m->in_len;
    if (until <= m->in_read) return;
    for (int k = 0; k < GF_MOD_INS; k++) {
        const float *l = m->in[2 * k], *r = m->in[2 * k + 1];
        if (!l && !r) continue;
        if (!l) l = r;
        if (!r) r = l;
        gf_mod_det_t *d = &m->det[k];
        for (uint32_t i = m->in_read; i < until; i++) {
            float x = 0.5f * (l[i] + r[i]);
            if (!(x == x) || fabsf(x) > 64.f) x = 0.f; /* NaN, garbage */
            det_sample(m, d, x);
        }
        det_flush(d);
    }
    m->in_read = until;
}

void gf_mod_audio_out(gf_mod_t *m, float *const *out, uint32_t frames)
{
    if (!out) {
        memset(m->out, 0, sizeof m->out);
        m->out_len = m->out_pos = 0;
        return;
    }
    for (int i = 0; i < 2 * GF_AUX_OUTS; i++) {
        m->out[i] = out[i];
        if (out[i]) memset(out[i], 0, frames * sizeof(float));
    }
    m->out_len = frames;
    m->out_pos = 0;
}

void gf_mod_tap(gf_mod_t *m, uint8_t part, const float *l, const float *r, uint32_t n)
{
    if (part >= GF_PARTS) return;
    gf_mod_feed(m, part, l, r, n);
    uint8_t k = m->copy[part];
    if (!k || m->out_pos >= m->out_len) return;
    if (n > m->out_len - m->out_pos) n = m->out_len - m->out_pos;
    float *ol = m->out[2 * (k - 1)], *or_ = m->out[2 * (k - 1) + 1];
    if (ol)
        for (uint32_t i = 0; i < n; i++) ol[m->out_pos + i] += l[i];
    if (or_)
        for (uint32_t i = 0; i < n; i++) or_[m->out_pos + i] += r[i];
}

void gf_mod_advance(gf_mod_t *m, uint32_t n)
{
    m->out_pos += n;
    m->in_pos += n;
    if (m->in_read < m->in_pos) read_inputs(m, m->in_pos);
}

void gf_mod_feed(gf_mod_t *m, uint8_t part, const float *l, const float *r, uint32_t n)
{
    if (part >= GF_PARTS || !gf_mod_wants(m, part)) return;
    gf_mod_det_t *d = &m->det[GF_MOD_INS + part];
    for (uint32_t i = 0; i < n; i++) det_sample(m, d, 0.5f * (l[i] + r[i]));
    det_flush(d);
}

void gf_mod_hit(gf_mod_t *m, uint8_t part, float vel)
{
    if (part < GF_PARTS && vel > m->hit[part]) m->hit[part] = vel;
}

static float coef(float T, float sec) { return sec <= T * 0.34f ? 1.f : 1.f - expf(-3.f * T / sec); }

void gf_mod_tick(gf_mod_t *m, const float *const rows[GF_PARTS + 1])
{
    uint32_t used = 0, active = 0;
    for (int p = 0; p <= GF_PARTS; p++) {
        const float *row = rows[p];
        float *off = m->off[p];
        uint8_t nd = m->ndest[p == GF_MOD_MASTER];
        memset(off, 0, sizeof m->off[p]);
        if (!row) continue;
        bool any = false;
        for (int k = 0; k < GF_MOD_SLOTS; k++) {
            const float *s = row + k * GF_MOD_ROWS;
            gf_mod_env_t *e = &m->env[p][k];
            int src = (int)s[GF_MOD_R_SOURCE];
            if (src <= GF_MOD_SRC_OFF || src >= GF_MOD_NSRC_DRUM) {
                e->env = 0.f, e->hold = 0;
                continue;
            }
            float x;
            if (src >= GF_MOD_SRC_HIT) { /* a trigger: held at its velocity for the attack */
                float h = m->hit[src - GF_MOD_SRC_HIT];
                if (h > 0.f) {
                    float ticks = ceilf(s[GF_MOD_R_ATTACK] / m->T);
                    e->hold = ticks < 1.f ? 1u : (uint32_t)ticks;
                    e->hv = h;
                }
                x = e->hold ? e->hv : 0.f;
                if (e->hold) e->hold--;
            } else {
                int di = src - GF_MOD_SRC_IN;
                int band = (int)s[GF_MOD_R_BAND];
                used |= 1u << di;
                float pk = m->det[di].pk[band < 0 || band >= GF_MOD_NBANDS ? 0 : band];
                float db = pk > 1e-9f ? 6.0205999f * log2f(pk) : -200.f;
                x = clampf((db - s[GF_MOD_R_THRESH]) * (1.f / GF_MOD_RANGE_DB), 0.f, 1.f);
            }
            float at = s[GF_MOD_R_ATTACK], rt = s[GF_MOD_R_RELEASE];
            if (at != e->att_s) e->att_s = at, e->att = coef(m->T, at);
            if (rt != e->rel_s) e->rel_s = rt, e->rel = coef(m->T, rt);
            e->env += (x - e->env) * (x > e->env ? e->att : e->rel);
            e->env = e->env < 1e-6f ? 0.f : e->env;
            int d = (int)s[GF_MOD_R_DEST];
            float a = s[GF_MOD_R_AMOUNT];
            if (d >= 0 && d < nd && m->dest[p == GF_MOD_MASTER][d] && a != 0.f && e->env > 0.f) {
                off[d] += a * e->env;
                any = true;
            }
        }
        if (any) active |= 1u << p;
    }
    float decay = expf(-m->T / 0.3f);
    for (int k = 0; k < GF_MOD_INS; k++) {
        float pk = m->det[k].pk[GF_MOD_BAND_FULL];
        m->meter[k] = pk > m->meter[k] * decay ? pk : m->meter[k] * decay;
        if (m->meter[k] < 1e-6f) m->meter[k] = 0.f;
    }
    for (int k = 0; k < GF_MOD_INS + GF_PARTS; k++) memset(m->det[k].pk, 0, sizeof m->det[k].pk);
    memset(m->hit, 0, sizeof m->hit);
    m->used = used;
    m->active = active;
}

/* ---- the modulated values ---- */
static float norm_of(const gf_param_t *p, float x)
{
    float lo = p->min, hi = p->max;
    if (hi <= lo) return 0.f;
    switch (p->curve) {
    case GF_CURVE_EXP:
        if (lo <= 0.f || x <= lo) return 0.f;
        return logf(x / lo) / logf(hi / lo);
    case GF_CURVE_SQR: return sqrtf(clampf((x - lo) / (hi - lo), 0.f, 1.f));
    case GF_CURVE_CUBE: return cbrtf(clampf((x - lo) / (hi - lo), 0.f, 1.f));
    default: return (x - lo) / (hi - lo);
    }
}

static float plain_of(const gf_param_t *p, float n)
{
    float lo = p->min, hi = p->max;
    switch (p->curve) {
    case GF_CURVE_EXP: return lo * expf(n * logf(hi / lo));
    case GF_CURVE_SQR: return lo + n * n * (hi - lo);
    case GF_CURVE_CUBE: return lo + n * n * n * (hi - lo);
    default: return lo + n * (hi - lo);
    }
}

float gf_mod_apply(const gf_param_t *p, float plain, float off)
{
    if (!p || off == 0.f) return plain;
    if (p->curve == GF_CURVE_FADER) { /* a level: gain x (1 + off) */
        float g = 1.f + off;
        if (g <= 0.001f || plain <= p->min + 1e-3f) return p->min;
        return clampf(plain + 6.0205999f * log2f(g), p->min, p->max + 6.0206f);
    }
    if (p->kind != GF_KIND_FLOAT) return plain;
    return plain_of(p, clampf(norm_of(p, plain) + off, 0.f, 1.f));
}

const float *gf_mod_view(const gf_mod_t *m, int part, const float *src, float *dst, uint32_t n)
{
    if (part < 0 || part > GF_MOD_MASTER || !gf_mod_on(m, part)) return src;
    memcpy(dst, src, n * sizeof(float));
    int w = part == GF_MOD_MASTER;
    for (int d = 0; d < m->ndest[w]; d++) {
        const gf_param_t *p = m->dest[w][d];
        float o = m->off[part][d];
        if (!p || o == 0.f || (p->scope == GF_SCOPE_GLOBAL) != (part == GF_MOD_MASTER)) continue; /* engine-handled */
        uint32_t i = p->slot & 0xFFu;
        if (i < n) dst[i] = gf_mod_apply(p, dst[i], o);
    }
    return dst;
}

float gf_mod_value(const gf_mod_t *m, int part, uint16_t slot, float plain)
{
    if (part < 0 || part > GF_MOD_MASTER || !gf_mod_on(m, part)) return plain;
    int w = part == GF_MOD_MASTER;
    for (int d = 0; d < m->ndest[w]; d++) {
        const gf_param_t *p = m->dest[w][d];
        float o = m->off[part][d];
        if (p && o != 0.f && (p->slot & 0xFFu) == (slot & 0xFFu) && (p->scope == GF_SCOPE_GLOBAL) == (part == GF_MOD_MASTER))
            plain = gf_mod_apply(p, plain, o);
    }
    return plain;
}

void gf_mod_status(gf_mod_t *m, float *out)
{
    for (int k = 0; k < GF_MOD_INS; k++) out[GF_MOD_EX_IN + k] = m->meter[k];
    for (int p = 0; p <= GF_PARTS; p++)
        for (int k = 0; k < GF_MOD_SLOTS; k++) out[GF_MOD_EX_ENV + p * GF_MOD_SLOTS + k] = m->env[p][k].env;
}
