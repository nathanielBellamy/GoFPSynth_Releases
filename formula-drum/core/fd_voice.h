/*
 * fd_voice.h - Formula Drum's drum models (fd_engine.h): one mono hit each, internal to the core.
 *
 *   BOOM   808-style kick: a sine swept down from `sweep` semitones, a click (snap, tone), the
 *          tail's shape (color: punchy .. boomy), drive.
 *   SNAP   analog snare: two body modes + band-passed noise (tone: its pitch); color = body / noise.
 *   CLAP   noise bursts (3, 4 with snap) `color` apart, band-passed (tone), then a tail.
 *   METAL  six detuned square waves (808 hats / cymbals) -> band-pass (tone) -> high-pass; color
 *          adds noise wash.
 *   MODAL  626-style physical model: six resonators (color morphs wood -> skin -> metal -> glass)
 *          struck by an impulse and a noise burst (snap); tone = brightness.
 *   TUBE   waveguide (Karplus-Strong): plucks, rims, congas; color = damping, snap = pick noise,
 *          sweep = tension bend.
 *   FM     2-operator FM drum: color = ratio, tone = index, snap = how fast the index decays.
 *   GRIT   industrial digital: square / noise, ring-modulated, decimated (tone), crushed
 *          (drive), glitches (snap: chops and freezes).
 *   SUB    sine / triangle (color) bass drum, tone adds the 2nd harmonic.
 *
 * Every model: tune (semitones; plus the hit's note), decay (to -60 dB), pitch sweep and its
 * time, attack, drive, a velocity-scaled gain. Per hit, vintage varies the pitch and decay.
 */
#ifndef FD_VOICE_H
#define FD_VOICE_H

#include <stdbool.h>
#include <stdint.h>

#include "fd_engine.h"

#define FD_KS_LEN 4096 /* waveguide line: down to sr / 4096 Hz (47 Hz at 192 kHz) */
#define FD_MODES 6

typedef struct {
    uint8_t model;
    float tune;   /* semitones, after the hit's note, track tune and vintage */
    float decay, sweep, stime, tone, color, snap, drive, attack;
    float gain;   /* velocity x accent (the layer's level is applied later) */
} fd_hit_t;

typedef struct {
    bool active;
    uint8_t model;
    float sr;
    fd_hit_t h;
    float f0;               /* Hz */
    float penv, pcoef;      /* pitch envelope */
    float amp, acoef;       /* amp envelope (decay) */
    float amp2, acoef2;     /* a faster one (bodies, mod index) */
    float att, att_inc;     /* attack ramp */
    float fade, fade_coef;  /* 1, or fading out (retrigger, choke) */
    float drive_k, drive_n; /* tanh(x k) / n */
    uint32_t t;             /* samples since the hit */
    uint32_t rng;
    float ph[6];            /* oscillator phases */
    float z[6];             /* filter states */
    float svf[2];           /* a band-pass (SVF) */
    float svf_g, svf_k;
    float hp;               /* one-pole high-pass state */
    float lpc;              /* one-pole coefficient */
    /* MODAL */
    float my1[FD_MODES], my2[FD_MODES], ma1[FD_MODES], ma2[FD_MODES], mb[FD_MODES], mg[FD_MODES];
    float mratio[FD_MODES], mdec[FD_MODES];
    uint8_t mctrl;
    /* TUBE */
    float ks[FD_KS_LEN];
    uint16_t kpos;
    float kfb, klp;
    /* GRIT */
    float hold;
    uint16_t hold_n, hold_left, chop_left;
    bool chop_mute;
} fd_voice_t;

void fd_voice_start(fd_voice_t *v, const fd_hit_t *h, float sr, uint32_t seed);
/* Fade out over ~ms (a retrigger or a choke). */
void fd_voice_release(fd_voice_t *v, float ms);
/* Adds n samples of the hit into out (mono). Ends itself (active = false) when silent. */
void fd_voice_render(fd_voice_t *v, float *out, uint32_t n);

#endif /* FD_VOICE_H */
