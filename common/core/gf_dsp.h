/*
 * gf_dsp.h - Small DSP building blocks every synth in the family shares.
 *
 * Header-only (static inline) so engines keep their inner loops in one translation unit.
 * float only (the STM32H7's FPU is single precision), no libm in the per-sample paths
 * except where noted.
 */
#ifndef GF_DSP_H
#define GF_DSP_H

#include <math.h>
#include <stdint.h>

#define GF_PI 3.14159265358979f
#define GF_TWO_PI 6.28318530717959f

static inline float gf_clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline float gf_lerpf(float a, float b, float t) { return a + (b - a) * t; }

/* ---- random: xorshift32, one per owner (never shared: R7, like midi-ranger's part_rng) ---- */
static inline uint32_t gf_rng_next(uint32_t *s)
{
    uint32_t x = *s ? *s : 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *s = x;
}
/* -1..1 */
static inline float gf_rng_bi(uint32_t *s) { return (float)(int32_t)gf_rng_next(s) * (1.0f / 2147483648.0f); }
/* 0..1 */
static inline float gf_rng_uni(uint32_t *s) { return (float)(gf_rng_next(s) >> 8) * (1.0f / 16777216.0f); }
/* A seed from an index (splitmix-style), so per-chain seeds are fixed and well spread. */
static inline uint32_t gf_seed(uint32_t i)
{
    uint32_t z = i * 0x9E3779B9u + 0x7F4A7C15u;
    z = (z ^ (z >> 16)) * 0x85EBCA6Bu;
    z = (z ^ (z >> 13)) * 0xC2B2AE35u;
    z ^= z >> 16;
    return z ? z : 1u;
}

/* ---- shapers ---- */
/* tanh, rational approximation: exact at 0, within ~2 % everywhere, saturates at +-1. */
static inline float gf_tanh(float x)
{
    if (x > 3.f) return 1.f;
    if (x < -3.f) return -1.f;
    float x2 = x * x;
    return x * (27.f + x2) / (27.f + 9.f * x2);
}
/* Triangle wavefolder: identity in -1..1, folds back beyond. */
static inline float gf_fold(float x)
{
    float t = (x + 1.f) * 0.25f;
    t -= floorf(t);
    return 1.f - fabsf(4.f * t - 2.f);
}

/* ---- pitch ---- */
/* 2^x, polynomial (~0.01 cents) for the control rate. */
static inline float gf_exp2(float x)
{
    float fi = floorf(x);
    float f = x - fi;
    float p = 1.f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * (0.0096181f + f * 0.0013334f))));
    int32_t e = (int32_t)fi;
    if (e < -126) return 0.f;
    if (e > 127) e = 127;
    union { float f; uint32_t u; } b = {p};
    b.u += (uint32_t)e << 23;
    return b.f;
}
/* MIDI note (fractional) -> Hz */
static inline float gf_note_hz(float note) { return 440.f * gf_exp2((note - 69.f) * (1.f / 12.f)); }

/* ---- PolyBLEP: band-limited step correction. t = phase 0..1, dt = phase increment. ---- */
static inline float gf_polyblep(float t, float dt)
{
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.f;
    }
    if (t > 1.f - dt) {
        t = (t - 1.f) / dt;
        return t * t + t + t + 1.f;
    }
    return 0.f;
}

/* ---- envelopes: coefficients for one-pole segments ---- */
/* Per-step multiplier that decays to -60 dB (1/1000) in `seconds` at `rate` steps/s. */
static inline float gf_decay_coef(float seconds, float rate)
{
    float n = seconds * rate;
    if (n < 1.f) return 0.f;
    return expf(-6.907755f / n);
}

/* ---- filters (Zavalishin's TPT / zero-delay feedback) ---- */
/* Prewarped integrator gain for cutoff hz at rate sr; hz is clamped below Nyquist. */
static inline float gf_tpt_g(float hz, float sr)
{
    float f = gf_clampf(hz, 5.f, sr * 0.45f);
    return tanf(GF_PI * f / sr);
}

/* One-pole lowpass (TPT). */
typedef struct { float s; } gf_onepole_t;
static inline float gf_onepole_lp(gf_onepole_t *f, float x, float G /* g/(1+g) */)
{
    float v = (x - f->s) * G;
    float y = v + f->s;
    f->s = y + v;
    return y;
}

/* SVF (Simper / Cytomic), lowpass, bandpass, highpass in one go. */
typedef struct { float ic1, ic2; } gf_svf_t;
typedef struct { float a1, a2, a3, k; } gf_svf_coef_t;
static inline gf_svf_coef_t gf_svf_coef(float g, float res /* 0..1 */)
{
    gf_svf_coef_t c;
    c.k = 2.f - 1.96f * res; /* 1/Q: 2 (no peak) .. 0.04 (near self-oscillation) */
    c.a1 = 1.f / (1.f + g * (g + c.k));
    c.a2 = g * c.a1;
    c.a3 = g * c.a2;
    return c;
}
static inline void gf_svf_tick(gf_svf_t *f, const gf_svf_coef_t *c, float v0, float *lp, float *bp, float *hp)
{
    float v3 = v0 - f->ic2;
    float v1 = c->a1 * f->ic1 + c->a2 * v3;
    float v2 = f->ic2 + c->a2 * f->ic1 + c->a3 * v3;
    f->ic1 = 2.f * v1 - f->ic1;
    f->ic2 = 2.f * v2 - f->ic2;
    *lp = v2;
    *bp = v1;
    *hp = v0 - c->k * v1 - v2;
}

/* 4-pole transistor-ladder-style lowpass (TPT, feedback solved per sample, saturating input).
 * G = g/(1+g); k = feedback 0..4 (4 = self-oscillation). */
typedef struct { float s[4]; } gf_ladder_t;
static inline float gf_ladder_tick(gf_ladder_t *f, float x, float G, float k)
{
    float b = 1.f - G;
    /* Each stage: y = G*u + (1-G)*s. Unroll the cascade's response to its states. */
    float S = b * (G * G * G * f->s[0] + G * G * f->s[1] + G * f->s[2] + f->s[3]);
    float G4 = G * G * G * G;
    float y4 = (G4 * x + S) / (1.f + k * G4);
    float u = gf_tanh(x - k * y4);
    float y = u;
    for (int i = 0; i < 4; i++) {
        float v = (y - f->s[i]) * G;
        float o = v + f->s[i];
        f->s[i] = o + v;
        y = o;
    }
    return y;
}

/* Flush tiny values (denormal guard for feedback states). */
static inline float gf_flush(float x) { return fabsf(x) < 1e-15f ? 0.f : x; }

#endif /* GF_DSP_H */
