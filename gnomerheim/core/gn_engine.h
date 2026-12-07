/*
 * gn_engine.h - The family's second engine (plan S7): an Oberheim-style poly. Name:
 * "Gnomerheim".
 *
 * Per voice: two band-limited VCOs (saw / pulse with PWM / triangle; osc 2 transposed,
 * detuned, optionally hard-synced to osc 1 (band-limited), osc 2 cross-modulating osc 1's
 * frequency) + noise -> a SEM-style 12 dB state-variable filter whose mode morphs low-pass ->
 * notch -> high-pass (or band-pass) -> amp envelope -> pan. Each voice has its own "slop" (a
 * fixed random tuning, cutoff and pan offset: the character of a rack of SEM modules), and
 * Vintage ages it further (drift, wow / flutter, hiss, softer highs). Poly, or Unison (4 voices
 * a note).
 *
 * Stereo (binaural) voices, as in Fuzz Buck: a voice is mono (1 chain) or stereo (2 chains, a
 * left and a right, each a whole voice). The two sides drift apart by independent slow random
 * walks (pitch, osc 2's detune, pulse width, cutoff, pan, envelope times: stereo.motion at
 * stereo.rate) and sit stereo.width apart around the part's pan. Per part: an LFO (free, key or beat sync), a Juno-style chorus (Off / I / II / I+II).
 * A limiter at the end. Multitimbral: 16 parts like every family synth.
 *
 * Size knobs (compile switches, like Fuzz Buck's): GN_CHAINS (the pool: 256 = 128 binaural voices
 * on a desktop), GN_PART_CHAINS (most chains one part may hold: past it a part steals from
 * itself), GN_MAX_PARTS (parts that can be enabled), GN_MAX_SR (buffer sizing). The "voices"
 * setting caps the pool at run time (binaural voices: 2 chains each).
 *
 * Same rules as Fuzz Buck: no malloc, float in the per-sample path, an rng per owner.
 */
#ifndef GN_ENGINE_H
#define GN_ENGINE_H

#include "gf_engine.h"
#include "gf_mod.h"
#include "gf_params.h"

#ifndef GN_CHAINS
#define GN_CHAINS 256
#endif
#ifndef GN_PART_CHAINS
#define GN_PART_CHAINS GN_CHAINS
#endif
#ifndef GN_MAX_PARTS
#define GN_MAX_PARTS GF_PARTS
#endif
#ifndef GN_MAX_SR
#define GN_MAX_SR 192000
#endif
#define GN_CTRL 32

extern const synth_engine_t gn_engine;
extern const gf_param_table_t gn_params;

enum {
    GN_P_O1WAVE, GN_P_O1PW, GN_P_O2WAVE, GN_P_O2PW, GN_P_O2SEMI, GN_P_O2DET, GN_P_O2SYNC, GN_P_OMIX, GN_P_NOISE,
    GN_P_CUTOFF, GN_P_RESO, GN_P_FMODE, GN_P_FBP, GN_P_FENV, GN_P_FKEY,
    GN_P_FA, GN_P_FD, GN_P_FS, GN_P_FR, GN_P_AA, GN_P_AD, GN_P_AS, GN_P_AR, GN_P_VEL,
    GN_P_LSHAPE, GN_P_LRATE, GN_P_LPITCH, GN_P_LPWM, GN_P_LCUT,
    GN_P_PLAY, GN_P_GLIDE, GN_P_SLOP, GN_P_SPREAD, GN_P_BEND, GN_P_WHEEL,
    GN_P_LEVEL, GN_P_PAN, GN_P_MUTE, GN_P_PATCH, GN_P_SOLO, GN_P_ON, GN_P_SAFE,
    GN_P_XMOD, GN_P_LSYNC, GN_P_LDIV, GN_P_LDELAY, GN_P_LDPITCH, GN_P_LDCUT, GN_P_AT, GN_P_CHORUS, GN_P_VINTAGE,
    GN_P_FVEL, GN_P_UDETUNE,
    GN_P_VMODE, GN_P_SWIDTH, GN_P_SMOTION, GN_P_SRATE,
    GN_P_NUDGE,
    GN_P_MOD0, /* audio-reactive modulation: GF_MOD_NROWS rows (gf_mod.h) */
    GN_P_OUT = GN_P_MOD0 + GF_MOD_NROWS, /* part.output: a pre-fader copy to Out 2..8 */
    GN_NP
};
enum { GN_G_MASTER, GN_G_VOICES, GN_G_MOD0 /* the master's modulation slots */, GN_NG = GN_G_MOD0 + GF_MOD_NROWS };

/* Audio-reactive modulation destinations ("modN.dest", "master.modN.dest"): labels and keys. */
#define GN_MOD_NDEST 22
#define GN_MOD_NMDEST 2 /* Volume, All cutoff (every part's) */
extern const char *const gn_mod_dest_names[GN_MOD_NDEST], *const gn_mod_dest_keys[GN_MOD_NDEST];
extern const char *const gn_mod_mdest_names[GN_MOD_NMDEST], *const gn_mod_mdest_keys[GN_MOD_NMDEST];
enum { GN_WAVE_SAW, GN_WAVE_PULSE, GN_WAVE_TRI };
enum { GN_LFO_TRI, GN_LFO_SQUARE, GN_LFO_SH, GN_LFO_SINE, GN_LFO_SAW, GN_LFO_DRIFT, GN_NUM_LFO_SHAPES };
enum { GN_LSYNC_FREE, GN_LSYNC_KEY, GN_LSYNC_BEAT, GN_NUM_LSYNC };
enum { GN_PLAY_POLY, GN_PLAY_UNISON };
enum { GN_VOICE_MONO, GN_VOICE_STEREO };
enum { GN_CHORUS_OFF, GN_CHORUS_I, GN_CHORUS_II, GN_CHORUS_I_II, GN_NUM_CHORUS };
/* LFO divisions (lfo.division, for Beat sync): their length in quarter notes (Fuzz Buck's). */
#define GN_NUM_LDIVS 15
extern const float gn_ldiv_beats[GN_NUM_LDIVS];
extern const char *const gn_ldiv_names[GN_NUM_LDIVS];
/* "voices": binaural voices (2 chains each; a mono voice takes 1) the pool may use (CPU per
 * project, like Fuzz Buck's). */
#define GN_NUM_VOICE_CAPS 5
extern const uint16_t gn_voice_caps[GN_NUM_VOICE_CAPS];

#define GN_PATCH_COUNT 24
extern const char *const gn_patch_names[GN_PATCH_COUNT];
struct gf_param;
/* The most chains one part may hold (8..GN_CHAINS; GN_PART_CHAINS at init): a part over it
 * steals from itself, so one part can't starve the others. New notes only: nothing is cut. */
void gn_set_part_chain_limit(void *st, uint16_t chains);

/* Is this per-part parameter part of a patch (the sound), or of the mixer (level, pan, mute, solo, on, safe)? */
bool gn_param_in_patch(const gf_param_t *p);

void gn_patch_values(uint8_t index, void (*set)(void *ctx, const struct gf_param *p, float plain), void *ctx);
/* Every key of factory patch `index` names a setting of the sound, its value in range (tests). */
bool gn_patch_valid(uint8_t index);

#endif /* GN_ENGINE_H */
