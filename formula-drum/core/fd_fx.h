/*
 * fd_fx.h - Formula Drum's effects (internal to the core): RBJ biquads for the EQs, a
 * feed-forward compressor, and the FX slot (a synced stereo delay + an 8-line FDN reverb) that
 * voices and tracks borrow from the pool. Per-sample recurrences only, so a render split
 * anywhere gives the same samples.
 */
#ifndef FD_FX_H
#define FD_FX_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "gf_dsp.h"

#define FD_DLY_LEN 65536 /* per channel: 1.36 s at 48 kHz */
#define FD_RV_LINES 8
#define FD_RV_LEN 8192

/* ---- biquads ---- */
typedef struct { float b0, b1, b2, a1, a2; } fd_bq_coef_t;
typedef struct { float z1, z2; } fd_bq_t;

static inline float fd_bq_tick(fd_bq_t *s, const fd_bq_coef_t *c, float x)
{
    float y = c->b0 * x + s->z1;
    s->z1 = gf_flush(c->b1 * x - c->a1 * y + s->z2);
    s->z2 = gf_flush(c->b2 * x - c->a2 * y);
    return y;
}

enum { FD_BQ_LOWSHELF, FD_BQ_PEAK, FD_BQ_HIGHSHELF };
/* RBJ cookbook: shelves (S = 1) and a peak (q). Setup only (libm). */
static inline fd_bq_coef_t fd_bq_design(int type, float hz, float db, float q, float sr)
{
    fd_bq_coef_t c = {1, 0, 0, 0, 0};
    if (hz > sr * 0.45f) hz = sr * 0.45f;
    float A = powf(10.f, db / 40.f), w = 6.2831853f * hz / sr, cw = cosf(w), sw = sinf(w);
    float a0, b0, b1, b2, a1, a2;
    if (type == FD_BQ_PEAK) {
        float al = sw / (2.f * q);
        b0 = 1 + al * A, b1 = -2 * cw, b2 = 1 - al * A;
        a0 = 1 + al / A, a1 = -2 * cw, a2 = 1 - al / A;
    } else {
        float al = sw / 2.f * sqrtf(2.f), sa = 2.f * sqrtf(A) * al;
        if (type == FD_BQ_LOWSHELF) {
            b0 = A * ((A + 1) - (A - 1) * cw + sa), b1 = 2 * A * ((A - 1) - (A + 1) * cw), b2 = A * ((A + 1) - (A - 1) * cw - sa);
            a0 = (A + 1) + (A - 1) * cw + sa, a1 = -2 * ((A - 1) + (A + 1) * cw), a2 = (A + 1) + (A - 1) * cw - sa;
        } else {
            b0 = A * ((A + 1) + (A - 1) * cw + sa), b1 = -2 * A * ((A - 1) + (A + 1) * cw), b2 = A * ((A + 1) + (A - 1) * cw - sa);
            a0 = (A + 1) - (A - 1) * cw + sa, a1 = 2 * ((A - 1) - (A + 1) * cw), a2 = (A + 1) - (A - 1) * cw - sa;
        }
    }
    c.b0 = b0 / a0, c.b1 = b1 / a0, c.b2 = b2 / a0, c.a1 = a1 / a0, c.a2 = a2 / a0;
    return c;
}

/* A 3-band EQ (low shelf 100 Hz, peak, high shelf 7 kHz); `on` false when every band is flat. */
typedef struct {
    fd_bq_coef_t c[3];
    float low, mid, freq, high, sr; /* what c was designed for */
    bool on;
} fd_eq3_t;
static inline void fd_eq3_set(fd_eq3_t *e, float low, float mid, float freq, float high, float sr)
{
    if (e->low == low && e->mid == mid && e->freq == freq && e->high == high && e->sr == sr) return;
    e->low = low, e->mid = mid, e->freq = freq, e->high = high, e->sr = sr;
    e->on = fabsf(low) > 0.05f || fabsf(mid) > 0.05f || fabsf(high) > 0.05f;
    e->c[0] = fd_bq_design(FD_BQ_LOWSHELF, 100.f, low, 0.7f, sr);
    e->c[1] = fd_bq_design(FD_BQ_PEAK, freq, mid, 0.9f, sr);
    e->c[2] = fd_bq_design(FD_BQ_HIGHSHELF, 7000.f, high, 0.7f, sr);
}

/* ---- compressor: stereo-linked, peak detector in dB ---- */
typedef struct {
    float env;              /* detector, linear */
    float gain;             /* applied, linear  */
    float thr, ratio, att, rel, makeup; /* thr dB, att/rel coefs, makeup linear */
    float gr;               /* gain reduction now, dB (meters) */
} fd_comp_t;
static inline void fd_comp_set(fd_comp_t *c, float thr_db, float ratio, float att_s, float rel_s, float makeup_db, float sr)
{
    c->thr = thr_db;
    c->ratio = ratio < 1.f ? 1.f : ratio;
    c->att = 1.f - expf(-1.f / (att_s * sr + 1.f));
    c->rel = 1.f - expf(-1.f / (rel_s * sr + 1.f));
    c->makeup = powf(10.f, makeup_db / 20.f);
}
static inline float fd_comp_gain(fd_comp_t *c, float level)
{
    c->env += (level - c->env) * (level > c->env ? c->att : c->rel);
    c->env = gf_flush(c->env);
    float target = 1.f;
    if (c->ratio > 1.001f && c->env > 1e-6f) {
        float db = 20.f * log10f(c->env);
        if (db > c->thr) {
            float gr = (db - c->thr) * (1.f - 1.f / c->ratio);
            c->gr = gr;
            target = powf(10.f, -gr / 20.f);
        } else {
            c->gr = 0.f;
        }
    }
    c->gain = target;
    return target * c->makeup;
}

/* ---- the FX slot: a stereo delay + an FDN reverb, wet only ---- */
typedef struct {
    int16_t owner;     /* -1 free; 0..15 a track; 16 + track * 4 + layer a voice */
    uint32_t quiet;    /* samples its output has been silent */
    /* delay */
    float dl[2][FD_DLY_LEN];
    uint32_t dw;
    float dtime, dtarget; /* samples (smoothed) */
    float dfb, dlp[2];
    /* reverb */
    float rv[FD_RV_LINES][FD_RV_LEN];
    uint32_t rw;
    uint16_t rlen[FD_RV_LINES];
    float rg, rdamp, rlp[FD_RV_LINES];
    float size, damp, sr; /* what the reverb is set for */
} fd_slot_t;

void fd_slot_clear(fd_slot_t *s);
void fd_slot_set(fd_slot_t *s, float delay_beats, float bps, float fb, float size, float damp, float sr);
/* n samples: delay in (dl, dr), reverb in (rl, rr) -> wet added into (ol, or). */
void fd_slot_process(fd_slot_t *s, const float *dinl, const float *dinr, const float *rinl, const float *rinr, float *ol,
                     float *orr, uint32_t n);

#endif /* FD_FX_H */
