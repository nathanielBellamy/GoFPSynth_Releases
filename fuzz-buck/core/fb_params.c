/*
 * fb_params.c - Every Fuzz Buck setting (gf_params.h). IDs are frozen: append only.
 * test_fb_params.c freezes (key, id, kind, count) so a renumbering can't slip in.
 */
#include "fb_engine.h"
#include "fb_patches.h"
#include "gf_nudge.h"

#include <string.h>

static const char *const k_saws[] = {"1", "3", "5", "7"};
static const char *const k_phase[] = {"Random", "Free", "Reset"};
static const char *const k_fmode[FB_NUM_FILTERS] = {"LP24", "LP12", "BP12", "HP12"};
static const char *const k_lshape[FB_NUM_LFO_SHAPES] = {"Sine", "Triangle", "Saw", "Square", "S&H", "Drift"};
static const char *const k_lsync[FB_NUM_LSYNC] = {"Free", "Key", "Beat"};
static const char *const k_voices[FB_NUM_VOICE_CAPS] = {"8", "16", "32", "64", "128"};
static const char *const k_play[] = {"Poly", "Mono", "Legato"};
static const char *const k_vmode[] = {"Mono", "Stereo"};

const char *const fb_mod_dest_names[FB_MOD_NDEST] = {
    "Level", "Pan", "Cutoff", "Reso", "Env amt", "Drive", "Fold", "Detune", "Saw mix", "Sub", "Noise", "Fuzz", "Crush",
    "Fz tone", "Fz mix", "Glitch", "LFO rate", "Vibrato", "Tremolo", "Width", "Motion", "Chorus", "Reverb", "Fine", "Vintage"};
const char *const fb_mod_dest_keys[FB_MOD_NDEST] = {
    "part.level", "part.pan", "filter.cutoff", "filter.reso", "filter.env", "voice.drive", "voice.fold", "osc.detune",
    "osc.mix", "osc.sub", "osc.noise", "fuzz.drive", "fuzz.crush", "fuzz.tone", "fuzz.mix", "fuzz.glitch", "lfo.rate",
    "lfo.pitch", "lfo.amp", "stereo.width", "stereo.motion", "part.chorus", "part.reverb", "osc.fine", "vintage"};
const char *const fb_mod_mdest_names[FB_MOD_NMDEST] = {"Volume", "Ch level", "Ch depth", "Ch rate", "Rv level", "Rv size", "Rv damp"};
const char *const fb_mod_mdest_keys[FB_MOD_NMDEST] = {"master.volume", "chorus.level", "chorus.depth", "chorus.rate",
                                                      "reverb.level", "reverb.size", "reverb.damp"};

/* Row helpers: per-part row n starts at FB_ID_PART0 + 16 n. */
#define PART_ID(n) ((uint16_t)(FB_ID_PART0 + GF_PARTS * (n)))
#define LIST(l) GF_KIND_LIST, GF_CURVE_LIN, GF_UNIT_NONE
#define NLABELS(l) (uint8_t)(sizeof(l) / sizeof(l[0]))

#define G GF_SCOPE_GLOBAL
#define P GF_SCOPE_PART
#define F GF_KIND_FLOAT
#define I GF_KIND_INT
#define T GF_KIND_TOGGLE
#define LIN GF_CURVE_LIN
#define EXP GF_CURVE_EXP
#define SQR GF_CURVE_SQR
#define CUBE GF_CURVE_CUBE
#define FADER GF_CURVE_FADER
#define V GF_PF_VOICE

/* {id, slot, key, name, short, scope, kind, curve, unit, flags, count, min, max, def, labels} */
static const gf_param_t k_params[] = {
    /* ---- globals (0..31) ---- */
    {0, FB_G_MASTER, "master.volume", "Master volume", "Master", G, F, FADER, GF_UNIT_DB, 0, 0, -60, 6, 0, NULL},
    {1, FB_G_CHRATE, "chorus.rate", "Chorus rate", "ChRate", G, F, EXP, GF_UNIT_HZ, 0, 0, 0.05f, 5, 0.45f, NULL},
    {2, FB_G_CHDEPTH, "chorus.depth", "Chorus depth", "ChDepth", G, F, LIN, GF_UNIT_PCT, 0, 0, 0, 1, 0.55f, NULL},
    {3, FB_G_CHLEVEL, "chorus.level", "Chorus level", "Chorus", G, F, LIN, GF_UNIT_PCT, 0, 0, 0, 1, 0.8f, NULL},
    {4, FB_G_RVSIZE, "reverb.size", "Reverb size", "RvSize", G, F, LIN, GF_UNIT_PCT, 0, 0, 0, 1, 0.6f, NULL},
    {5, FB_G_RVDAMP, "reverb.damp", "Reverb damping", "RvDamp", G, F, LIN, GF_UNIT_PCT, 0, 0, 0, 1, 0.45f, NULL},
    {6, FB_G_RVLEVEL, "reverb.level", "Reverb level", "Reverb", G, F, LIN, GF_UNIT_PCT, 0, 0, 0, 1, 0.7f, NULL},
    /* binaural voices the pool may use (a mono voice takes half of one): CPU per project */
    {7, FB_G_VOICES, "voices", "Voices", "Voices", G, LIST(k_voices), 0, FB_NUM_VOICE_CAPS, 0, FB_NUM_VOICE_CAPS - 1,
     FB_NUM_VOICE_CAPS - 1, k_voices},

    /* ---- per part: oscillators ---- */
    {PART_ID(0), FB_P_SAWS, "osc.saws", "Saws", "Saws", P, LIST(k_saws), V, NLABELS(k_saws), 0, 3, 3, k_saws},
    {PART_ID(1), FB_P_DETUNE, "osc.detune", "Detune", "Detune", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.35f, NULL},
    {PART_ID(2), FB_P_MIX, "osc.mix", "Saw mix", "Mix", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.6f, NULL},
    {PART_ID(3), FB_P_SUB, "osc.sub", "Sub", "Sub", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0, NULL},
    {PART_ID(4), FB_P_NOISE, "osc.noise", "Noise", "Noise", P, F, SQR, GF_UNIT_PCT, V, 0, 0, 1, 0, NULL},
    {PART_ID(5), FB_P_PHASE, "osc.phase", "Saw phase", "Phase", P, LIST(k_phase), V, NLABELS(k_phase), 0, 2, 0, k_phase},
    {PART_ID(6), FB_P_OCTAVE, "osc.octave", "Octave", "Octave", P, I, LIN, GF_UNIT_OCT, V, 0, -2, 2, 0, NULL},
    {PART_ID(7), FB_P_TUNE, "osc.tune", "Transpose", "Transp", P, I, LIN, GF_UNIT_ST, V, 0, -12, 12, 0, NULL},
    {PART_ID(8), FB_P_FINE, "osc.fine", "Fine tune", "Fine", P, F, LIN, GF_UNIT_CENTS, V, 0, -50, 50, 0, NULL},
    /* drive / fold */
    {PART_ID(9), FB_P_DRIVE, "voice.drive", "Drive", "Drive", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.25f, NULL},
    {PART_ID(10), FB_P_FOLD, "voice.fold", "Fold", "Fold", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0, NULL},
    /* filter */
    {PART_ID(11), FB_P_FMODE, "filter.mode", "Filter mode", "FMode", P, LIST(k_fmode), V, FB_NUM_FILTERS, 0, 3, 0, k_fmode},
    {PART_ID(12), FB_P_CUTOFF, "filter.cutoff", "Cutoff", "Cutoff", P, F, EXP, GF_UNIT_HZ, V, 0, 20, 20000, 2400, NULL},
    {PART_ID(13), FB_P_RESO, "filter.reso", "Resonance", "Reso", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.2f, NULL},
    {PART_ID(14), FB_P_FENV, "filter.env", "Filter env amount", "EnvMod", P, F, LIN, GF_UNIT_BIPCT, V, 0, -1, 1, 0.35f, NULL},
    {PART_ID(15), FB_P_FKEY, "filter.key", "Key track", "KeyTrk", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.5f, NULL},
    {PART_ID(16), FB_P_FVEL, "filter.vel", "Filter velocity", "FVel", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.25f, NULL},
    {PART_ID(17), FB_P_FA, "fenv.attack", "Filter attack", "F Att", P, F, CUBE, GF_UNIT_SEC, V, 0, 0.0005f, 10, 0.003f, NULL},
    {PART_ID(18), FB_P_FD, "fenv.decay", "Filter decay", "F Dec", P, F, CUBE, GF_UNIT_SEC, V, 0, 0.001f, 10, 0.45f, NULL},
    {PART_ID(19), FB_P_FS, "fenv.sustain", "Filter sustain", "F Sus", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.25f, NULL},
    {PART_ID(20), FB_P_FR, "fenv.release", "Filter release", "F Rel", P, F, CUBE, GF_UNIT_SEC, V, 0, 0.001f, 10, 0.4f, NULL},
    /* amp */
    {PART_ID(21), FB_P_AA, "amp.attack", "Attack", "Attack", P, F, CUBE, GF_UNIT_SEC, V, 0, 0.0005f, 10, 0.004f, NULL},
    {PART_ID(22), FB_P_AD, "amp.decay", "Decay", "Decay", P, F, CUBE, GF_UNIT_SEC, V, 0, 0.001f, 10, 0.6f, NULL},
    {PART_ID(23), FB_P_AS, "amp.sustain", "Sustain", "Sustain", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.8f, NULL},
    {PART_ID(24), FB_P_AR, "amp.release", "Release", "Release", P, F, CUBE, GF_UNIT_SEC, V, 0, 0.001f, 10, 0.35f, NULL},
    {PART_ID(25), FB_P_AVEL, "amp.vel", "Velocity", "Velo", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.5f, NULL},
    /* LFO (one per part) */
    {PART_ID(26), FB_P_LSHAPE, "lfo.shape", "LFO shape", "LShape", P, LIST(k_lshape), 0, FB_NUM_LFO_SHAPES, 0, 5, 1, k_lshape},
    {PART_ID(27), FB_P_LRATE, "lfo.rate", "LFO rate", "LRate", P, F, EXP, GF_UNIT_HZ, 0, 0, 0.05f, 30, 4.5f, NULL},
    {PART_ID(28), FB_P_LDELAY, "lfo.delay", "LFO fade-in", "LDelay", P, F, SQR, GF_UNIT_SEC, 0, 0, 0, 5, 0, NULL},
    {PART_ID(29), FB_P_LSYNC, "lfo.sync", "LFO sync", "LSync", P, LIST(k_lsync), 0, FB_NUM_LSYNC, 0, FB_NUM_LSYNC - 1, 0, k_lsync},
    {PART_ID(30), FB_P_LPITCH, "lfo.pitch", "LFO to pitch", "L>Pitch", P, F, SQR, GF_UNIT_ST, V, 0, 0, 12, 0, NULL},
    {PART_ID(31), FB_P_LCUT, "lfo.cutoff", "LFO to cutoff", "L>Cut", P, F, SQR, GF_UNIT_ST, V, 0, 0, 48, 0, NULL},
    {PART_ID(32), FB_P_LAMP, "lfo.amp", "LFO to amp", "L>Amp", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0, NULL},
    {PART_ID(33), FB_P_LDET, "lfo.detune", "LFO to detune", "L>Det", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0, NULL},
    /* performance */
    {PART_ID(34), FB_P_WHEEL, "mod.wheel", "Mod wheel vibrato", "Wheel", P, F, SQR, GF_UNIT_ST, V, 0, 0, 2, 0.5f, NULL},
    {PART_ID(35), FB_P_AT, "mod.pressure", "Pressure to cutoff", "AT>Cut", P, F, LIN, GF_UNIT_ST, V, 0, 0, 48, 12, NULL},
    {PART_ID(36), FB_P_BEND, "mod.bend", "Bend range", "Bend", P, I, LIN, GF_UNIT_ST, V, 0, 0, 24, 2, NULL},
    {PART_ID(37), FB_P_PLAY, "play.mode", "Play mode", "Play", P, LIST(k_play), 0, 3, 0, 2, 0, k_play},
    {PART_ID(38), FB_P_GLIDE, "play.glide", "Glide", "Glide", P, F, SQR, GF_UNIT_SEC, V, 0, 0, 2, 0, NULL},
    /* stereo (binaural) voices and analog drift */
    {PART_ID(39), FB_P_VMODE, "voice.mode", "Voice mode", "VMode", P, LIST(k_vmode), V, 2, 0, 1, 1, k_vmode},
    {PART_ID(40), FB_P_SWIDTH, "stereo.width", "Stereo width", "Width", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.7f, NULL},
    {PART_ID(41), FB_P_SMOTION, "stereo.motion", "Stereo motion", "Motion", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.35f, NULL},
    {PART_ID(42), FB_P_SRATE, "stereo.rate", "Motion rate", "MRate", P, F, EXP, GF_UNIT_HZ, V, 0, 0.02f, 4, 0.3f, NULL},
    {PART_ID(43), FB_P_DRIFT, "drift", "Analog drift", "Drift", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.3f, NULL},
    /* fuzz (per part, after the voices) */
    {PART_ID(44), FB_P_FZDRIVE, "fuzz.drive", "Fuzz drive", "Fuzz", P, F, LIN, GF_UNIT_PCT, 0, 0, 0, 1, 0.3f, NULL},
    {PART_ID(45), FB_P_FZCRUSH, "fuzz.crush", "Crush", "Crush", P, F, LIN, GF_UNIT_PCT, 0, 0, 0, 1, 0, NULL},
    {PART_ID(46), FB_P_FZTONE, "fuzz.tone", "Fuzz tone", "Tone", P, F, LIN, GF_UNIT_PCT, 0, 0, 0, 1, 0.6f, NULL},
    {PART_ID(47), FB_P_FZMIX, "fuzz.mix", "Fuzz mix", "Wet", P, F, LIN, GF_UNIT_PCT, 0, 0, 0, 1, 0.3f, NULL},
    {PART_ID(48), FB_P_FZGLITCH, "fuzz.glitch", "Glitch", "Glitch", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0, NULL},
    /* mixer (not part of a patch: fb_param_in_patch) */
    {PART_ID(49), FB_P_LEVEL, "part.level", "Level", "Level", P, F, FADER, GF_UNIT_DB, 0, 0, -60, 6, 0, NULL},
    {PART_ID(50), FB_P_PAN, "part.pan", "Pan", "Pan", P, F, LIN, GF_UNIT_PAN, 0, 0, -1, 1, 0, NULL},
    {PART_ID(51), FB_P_MUTE, "part.mute", "Mute", "Mute", P, T, LIN, GF_UNIT_NONE, 0, 0, 0, 1, 0, NULL},
    {PART_ID(52), FB_P_CHORUS, "part.chorus", "Chorus send", "ChSend", P, F, LIN, GF_UNIT_PCT, 0, 0, 0, 1, 0.35f, NULL},
    {PART_ID(53), FB_P_REVERB, "part.reverb", "Reverb send", "RvSend", P, F, LIN, GF_UNIT_PCT, 0, 0, 0, 1, 0.2f, NULL},
    /* the factory patch last loaded (the LCD shows its name; not automatable) */
    {PART_ID(54), FB_P_PATCH, "part.patch", "Patch", "Patch", P, LIST(fb_patch_names), GF_PF_NOAUTO,
     FB_PATCH_COUNT, 0, FB_PATCH_COUNT - 1, 0, fb_patch_names},
    /* mixer: solo (gf_mix.h; not part of a patch) */
    {PART_ID(55), FB_P_SOLO, "part.solo", "Solo", "Solo", P, T, LIN, GF_UNIT_NONE, 0, 0, 0, 1, 0, NULL},
    /* mixer: enabled (Parts 1, 2 by default), solo safe (gf_mix.h; not part of a patch) */
    {PART_ID(56), FB_P_ON, "part.on", "Enabled", "On", P, T, LIN, GF_UNIT_NONE, GF_PF_DEF_LAYER, 0, 0, 1, 0, NULL},
    {PART_ID(57), FB_P_SAFE, "part.safe", "Solo safe", "Safe", P, T, LIN, GF_UNIT_NONE, 0, 0, 0, 1, 0, NULL},
    /* LFO latched to the beat (lfo.sync Beat): its length */
    {PART_ID(58), FB_P_LDIV, "lfo.division", "LFO division", "LDiv", P, LIST(fb_ldiv_names), 0, FB_NUM_LDIVS, 0,
     FB_NUM_LDIVS - 1, 6, fb_ldiv_names},
    /* Vintage: ages the whole voice (drift, tolerance between voices, wow / flutter, hiss, softer highs) */
    {PART_ID(59), FB_P_VINTAGE, "vintage", "Vintage", "Vintage", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0, NULL},
    /* mixer: nudge, the part's MIDI that much late (gf_nudge.h: flams across parts; not part of a patch) */
    {PART_ID(60), FB_P_NUDGE, "part.nudge", "Nudge", "Nudge", P, F, LIN, GF_UNIT_SEC, 0, 0, 0, GF_NUDGE_MAX, 0, NULL},
    /* ---- audio-reactive modulation (gf_mod.h): 4 slots per part, then 4 on the master ---- */
    GF_MOD_PART_ROWS(PART_ID(61), FB_P_MOD0, GF_MOD_NSRC_SYNTH, gf_mod_src_synth, FB_MOD_NDEST, fb_mod_dest_names),
    GF_MOD_MASTER_ROWS(PART_ID(61 + GF_MOD_NROWS), FB_G_MOD0, GF_MOD_NSRC_SYNTH, gf_mod_src_synth, FB_MOD_NMDEST,
                       fb_mod_mdest_names),
    /* mixer: a pre-fader copy of the part to Out 2..8 (it stays in the main mix: a sidechain key) */
    {PART_ID(61 + GF_MOD_NROWS) + GF_MOD_NROWS, FB_P_OUT, "part.output", "Copy to out", "CopyOut", GF_SCOPE_PART, GF_KIND_LIST, GF_CURVE_LIN, GF_UNIT_NONE, GF_PF_NOAUTO, GF_OUT_NAMES_COUNT, 0, GF_OUT_NAMES_COUNT - 1, 0, gf_out_names},
};

const gf_param_table_t fb_params = {k_params, sizeof k_params / sizeof k_params[0], PART_ID(61 + GF_MOD_NROWS) + GF_MOD_NROWS + GF_PARTS};

bool fb_param_in_patch(const gf_param_t *p)
{
    if (p->scope != GF_SCOPE_PART) return false;
    if (p->slot >= FB_P_MOD0) return false; /* modulation belongs to the song, not the sound */
    switch (p->slot) {
    case FB_P_LEVEL:
    case FB_P_PAN:
    case FB_P_MUTE:
    case FB_P_SOLO:
    case FB_P_ON:
    case FB_P_SAFE:
    case FB_P_NUDGE:
    case FB_P_PATCH: return false;
    default: return true;
    }
}
