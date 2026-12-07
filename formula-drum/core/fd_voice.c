/* fd_voice.c - see fd_voice.h. float only (the M7's FPU), no libm per sample but sinf in setup. */
#include "fd_voice.h"

#include <math.h>
#include <string.h>

#include "gf_dsp.h"

/* sin(2 pi x), x any: a 5th-order odd polynomial on a folded phase (~0.1 % error). */
static inline float fd_sin(float x)
{
    x -= (float)(int)x;
    if (x < 0.f) x += 1.f;
    /* to -0.25 .. 0.25 around a zero crossing, with the sign */
    float y = x < 0.5f ? x : x - 0.5f, s = x < 0.5f ? 1.f : -1.f;
    if (y > 0.25f) y = 0.5f - y;
    float t = y * 6.28318531f, t2 = t * t;
    return s * t * (1.f + t2 * (-0.16666667f + t2 * (0.00833333f - t2 * 0.000198413f)));
}

static inline float fd_noise(uint32_t *r) { return gf_rng_bi(r); }

/* A band-pass SVF set to hz, q-ish (k = 1/Q). */
static void bp_set(fd_voice_t *v, float hz, float k)
{
    v->svf_g = gf_tpt_g(hz, v->sr);
    v->svf_k = k;
}
static inline float bp_tick(fd_voice_t *v, float x)
{
    float g = v->svf_g, k = v->svf_k;
    float a1 = 1.f / (1.f + g * (g + k)), a2 = g * a1, a3 = g * a2;
    float v3 = x - v->svf[1];
    float v1 = a1 * v->svf[0] + a2 * v3, v2 = v->svf[1] + a2 * v->svf[0] + a3 * v3;
    v->svf[0] = gf_flush(2.f * v1 - v->svf[0]);
    v->svf[1] = gf_flush(2.f * v2 - v->svf[1]);
    return v1;
}

static float one_pole_coef(float hz, float sr)
{
    float c = 1.f - expf(-GF_TWO_PI * hz / sr);
    return c < 0.f ? 0.f : c > 1.f ? 1.f : c;
}

/* Mode ratios of four materials (MODAL's color morphs across them). */
static const float k_wood[FD_MODES] = {1.f, 2.57f, 4.40f, 6.04f, 8.07f, 10.3f};
static const float k_skin[FD_MODES] = {1.f, 1.59f, 2.14f, 2.30f, 2.65f, 2.92f};
static const float k_metal[FD_MODES] = {1.f, 2.756f, 5.404f, 8.933f, 13.34f, 18.64f};
static const float k_glass[FD_MODES] = {1.f, 2.32f, 4.25f, 6.63f, 9.38f, 12.5f};

static void modal_coefs(fd_voice_t *v, float f)
{
    for (int k = 0; k < FD_MODES; k++) {
        float hz = f * v->mratio[k];
        if (hz > v->sr * 0.45f) {
            v->mg[k] = 0.f;
            continue;
        }
        float w = GF_TWO_PI * hz / v->sr;
        float r = v->mdec[k];
        v->ma1[k] = 2.f * r * cosf(w);
        v->ma2[k] = r * r;
        v->mb[k] = sinf(w);
    }
}

void fd_voice_start(fd_voice_t *v, const fd_hit_t *h, float sr, uint32_t seed)
{
    /* keep the waveguide line's memory out of the clear (it's big) */
    v->active = true;
    v->model = h->model < FD_NUM_MODELS ? h->model : FD_BOOM;
    v->sr = sr;
    v->h = *h;
    v->t = 0;
    v->rng = seed ? seed : 1u;
    memset(v->ph, 0, sizeof v->ph);
    memset(v->z, 0, sizeof v->z);
    memset(v->svf, 0, sizeof v->svf);
    v->hp = 0;
    v->fade = 1.f;
    v->fade_coef = 1.f;
    static const float base[FD_NUM_MODELS] = {48.f, 185.f, 1.f, 205.f, 220.f, 110.f, 120.f, 160.f, 55.f};
    v->f0 = base[v->model] * gf_exp2(h->tune * (1.f / 12.f));
    v->penv = 1.f;
    v->pcoef = gf_decay_coef(h->stime * 2.3f, sr); /* sweep time ~ to -20 dB of the bend */
    v->amp = 1.f;
    v->acoef = gf_decay_coef(h->decay, sr);
    v->amp2 = 1.f;
    v->acoef2 = gf_decay_coef(h->decay * 0.33f, sr);
    v->att = h->attack > 0.0005f ? 0.f : 1.f;
    v->att_inc = h->attack > 0.0005f ? 1.f / (h->attack * sr) : 1.f;
    v->drive_k = 1.f + h->drive * 7.f;
    v->drive_n = 1.f / gf_tanh(v->drive_k);
    switch (v->model) {
    case FD_SNAP:
        bp_set(v, 1500.f + h->tone * 7500.f, 1.2f);
        v->acoef2 = gf_decay_coef(h->decay * 0.45f, sr);
        break;
    case FD_CLAP:
        bp_set(v, 700.f * gf_exp2(h->tone * 2.5f) * gf_exp2(h->tune / 12.f), 1.4f);
        v->acoef2 = gf_decay_coef(0.006f, sr); /* each burst */
        break;
    case FD_METAL:
        bp_set(v, 3000.f + h->tone * 9000.f, 1.f);
        v->lpc = one_pole_coef(5000.f, sr);
        break;
    case FD_MODAL: {
        float c = h->color * 3.f; /* wood 0, skin 1, metal 2, glass 3 */
        const float *a = c < 1.f ? k_wood : c < 2.f ? k_skin : k_metal;
        const float *b = c < 1.f ? k_skin : c < 2.f ? k_metal : k_glass;
        float t = c < 1.f ? c : c < 2.f ? c - 1.f : c - 2.f;
        for (int k = 0; k < FD_MODES; k++) {
            v->mratio[k] = a[k] + (b[k] - a[k]) * t;
            float t60 = h->decay * (1.f - (1.f - h->tone) * 0.75f * (float)k / (FD_MODES - 1)); /* highs die first */
            if (t60 < 0.005f) t60 = 0.005f;
            v->mdec[k] = gf_decay_coef(t60, sr);
            v->mg[k] = 1.f / (1.f + (float)k * (1.6f - 1.2f * h->tone));
            v->my1[k] = v->my2[k] = 0.f;
        }
        modal_coefs(v, v->f0 * gf_exp2(h->sweep / 12.f));
        v->mctrl = 0;
        v->lpc = one_pole_coef(800.f + h->tone * 12000.f, sr);
        v->acoef = gf_decay_coef(h->decay * 1.2f + 0.05f, sr); /* the resonators decay themselves */
        break;
    }
    case FD_TUBE:
        memset(v->ks, 0, sizeof v->ks);
        v->kpos = 0;
        v->klp = 0;
        v->mctrl = 0;
        v->lpc = one_pole_coef(1200.f + (1.f - h->color) * 14000.f, sr); /* damping */
        v->acoef = gf_decay_coef(h->decay * 1.3f + 0.05f, sr);
        break;
    case FD_FM: {
        static const float ratios[7] = {0.5f, 1.f, 1.4142f, 2.f, 2.7183f, 3.5f, 5.19f};
        float c = h->color * 6.f;
        int i = (int)c;
        if (i > 5) i = 5;
        v->z[5] = ratios[i] + (ratios[i + 1] - ratios[i]) * (c - (float)i); /* the ratio */
        v->acoef2 = gf_decay_coef(h->decay * (1.f - h->snap * 0.92f) + 0.003f, sr);
        break;
    }
    case FD_GRIT:
        v->hold = 0;
        v->hold_n = (uint16_t)(1 + (1.f - h->tone) * (1.f - h->tone) * 40.f);
        v->hold_left = 0;
        v->chop_left = (uint16_t)(sr * 0.01f);
        v->chop_mute = false;
        v->lpc = one_pole_coef(200.f, sr);
        break;
    default: break;
    }
}

void fd_voice_release(fd_voice_t *v, float ms)
{
    if (!v->active) return;
    float n = ms * 0.001f * v->sr;
    float c = n > 1.f ? expf(-6.9f / n) : 0.f;
    if (c < v->fade_coef) v->fade_coef = c;
}

static inline float drive(const fd_voice_t *v, float x) { return gf_tanh(x * v->drive_k) * v->drive_n; }

void fd_voice_render(fd_voice_t *v, float *out, uint32_t n)
{
    if (!v->active) return;
    const fd_hit_t *h = &v->h;
    float sr = v->sr, isr = 1.f / sr;
    float g = h->gain;
    for (uint32_t i = 0; i < n; i++) {
        float bend = h->sweep * v->penv;
        float f = v->f0 * (bend > 0.01f ? gf_exp2(bend * (1.f / 12.f)) : 1.f);
        float x = 0.f;
        switch (v->model) {
        case FD_BOOM: {
            v->ph[0] += f * isr;
            if (v->ph[0] >= 1.f) v->ph[0] -= 1.f;
            float body = fd_sin(v->ph[0]);
            float shape = v->amp2 * (1.f - h->color) + v->amp * h->color; /* punchy .. boomy */
            float click = 0.f;
            if (v->t < (uint32_t)(sr * 0.006f)) {
                float nz = fd_noise(&v->rng);
                v->z[0] += (nz - v->z[0]) * (0.1f + 0.85f * h->tone);
                float ce = 1.f - (float)v->t / (sr * 0.006f);
                click = (v->z[0] * 0.8f + (v->t < 3 ? 1.f : 0.f)) * ce * ce * h->snap;
            }
            x = drive(v, body * shape * 0.9f + click * 0.6f);
            break;
        }
        case FD_SNAP: {
            v->ph[0] += f * isr;
            v->ph[1] += f * 1.62f * isr;
            if (v->ph[0] >= 1.f) v->ph[0] -= 1.f;
            if (v->ph[1] >= 1.f) v->ph[1] -= 1.f;
            float body = (fd_sin(v->ph[0]) + 0.6f * fd_sin(v->ph[1])) * 0.62f * v->amp2;
            float nz = bp_tick(v, fd_noise(&v->rng));
            v->hp += (nz - v->hp) * 0.05f;
            float noise = (nz - v->hp) * 1.6f * v->amp;
            float snap = v->t < (uint32_t)(sr * 0.004f) ? fd_noise(&v->rng) * h->snap * (1.f - (float)v->t / (sr * 0.004f)) : 0.f;
            x = drive(v, body * (1.f - h->color) + noise * (0.3f + h->color) + snap * 0.7f);
            break;
        }
        case FD_CLAP: {
            uint32_t spacing = (uint32_t)(sr * (0.006f + h->color * 0.012f)) + 1u;
            uint32_t bursts = h->snap > 0.5f ? 4u : 3u;
            if (v->t % spacing == 0 && v->t / spacing < bursts) v->amp2 = 1.f;
            float nz = bp_tick(v, fd_noise(&v->rng)) * 2.2f;
            float tail = v->t >= spacing * bursts ? v->amp : v->amp * 0.25f;
            x = drive(v, nz * (v->amp2 * 0.9f + tail * 0.55f));
            break;
        }
        case FD_METAL: {
            static const float r[6] = {1.f, 1.4836f, 1.8002f, 2.5463f, 2.6302f, 3.8960f};
            float sum = 0.f;
            for (int k = 0; k < 6; k++) {
                v->ph[k] += f * r[k] * isr;
                if (v->ph[k] >= 1.f) v->ph[k] -= 1.f;
                sum += v->ph[k] < 0.5f ? 1.f : -1.f;
            }
            float src = sum * (1.f / 6.f) * (1.f - h->color * 0.7f) + fd_noise(&v->rng) * h->color * 0.7f;
            float b = bp_tick(v, src);
            v->hp += (b - v->hp) * v->lpc;
            float y = (b - v->hp) * 2.4f;
            float snap = v->t < (uint32_t)(sr * 0.002f) ? h->snap : 0.f;
            x = drive(v, y * (v->amp + snap));
            break;
        }
        case FD_MODAL: {
            if (bend > 0.01f && ++v->mctrl >= FD_CTRL) v->mctrl = 0, modal_coefs(v, f);
            float exc = v->t == 0 ? 1.f : 0.f;
            uint32_t burst = (uint32_t)(sr * (0.0005f + h->snap * 0.02f));
            if (v->t < burst) {
                float nz = fd_noise(&v->rng);
                v->z[0] += (nz - v->z[0]) * v->lpc;
                exc += v->z[0] * 0.5f * (1.f - (float)v->t / (float)burst);
            }
            float sum = 0.f;
            for (int k = 0; k < FD_MODES; k++) {
                float y = v->mb[k] * exc + v->ma1[k] * v->my1[k] - v->ma2[k] * v->my2[k];
                v->my2[k] = v->my1[k];
                v->my1[k] = gf_flush(y);
                sum += y * v->mg[k];
            }
            x = drive(v, sum * 0.55f);
            break;
        }
        case FD_TUBE: {
            float len = sr / f;
            if (len > FD_KS_LEN - 2) len = FD_KS_LEN - 2;
            if (len < 2.f) len = 2.f;
            float rp = (float)v->kpos - len;
            if (rp < 0.f) rp += FD_KS_LEN;
            int i0 = (int)rp;
            float fr = rp - (float)i0;
            int i1 = (i0 + 1) % FD_KS_LEN;
            float d = v->ks[i0] + (v->ks[i1] - v->ks[i0]) * fr;
            v->klp += (d - v->klp) * v->lpc;
            if (v->mctrl++ % FD_CTRL == 0) v->kfb = gf_decay_coef(h->decay + 0.02f, f); /* per round trip */
            float fb = v->kfb;
            float exc = 0.f;
            if ((float)v->t < len) {
                float nz = fd_noise(&v->rng);
                v->z[0] += (nz - v->z[0]) * (0.15f + 0.8f * h->tone);
                exc = v->z[0] * (0.3f + h->snap) + (v->t == 0 ? h->snap : 0.f);
            }
            float y = exc + v->klp * fb;
            v->ks[v->kpos] = gf_flush(y);
            v->kpos = (uint16_t)((v->kpos + 1) % FD_KS_LEN);
            x = drive(v, y * 0.8f);
            break;
        }
        case FD_FM: {
            v->ph[1] += f * v->z[5] * isr;
            if (v->ph[1] >= 1.f) v->ph[1] -= 1.f;
            float mod = fd_sin(v->ph[1]) * h->tone * 1.4f * v->amp2;
            v->ph[0] += f * isr;
            if (v->ph[0] >= 1.f) v->ph[0] -= 1.f;
            x = drive(v, fd_sin(v->ph[0] + mod) * 0.85f);
            break;
        }
        case FD_GRIT: {
            v->ph[0] += f * isr;
            if (v->ph[0] >= 1.f) v->ph[0] -= 1.f;
            v->ph[1] += f * 2.71f * isr;
            if (v->ph[1] >= 1.f) v->ph[1] -= 1.f;
            float sq = v->ph[0] < 0.5f ? 1.f : -1.f;
            float src = sq * (1.f - h->color) + fd_noise(&v->rng) * h->color;
            src *= 0.5f + 0.5f * fd_sin(v->ph[1]); /* ring-ish */
            if (v->hold_left == 0) v->hold = src, v->hold_left = v->hold_n;
            v->hold_left--;
            float bits = 3.f + (1.f - h->drive) * 13.f, q = gf_exp2(bits - 1.f);
            float y = (float)(int)(v->hold * q) / q;
            if (v->chop_left == 0) { /* glitch: chop or freeze a moment */
                v->chop_left = (uint16_t)(sr * (0.004f + gf_rng_uni(&v->rng) * 0.03f));
                v->chop_mute = gf_rng_uni(&v->rng) < h->snap * 0.6f;
                if (gf_rng_uni(&v->rng) < h->snap * 0.5f) v->hold_left = v->chop_left; /* freeze */
            }
            v->chop_left--;
            x = v->chop_mute ? 0.f : y * 0.6f;
            break;
        }
        case FD_SUB: {
            v->ph[0] += f * isr;
            if (v->ph[0] >= 1.f) v->ph[0] -= 1.f;
            float s = fd_sin(v->ph[0]);
            float tri = 4.f * (v->ph[0] < 0.5f ? v->ph[0] : 1.f - v->ph[0]) - 1.f;
            float y = s * (1.f - h->color) + tri * h->color + h->tone * 0.45f * fd_sin(2.f * v->ph[0]);
            x = drive(v, y * 0.85f);
            break;
        }
        default: break;
        }
        /* BOOM, SNAP, CLAP and METAL shape their own parts; the rest follow the amp envelope */
        float env = v->model <= FD_METAL ? 1.f : v->amp;
        out[i] += x * env * v->att * v->fade * g;
        /* envelopes */
        v->amp *= v->acoef;
        v->amp2 *= v->acoef2;
        v->penv *= v->pcoef;
        if (v->att < 1.f) v->att = v->att + v->att_inc > 1.f ? 1.f : v->att + v->att_inc;
        v->fade *= v->fade_coef;
        v->t++;
        if (v->amp < 1e-4f || v->fade < 1e-4f) {
            v->active = false;
            return;
        }
    }
}
