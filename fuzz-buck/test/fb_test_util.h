/* fb_test_util.h - Engine instances and signal analysis for the Fuzz Buck tests. */
#ifndef FB_TEST_UTIL_H
#define FB_TEST_UTIL_H

#include <stdbool.h>
#include <stdint.h>

#include "fb_engine.h"

#define FBT_RATE 48000

/* A fresh engine at FBT_RATE (defaults). Freed by fbt_free. */
void *fbt_new(void);
void fbt_free(void *st);

/* Set a parameter by key (per-part: part 0..15; global: part ignored), plain value. */
void fbt_set(void *st, const char *key, int part, float plain);
/* A "lab" patch for measurements on part 0: one saw, open filter, no drive/fuzz/fx/drift/motion,
 * mono voice. */
void fbt_clean(void *st, int part);
/* Silence the global fx returns (chorus, reverb). */
void fbt_dry(void *st);

/* Render n frames (any n) into l, r. */
void fbt_render(void *st, float *l, float *r, uint32_t n);

/* Analysis. */
double fbt_rms(const float *x, uint32_t n);
double fbt_peak(const float *x, uint32_t n);
/* Magnitude of the DFT at hz (Goertzel, Hann window), normalized so a full-scale sine ~ 0.5. */
double fbt_goertzel(const float *x, uint32_t n, double hz, double rate);
/* Strongest frequency in lo..hi Hz (coarse scan, then refine). */
double fbt_peak_hz(const float *x, uint32_t n, double lo, double hi, double rate);
/* Pearson correlation of two signals. */
double fbt_corr(const float *a, const float *b, uint32_t n);
/* Spectral centroid (Hz) from a Goertzel scan up to hi. */
double fbt_centroid(const float *x, uint32_t n, double hi, double rate);
bool fbt_all_finite(const float *x, uint32_t n);
uint32_t fbt_subnormals(const float *x, uint32_t n);

/* Save to build/<name>.wav when FBT_WAV is set (for listening). */
void fbt_wav(const char *name, const float *l, const float *r, uint32_t n);

#endif
