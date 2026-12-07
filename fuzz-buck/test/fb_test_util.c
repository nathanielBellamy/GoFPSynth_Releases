#include "fb_test_util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gf_wav.h"

void *fbt_new(void)
{
    size_t n = (fb_engine.state_size + 15u) & ~(size_t)15u;
    void *st = aligned_alloc(16, n);
    fb_engine.init(st, FBT_RATE);
    return st;
}

void fbt_free(void *st) { free(st); }

void fbt_set(void *st, const char *key, int part, float plain)
{
    const gf_param_t *p = gf_param_by_key(&fb_params, key);
    if (!p) {
        fprintf(stderr, "  no param %s\n", key);
        abort();
    }
    fb_engine.set_param(st, gf_param_edit_id(p, (uint8_t)part), plain);
}

void fbt_clean(void *st, int part)
{
    fbt_set(st, "osc.saws", part, 0); /* 1 saw */
    fbt_set(st, "osc.detune", part, 0);
    fbt_set(st, "voice.drive", part, 0);
    fbt_set(st, "filter.mode", part, FB_FILTER_LP12);
    fbt_set(st, "filter.cutoff", part, 20000);
    fbt_set(st, "filter.reso", part, 0);
    fbt_set(st, "filter.env", part, 0);
    fbt_set(st, "filter.key", part, 0);
    fbt_set(st, "filter.vel", part, 0);
    fbt_set(st, "fuzz.mix", part, 0);
    fbt_set(st, "drift", part, 0);
    fbt_set(st, "stereo.motion", part, 0);
    fbt_set(st, "voice.mode", part, FB_VOICE_MONO);
    fbt_set(st, "amp.attack", part, 0.001f);
    fbt_set(st, "amp.sustain", part, 1);
    fbt_set(st, "part.chorus", part, 0);
    fbt_set(st, "part.reverb", part, 0);
}

void fbt_dry(void *st)
{
    fbt_set(st, "chorus.level", 0, 0);
    fbt_set(st, "reverb.level", 0, 0);
}

void fbt_render(void *st, float *l, float *r, uint32_t n) { fb_engine.render(st, l, r, n); }

double fbt_rms(const float *x, uint32_t n)
{
    double s = 0;
    for (uint32_t i = 0; i < n; i++) s += (double)x[i] * x[i];
    return n ? sqrt(s / n) : 0;
}

double fbt_peak(const float *x, uint32_t n)
{
    double p = 0;
    for (uint32_t i = 0; i < n; i++) p = fabs(x[i]) > p ? fabs(x[i]) : p;
    return p;
}

double fbt_goertzel(const float *x, uint32_t n, double hz, double rate)
{
    double w = 2 * M_PI * hz / rate, c = 2 * cos(w), s1 = 0, s2 = 0;
    for (uint32_t i = 0; i < n; i++) {
        double win = 0.5 - 0.5 * cos(2 * M_PI * i / (n - 1));
        double s0 = x[i] * win + c * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    double re = s1 - s2 * cos(w), im = s2 * sin(w);
    return sqrt(re * re + im * im) / (n * 0.5);
}

double fbt_peak_hz(const float *x, uint32_t n, double lo, double hi, double rate)
{
    double best = lo, bm = -1, step = (hi - lo) / 400;
    for (double f = lo; f <= hi; f += step) {
        double m = fbt_goertzel(x, n, f, rate);
        if (m > bm) bm = m, best = f;
    }
    for (int pass = 0; pass < 3; pass++) {
        double a = best - step, b = best + step;
        step /= 20;
        for (double f = a; f <= b; f += step) {
            double m = fbt_goertzel(x, n, f, rate);
            if (m > bm) bm = m, best = f;
        }
    }
    return best;
}

double fbt_corr(const float *a, const float *b, uint32_t n)
{
    double ma = 0, mb = 0;
    for (uint32_t i = 0; i < n; i++) ma += a[i], mb += b[i];
    ma /= n, mb /= n;
    double sab = 0, saa = 0, sbb = 0;
    for (uint32_t i = 0; i < n; i++) {
        double x = a[i] - ma, y = b[i] - mb;
        sab += x * y, saa += x * x, sbb += y * y;
    }
    return saa > 0 && sbb > 0 ? sab / sqrt(saa * sbb) : 0;
}

/* In-place radix-2 FFT (n a power of 2). */
static void fft(double *re, double *im, uint32_t n)
{
    for (uint32_t i = 1, j = 0; i < n; i++) {
        uint32_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            double t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (uint32_t len = 2; len <= n; len <<= 1) {
        double a = -2 * M_PI / len, wr = cos(a), wi = sin(a);
        for (uint32_t i = 0; i < n; i += len) {
            double cr = 1, ci = 0;
            for (uint32_t k = 0; k < len / 2; k++) {
                uint32_t u = i + k, v = i + k + len / 2;
                double tr = re[v] * cr - im[v] * ci, ti = re[v] * ci + im[v] * cr;
                re[v] = re[u] - tr, im[v] = im[u] - ti;
                re[u] += tr, im[u] += ti;
                double nr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr, cr = nr;
            }
        }
    }
}

/* Magnitude-weighted spectral centroid up to `hi` Hz, from a Hann-windowed FFT of the first
 * power-of-2 samples (up to 32768). */
double fbt_centroid(const float *x, uint32_t n, double hi, double rate)
{
    uint32_t m = 1;
    while (m * 2 <= n && m < 32768) m *= 2;
    static double re[32768], im[32768];
    for (uint32_t i = 0; i < m; i++) {
        re[i] = x[i] * (0.5 - 0.5 * cos(2 * M_PI * i / (m - 1)));
        im[i] = 0;
    }
    fft(re, im, m);
    double num = 0, den = 0;
    for (uint32_t k = 1; k < m / 2; k++) {
        double f = k * rate / m;
        if (f > hi) break;
        double mag = sqrt(re[k] * re[k] + im[k] * im[k]);
        num += f * mag;
        den += mag;
    }
    return den > 0 ? num / den : 0;
}

bool fbt_all_finite(const float *x, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        if (!isfinite(x[i])) return false;
    }
    return true;
}

uint32_t fbt_subnormals(const float *x, uint32_t n)
{
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++) k += fpclassify(x[i]) == FP_SUBNORMAL;
    return k;
}

void fbt_wav(const char *name, const float *l, const float *r, uint32_t n)
{
    if (!getenv("FBT_WAV")) return;
    char path[512];
    snprintf(path, sizeof path, "%s/%s.wav", GF_TEST_OUT_DIR, name);
    gf_wav_write(path, l, r, n, FBT_RATE);
}
