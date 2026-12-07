/*
 * fb_engine.h - Fuzz Buck: the family's first engine. Multitimbral supersaw, buzzy and fuzzy
 * (fuzz-buck/plan.md).
 *
 * Signal path, per chain (a mono supersaw voice; a stereo voice is two chains):
 *   7 PolyBLEP saws (JP-8000 detune curve) + sub + noise -> drive / fold -> glitch -> filter
 *   (LP24 ladder, or SVF LP12 / BP / HP) -> amp envelope -> pan
 * per part: fuzz (drive, crush, tone, mix) -> level -> chorus / reverb sends
 * master: stereo chorus + FDN reverb returns -> volume -> limiter.
 *
 * Control rate is FB_CTRL samples: LFOs, filter envelope, glide, drift and stereo motion run
 * there; saws, filter and amp envelope run per sample (coefficients interpolated).
 *
 * Size knobs (compile switches, like midi-ranger's MR_ ones): FB_CHAINS (voice pool: 256 =
 * 128 binaural voices on a desktop; the boards build 16), FB_PART_CHAINS (most chains one part
 * may hold), FB_MAX_PARTS (parts that can be enabled: the boards build 2), FB_SAWS (7, or 3 for
 * "lite"), FB_MAX_SR (buffer sizing), FB_REVERB (0 = no reverb). The "voices" setting caps the
 * pool at run time (a project trades polyphony for CPU), and so does a board's CPU governor.
 */
#ifndef FB_ENGINE_H
#define FB_ENGINE_H

#include "gf_engine.h"
#include "gf_mod.h"
#include "gf_params.h"

#ifndef FB_CHAINS
#define FB_CHAINS 256
#endif
#ifndef FB_PART_CHAINS
#define FB_PART_CHAINS FB_CHAINS
#endif
#ifndef FB_MAX_PARTS
#define FB_MAX_PARTS GF_PARTS
#endif
#ifndef FB_SAWS
#define FB_SAWS 7
#endif
#ifndef FB_MAX_SR
#define FB_MAX_SR 192000
#endif
#ifndef FB_REVERB
#define FB_REVERB 1
#endif
#define FB_CTRL 32 /* control period, samples */

extern const synth_engine_t fb_engine;
extern const gf_param_table_t fb_params;

/* Per-part slots (gf_param_t.slot). */
enum {
    FB_P_SAWS, FB_P_DETUNE, FB_P_MIX, FB_P_SUB, FB_P_NOISE, FB_P_PHASE, FB_P_OCTAVE, FB_P_TUNE, FB_P_FINE,
    FB_P_DRIVE, FB_P_FOLD,
    FB_P_FMODE, FB_P_CUTOFF, FB_P_RESO, FB_P_FENV, FB_P_FKEY, FB_P_FVEL,
    FB_P_FA, FB_P_FD, FB_P_FS, FB_P_FR,
    FB_P_AA, FB_P_AD, FB_P_AS, FB_P_AR, FB_P_AVEL,
    FB_P_LSHAPE, FB_P_LRATE, FB_P_LDELAY, FB_P_LSYNC, FB_P_LPITCH, FB_P_LCUT, FB_P_LAMP, FB_P_LDET,
    FB_P_WHEEL, FB_P_AT, FB_P_BEND,
    FB_P_PLAY, FB_P_GLIDE,
    FB_P_VMODE, FB_P_SWIDTH, FB_P_SMOTION, FB_P_SRATE, FB_P_DRIFT,
    FB_P_FZDRIVE, FB_P_FZCRUSH, FB_P_FZTONE, FB_P_FZMIX, FB_P_FZGLITCH,
    FB_P_LEVEL, FB_P_PAN, FB_P_MUTE, FB_P_CHORUS, FB_P_REVERB,
    FB_P_PATCH,
    FB_P_SOLO, FB_P_ON, FB_P_SAFE,
    FB_P_LDIV, FB_P_VINTAGE,
    FB_P_NUDGE,
    FB_P_MOD0, /* audio-reactive modulation: GF_MOD_NROWS rows (gf_mod.h) */
    FB_P_OUT = FB_P_MOD0 + GF_MOD_NROWS, /* part.output: a pre-fader copy to Out 2..8 */
    FB_NP
};
/* Global slots. */
enum { FB_G_MASTER, FB_G_CHRATE, FB_G_CHDEPTH, FB_G_CHLEVEL, FB_G_RVSIZE, FB_G_RVDAMP, FB_G_RVLEVEL, FB_G_VOICES,
       FB_G_MOD0, /* the master's modulation slots: GF_MOD_NROWS rows */
       FB_NG = FB_G_MOD0 + GF_MOD_NROWS };

/* Audio-reactive modulation destinations ("modN.dest", "master.modN.dest"): labels and keys. */
#define FB_MOD_NDEST 25
#define FB_MOD_NMDEST 7
extern const char *const fb_mod_dest_names[FB_MOD_NDEST], *const fb_mod_dest_keys[FB_MOD_NDEST];
extern const char *const fb_mod_mdest_names[FB_MOD_NMDEST], *const fb_mod_mdest_keys[FB_MOD_NMDEST];

/* List values. */
enum { FB_FILTER_LP24, FB_FILTER_LP12, FB_FILTER_BP12, FB_FILTER_HP12, FB_NUM_FILTERS };
enum { FB_PHASE_RANDOM, FB_PHASE_FREE, FB_PHASE_RESET };
enum { FB_LFO_SINE, FB_LFO_TRI, FB_LFO_SAW, FB_LFO_SQUARE, FB_LFO_SH, FB_LFO_DRIFT, FB_NUM_LFO_SHAPES };
enum { FB_LSYNC_FREE, FB_LSYNC_KEY, FB_LSYNC_BEAT, FB_NUM_LSYNC };
/* LFO divisions (lfo.division, for Beat sync): their length in quarter notes. */
#define FB_NUM_LDIVS 15
extern const float fb_ldiv_beats[FB_NUM_LDIVS];
extern const char *const fb_ldiv_names[FB_NUM_LDIVS];
/* "voices": binaural voices (2 chains each; a mono voice takes 1) the pool may use. */
#define FB_NUM_VOICE_CAPS 5
extern const uint16_t fb_voice_caps[FB_NUM_VOICE_CAPS];
enum { FB_PLAY_POLY, FB_PLAY_MONO, FB_PLAY_LEGATO };
enum { FB_VOICE_MONO, FB_VOICE_STEREO };

/* Param ID helpers (the table's stable IDs). */
#define FB_ID_GLOBAL0 0   /* globals: 0..31 */
#define FB_ID_PART0 32    /* per-part rows: 32 + 16 * row */

/* The voice pool's size at run time, 1..FB_CHAINS (a board's CPU governor lowers it when a
 * block runs late: voices drop, not audio). Chains above the limit (or above the "voices"
 * setting's cap) fade out. fb_chain_limit is the governor's limit; the pool in use is the
 * smaller of that and the cap (gf_engine_status_t.chains_total). */
void fb_set_chain_limit(void *st, uint16_t chains);
uint16_t fb_chain_limit(const void *st);
/* The most chains one part may hold (2..FB_CHAINS; FB_PART_CHAINS at init): a part over it
 * steals from itself, so one part can't starve the others. New notes only: nothing is cut. */
void fb_set_part_chain_limit(void *st, uint16_t chains);

/* Is this per-part parameter part of a patch (the sound), or of the mixer (level, pan, mute, solo, on, safe)? */
bool fb_param_in_patch(const gf_param_t *p);

#endif /* FB_ENGINE_H */
