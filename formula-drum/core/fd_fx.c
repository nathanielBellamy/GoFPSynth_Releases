/* fd_fx.c - see fd_fx.h. */
#include "fd_fx.h"

/* The reverb's lines at 48 kHz, size 1 (mutually prime, ~21..60 ms). */
static const uint16_t k_rv_base[FD_RV_LINES] = {1031, 1327, 1523, 1801, 2063, 2333, 2591, 2887};

void fd_slot_clear(fd_slot_t *s)
{
    int16_t owner = s->owner;
    memset(s, 0, sizeof *s);
    s->owner = owner;
    s->dtime = s->dtarget = 4800.f;
}

void fd_slot_set(fd_slot_t *s, float delay_beats, float bps, float fb, float size, float damp, float sr)
{
    float t = delay_beats / (bps > 0.1f ? bps : 2.f) * sr;
    if (t > FD_DLY_LEN - 4) t = FD_DLY_LEN - 4;
    if (t < 4.f) t = 4.f;
    s->dtarget = t;
    s->dfb = fb;
    if (size != s->size || damp != s->damp || sr != s->sr) {
        s->size = size, s->damp = damp, s->sr = sr;
        float scale = (0.35f + 0.65f * size) * sr / 48000.f, t60 = 0.25f + size * size * 5.5f;
        for (int k = 0; k < FD_RV_LINES; k++) {
            float len = k_rv_base[k] * scale;
            if (len > FD_RV_LEN - 1) len = FD_RV_LEN - 1;
            s->rlen[k] = (uint16_t)len;
        }
        /* per pass through an average line: to -60 dB in t60 */
        float avg = 0.f;
        for (int k = 0; k < FD_RV_LINES; k++) avg += s->rlen[k];
        avg /= FD_RV_LINES;
        s->rg = powf(10.f, -3.f * avg / (t60 * sr));
        s->rdamp = 1.f - expf(-6.2831853f * (16000.f - damp * 13500.f) / sr);
    }
}

void fd_slot_process(fd_slot_t *s, const float *dinl, const float *dinr, const float *rinl, const float *rinr, float *ol,
                     float *orr, uint32_t n)
{
    float peak = 0.f;
    const uint32_t dmask = FD_DLY_LEN - 1, rmask = FD_RV_LEN - 1;
    for (uint32_t i = 0; i < n; i++) {
        /* delay: a slightly ping-ponging stereo echo, darker each repeat */
        s->dtime += (s->dtarget - s->dtime) * 0.0005f;
        float rp = (float)s->dw - s->dtime;
        if (rp < 0.f) rp += FD_DLY_LEN;
        uint32_t i0 = (uint32_t)rp;
        float fr = rp - (float)i0;
        uint32_t i1 = (i0 + 1) & dmask;
        i0 &= dmask;
        float yl = s->dl[0][i0] + (s->dl[0][i1] - s->dl[0][i0]) * fr;
        float yr = s->dl[1][i0] + (s->dl[1][i1] - s->dl[1][i0]) * fr;
        s->dlp[0] += (yl - s->dlp[0]) * 0.45f;
        s->dlp[1] += (yr - s->dlp[1]) * 0.45f;
        float fl = s->dlp[0] * 0.75f + s->dlp[1] * 0.25f, fr2 = s->dlp[1] * 0.75f + s->dlp[0] * 0.25f;
        s->dl[0][s->dw] = gf_flush(dinl[i] + fl * s->dfb);
        s->dl[1][s->dw] = gf_flush(dinr[i] + fr2 * s->dfb);
        s->dw = (s->dw + 1) & dmask;
        /* reverb: 8 lines, Hadamard mixing, a damping low-pass in each */
        float x[FD_RV_LINES], h[FD_RV_LINES];
        for (int k = 0; k < FD_RV_LINES; k++) {
            float v = s->rv[k][(s->rw - s->rlen[k]) & rmask];
            s->rlp[k] += (v - s->rlp[k]) * s->rdamp;
            x[k] = gf_flush(s->rlp[k]);
        }
        /* 8-point fast Hadamard, scaled to stay energy-preserving */
        for (int k = 0; k < 8; k++) h[k] = x[k];
        for (int len = 1; len < 8; len <<= 1)
            for (int a = 0; a < 8; a += len << 1)
                for (int b = a; b < a + len; b++) {
                    float u = h[b], w = h[b + len];
                    h[b] = u + w, h[b + len] = u - w;
                }
        float inl = rinl[i], inr = rinr[i];
        for (int k = 0; k < FD_RV_LINES; k++)
            s->rv[k][s->rw] = h[k] * 0.35355339f * s->rg + ((k & 1) ? inr : inl) * 0.5f;
        s->rw = (s->rw + 1) & rmask;
        float wl = (x[0] + x[2] + x[4] + x[6]) * 0.35f, wr = (x[1] + x[3] + x[5] + x[7]) * 0.35f;
        float outl = yl + wl, outr = yr + wr;
        ol[i] += outl;
        orr[i] += outr;
        float a = fabsf(outl) + fabsf(outr);
        if (a > peak) peak = a;
    }
    if (peak < 1e-5f) s->quiet += n;
    else s->quiet = 0;
}
