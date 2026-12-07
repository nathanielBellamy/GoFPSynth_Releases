/*
 * gn_params.c - Gnomerheim's settings (gf_params.h) and factory patches. IDs frozen: append only
 * (test_gn_params freezes them). Keys follow the family's naming where the meaning is the same
 * ("filter.cutoff", "amp.attack", "part.level"...), so tools and the generic editor treat them alike.
 */
#include <string.h>

#include "gn_engine.h"
#include "gf_nudge.h"

const float gn_ldiv_beats[GN_NUM_LDIVS] = {16.f,  8.f,  4.f,   2.f,       4.f / 3.f, 1.5f,      1.f,   2.f / 3.f,
                                           0.75f, 0.5f, 1.f / 3.f, 0.375f, 0.25f,     1.f / 6.f, 0.125f};
const char *const gn_ldiv_names[GN_NUM_LDIVS] = {"4 bars", "2 bars", "1 bar", "1/2",  "1/2T",  "1/4D", "1/4", "1/4T",
                                                 "1/8D",   "1/8",    "1/8T",  "1/16D", "1/16", "1/16T", "1/32"};
const uint16_t gn_voice_caps[GN_NUM_VOICE_CAPS] = {8, 16, 32, 64, 128};

const char *const gn_mod_dest_names[GN_MOD_NDEST] = {
    "Level", "Pan", "Cutoff", "Reso", "Env amt", "Mode", "Osc mix", "PW 1", "PW 2", "Detune", "X-Mod", "Noise", "Slop",
    "Spread", "LFO rate", "Vibrato", "LFO>Cut", "LFO>PWM", "Vintage", "Uni det", "Width", "Motion"};
const char *const gn_mod_dest_keys[GN_MOD_NDEST] = {
    "part.level", "part.pan", "filter.cutoff", "filter.reso", "filter.env", "filter.mode", "osc.mix", "osc1.pw",
    "osc2.pw", "osc2.detune", "osc.xmod", "osc.noise", "voice.slop", "voice.spread", "lfo.rate", "lfo.pitch",
    "lfo.cutoff", "lfo.pwm", "vintage", "unison.detune", "stereo.width", "stereo.motion"};
const char *const gn_mod_mdest_names[GN_MOD_NMDEST] = {"Volume", "All cut"};
const char *const gn_mod_mdest_keys[GN_MOD_NMDEST] = {"master.volume", "filter.cutoff"}; /* every part's (gn_engine.c) */

static const char *const k_wave[] = {"Saw", "Pulse", "Triangle"};
static const char *const k_lshape[GN_NUM_LFO_SHAPES] = {"Triangle", "Square", "S&H", "Sine", "Saw", "Drift"};
static const char *const k_lsync[GN_NUM_LSYNC] = {"Free", "Key", "Beat"};
static const char *const k_chorus[GN_NUM_CHORUS] = {"Off", "I", "II", "I+II"};
static const char *const k_voices[GN_NUM_VOICE_CAPS] = {"8", "16", "32", "64", "128"};
static const char *const k_play[] = {"Poly", "Unison"};
static const char *const k_vmode[] = {"Mono", "Stereo"};

#define PART_ID(n) ((uint16_t)(32 + GF_PARTS * (n)))
#define P GF_SCOPE_PART
#define F GF_KIND_FLOAT
#define I GF_KIND_INT
#define T GF_KIND_TOGGLE
#define L GF_KIND_LIST
#define LIN GF_CURVE_LIN
#define EXP GF_CURVE_EXP
#define SQR GF_CURVE_SQR
#define CUBE GF_CURVE_CUBE
#define V GF_PF_VOICE
#define NONE GF_UNIT_NONE

static const gf_param_t k_params[] = {
    {0, GN_G_MASTER, "master.volume", "Master volume", "Master", GF_SCOPE_GLOBAL, F, GF_CURVE_FADER, GF_UNIT_DB, 0, 0, -60, 6, 0, NULL},
    /* the voice pool a project may use (CPU per project) */
    {1, GN_G_VOICES, "voices", "Voices", "Voices", GF_SCOPE_GLOBAL, L, LIN, NONE, 0, GN_NUM_VOICE_CAPS, 0,
     GN_NUM_VOICE_CAPS - 1, GN_NUM_VOICE_CAPS - 1, k_voices},
    /* oscillators */
    {PART_ID(0), GN_P_O1WAVE, "osc1.wave", "Osc 1 wave", "Wave 1", P, L, LIN, NONE, V, 3, 0, 2, 0, k_wave},
    {PART_ID(1), GN_P_O1PW, "osc1.pw", "Osc 1 pulse width", "PW 1", P, F, LIN, GF_UNIT_PCT, V, 0, 0.05f, 0.95f, 0.5f, NULL},
    {PART_ID(2), GN_P_O2WAVE, "osc2.wave", "Osc 2 wave", "Wave 2", P, L, LIN, NONE, V, 3, 0, 2, 1, k_wave},
    {PART_ID(3), GN_P_O2PW, "osc2.pw", "Osc 2 pulse width", "PW 2", P, F, LIN, GF_UNIT_PCT, V, 0, 0.05f, 0.95f, 0.35f, NULL},
    {PART_ID(4), GN_P_O2SEMI, "osc2.semi", "Osc 2 transpose", "Semi 2", P, I, LIN, GF_UNIT_ST, V, 0, -24, 24, 0, NULL},
    {PART_ID(5), GN_P_O2DET, "osc2.detune", "Osc 2 detune", "Detune", P, F, LIN, GF_UNIT_CENTS, V, 0, -50, 50, 7, NULL},
    {PART_ID(6), GN_P_O2SYNC, "osc2.sync", "Osc 2 sync", "Sync", P, T, LIN, NONE, V, 0, 0, 1, 0, NULL},
    {PART_ID(7), GN_P_OMIX, "osc.mix", "Osc mix (1 / 2)", "Mix", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.5f, NULL},
    {PART_ID(8), GN_P_NOISE, "osc.noise", "Noise", "Noise", P, F, SQR, GF_UNIT_PCT, V, 0, 0, 1, 0, NULL},
    /* the SEM filter */
    {PART_ID(9), GN_P_CUTOFF, "filter.cutoff", "Cutoff", "Cutoff", P, F, EXP, GF_UNIT_HZ, V, 0, 20, 20000, 1800, NULL},
    {PART_ID(10), GN_P_RESO, "filter.reso", "Resonance", "Reso", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.3f, NULL},
    {PART_ID(11), GN_P_FMODE, "filter.mode", "Mode (LP - notch - HP)", "Mode", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0, NULL},
    {PART_ID(12), GN_P_FBP, "filter.bp", "Band-pass", "BP", P, T, LIN, NONE, V, 0, 0, 1, 0, NULL},
    {PART_ID(13), GN_P_FENV, "filter.env", "Filter env amount", "EnvMod", P, F, LIN, GF_UNIT_BIPCT, V, 0, -1, 1, 0.45f, NULL},
    {PART_ID(14), GN_P_FKEY, "filter.key", "Key track", "KeyTrk", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.5f, NULL},
    /* envelopes */
    {PART_ID(15), GN_P_FA, "fenv.attack", "Filter attack", "F Att", P, F, CUBE, GF_UNIT_SEC, V, 0, 0.0005f, 10, 0.005f, NULL},
    {PART_ID(16), GN_P_FD, "fenv.decay", "Filter decay", "F Dec", P, F, CUBE, GF_UNIT_SEC, V, 0, 0.001f, 10, 0.5f, NULL},
    {PART_ID(17), GN_P_FS, "fenv.sustain", "Filter sustain", "F Sus", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.3f, NULL},
    {PART_ID(18), GN_P_FR, "fenv.release", "Filter release", "F Rel", P, F, CUBE, GF_UNIT_SEC, V, 0, 0.001f, 10, 0.4f, NULL},
    {PART_ID(19), GN_P_AA, "amp.attack", "Attack", "Attack", P, F, CUBE, GF_UNIT_SEC, V, 0, 0.0005f, 10, 0.004f, NULL},
    {PART_ID(20), GN_P_AD, "amp.decay", "Decay", "Decay", P, F, CUBE, GF_UNIT_SEC, V, 0, 0.001f, 10, 0.6f, NULL},
    {PART_ID(21), GN_P_AS, "amp.sustain", "Sustain", "Sustain", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.8f, NULL},
    {PART_ID(22), GN_P_AR, "amp.release", "Release", "Release", P, F, CUBE, GF_UNIT_SEC, V, 0, 0.001f, 10, 0.3f, NULL},
    {PART_ID(23), GN_P_VEL, "amp.vel", "Velocity", "Velo", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.5f, NULL},
    /* LFO */
    {PART_ID(24), GN_P_LSHAPE, "lfo.shape", "LFO shape", "LShape", P, L, LIN, NONE, 0, GN_NUM_LFO_SHAPES, 0,
     GN_NUM_LFO_SHAPES - 1, 0, k_lshape},
    {PART_ID(25), GN_P_LRATE, "lfo.rate", "LFO rate", "LRate", P, F, EXP, GF_UNIT_HZ, 0, 0, 0.05f, 30, 5, NULL},
    {PART_ID(26), GN_P_LPITCH, "lfo.pitch", "LFO to pitch", "L>Pitch", P, F, SQR, GF_UNIT_ST, V, 0, 0, 12, 0, NULL},
    {PART_ID(27), GN_P_LPWM, "lfo.pwm", "LFO to pulse width", "L>PWM", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0, NULL},
    {PART_ID(28), GN_P_LCUT, "lfo.cutoff", "LFO to cutoff", "L>Cut", P, F, SQR, GF_UNIT_ST, V, 0, 0, 48, 0, NULL},
    /* play */
    {PART_ID(29), GN_P_PLAY, "play.mode", "Play mode", "Play", P, L, LIN, NONE, 0, 2, 0, 1, 0, k_play},
    {PART_ID(30), GN_P_GLIDE, "play.glide", "Glide", "Glide", P, F, SQR, GF_UNIT_SEC, V, 0, 0, 2, 0, NULL},
    {PART_ID(31), GN_P_SLOP, "voice.slop", "Voice slop", "Slop", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.3f, NULL},
    {PART_ID(32), GN_P_SPREAD, "voice.spread", "Voice pan spread", "Spread", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.6f, NULL},
    {PART_ID(33), GN_P_BEND, "mod.bend", "Bend range", "Bend", P, I, LIN, GF_UNIT_ST, V, 0, 0, 24, 2, NULL},
    {PART_ID(34), GN_P_WHEEL, "mod.wheel", "Mod wheel vibrato", "Wheel", P, F, SQR, GF_UNIT_ST, V, 0, 0, 2, 0.5f, NULL},
    /* mixer */
    {PART_ID(35), GN_P_LEVEL, "part.level", "Level", "Level", P, F, GF_CURVE_FADER, GF_UNIT_DB, 0, 0, -60, 6, 0, NULL},
    {PART_ID(36), GN_P_PAN, "part.pan", "Pan", "Pan", P, F, LIN, GF_UNIT_PAN, 0, 0, -1, 1, 0, NULL},
    {PART_ID(37), GN_P_MUTE, "part.mute", "Mute", "Mute", P, T, LIN, NONE, 0, 0, 0, 1, 0, NULL},
    {PART_ID(38), GN_P_PATCH, "part.patch", "Patch", "Patch", P, L, LIN, NONE, GF_PF_NOAUTO, GN_PATCH_COUNT, 0,
     GN_PATCH_COUNT - 1, 0, gn_patch_names},
    {PART_ID(39), GN_P_SOLO, "part.solo", "Solo", "Solo", P, T, LIN, NONE, 0, 0, 0, 1, 0, NULL}, /* gf_mix.h */
    {PART_ID(40), GN_P_ON, "part.on", "Enabled", "On", P, T, LIN, NONE, GF_PF_DEF_LAYER, 0, 0, 1, 0, NULL},
    {PART_ID(41), GN_P_SAFE, "part.safe", "Solo safe", "Safe", P, T, LIN, NONE, 0, 0, 0, 1, 0, NULL},
    /* cross mod: osc 2 modulates osc 1's frequency (OB-X) */
    {PART_ID(42), GN_P_XMOD, "osc.xmod", "Cross mod (osc 2 > osc 1)", "X-Mod", P, F, SQR, GF_UNIT_PCT, V, 0, 0, 1, 0, NULL},
    /* LFO: latched to the beat (Fuzz Buck's lfo.sync / lfo.division), fade-in, destination switches */
    {PART_ID(43), GN_P_LSYNC, "lfo.sync", "LFO sync", "LSync", P, L, LIN, NONE, 0, GN_NUM_LSYNC, 0, GN_NUM_LSYNC - 1, 0,
     k_lsync},
    {PART_ID(44), GN_P_LDIV, "lfo.division", "LFO division", "LDiv", P, L, LIN, NONE, 0, GN_NUM_LDIVS, 0,
     GN_NUM_LDIVS - 1, 6, gn_ldiv_names},
    {PART_ID(45), GN_P_LDELAY, "lfo.delay", "LFO fade-in", "LDelay", P, F, SQR, GF_UNIT_SEC, 0, 0, 0, 5, 0, NULL},
    {PART_ID(46), GN_P_LDPITCH, "lfo.dest.pitch", "LFO > pitch on", "L>Pitch", P, T, LIN, NONE, V, 0, 0, 1, 1, NULL},
    {PART_ID(47), GN_P_LDCUT, "lfo.dest.cutoff", "LFO > cutoff on", "L>Filt", P, T, LIN, NONE, V, 0, 0, 1, 1, NULL},
    /* channel pressure opens the filter */
    {PART_ID(48), GN_P_AT, "mod.pressure", "Pressure to cutoff", "AT>Cut", P, F, LIN, GF_UNIT_ST, V, 0, 0, 48, 12, NULL},
    /* the part's chorus (Off, I, II, I+II: a bucket-brigade stereo chorus) */
    {PART_ID(49), GN_P_CHORUS, "chorus.mode", "Chorus", "Chorus", P, L, LIN, NONE, 0, GN_NUM_CHORUS, 0,
     GN_NUM_CHORUS - 1, 0, k_chorus},
    /* Vintage: ages the voice (drift, wow / flutter, hiss, softer highs), as in Fuzz Buck */
    {PART_ID(50), GN_P_VINTAGE, "vintage", "Vintage", "Vintage", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0, NULL},
    {PART_ID(51), GN_P_FVEL, "filter.vel", "Filter velocity", "FVel", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.25f, NULL},
    /* Unison: the stacked voices' detune spread */
    {PART_ID(52), GN_P_UDETUNE, "unison.detune", "Unison detune", "UDetune", P, F, LIN, GF_UNIT_CENTS, V, 0, 0, 50, 12,
     NULL},
    /* stereo (binaural) voices: Fuzz Buck's keys, defaults and meaning */
    {PART_ID(53), GN_P_VMODE, "voice.mode", "Voice mode", "VMode", P, L, LIN, NONE, V, 2, 0, 1, GN_VOICE_STEREO, k_vmode},
    {PART_ID(54), GN_P_SWIDTH, "stereo.width", "Stereo width", "Width", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.7f, NULL},
    {PART_ID(55), GN_P_SMOTION, "stereo.motion", "Stereo motion", "Motion", P, F, LIN, GF_UNIT_PCT, V, 0, 0, 1, 0.35f, NULL},
    {PART_ID(56), GN_P_SRATE, "stereo.rate", "Motion rate", "MRate", P, F, EXP, GF_UNIT_HZ, V, 0, 0.02f, 4, 0.3f, NULL},
    /* mixer: nudge, the part's MIDI that much late (gf_nudge.h: flams across parts; not part of a patch) */
    {PART_ID(57), GN_P_NUDGE, "part.nudge", "Nudge", "Nudge", P, F, LIN, GF_UNIT_SEC, 0, 0, 0, GF_NUDGE_MAX, 0, NULL},
    /* audio-reactive modulation (gf_mod.h): 4 slots per part, then 4 on the master (not part of a patch) */
    GF_MOD_PART_ROWS(PART_ID(58), GN_P_MOD0, GF_MOD_NSRC_SYNTH, gf_mod_src_synth, GN_MOD_NDEST, gn_mod_dest_names),
    GF_MOD_MASTER_ROWS(PART_ID(58 + GF_MOD_NROWS), GN_G_MOD0, GF_MOD_NSRC_SYNTH, gf_mod_src_synth, GN_MOD_NMDEST,
                       gn_mod_mdest_names),
    /* mixer: a pre-fader copy of the part to Out 2..8 (it stays in the main mix: a sidechain key) */
    {PART_ID(58 + GF_MOD_NROWS) + GF_MOD_NROWS, GN_P_OUT, "part.output", "Copy to out", "CopyOut", GF_SCOPE_PART, GF_KIND_LIST, GF_CURVE_LIN, GF_UNIT_NONE, GF_PF_NOAUTO, GF_OUT_NAMES_COUNT, 0, GF_OUT_NAMES_COUNT - 1, 0, gf_out_names},
};

const gf_param_table_t gn_params = {k_params, sizeof k_params / sizeof k_params[0], PART_ID(58 + GF_MOD_NROWS) + GF_MOD_NROWS + GF_PARTS};

/* ---- factory patches ---- */
typedef struct {
    const char *key;
    float value;
} kv_t;
typedef struct {
    const kv_t *values;
    uint8_t count;
} patch_t;

#define PATCH(...) {(const kv_t[]){__VA_ARGS__}, (uint8_t)(sizeof((const kv_t[]){__VA_ARGS__}) / sizeof(kv_t))}

const char *const gn_patch_names[GN_PATCH_COUNT] = {
    "INIT_POLY",     "BIG_BRASS",    "SEM_STRINGS",  "SYNC_LEAD",    "PULSE_BASS",     "NOTCH_SWEEP",
    "HOLLOW_KEYS",   "UNISON_BASS",  "SEM_PLUCK",    "WARM_PAD",     "NIGHT_GLOW_01",  "GNOME_CHOIR",
    "TOADSTOOL_BASS", "LANTERN_KEYS", "FROST_BELLS",  "MOSS_PAD",     "CHIMNEY_BRASS",  "XMOD_GROWL",
    "SNOWFALL_ARP",  "WOOLLY_LEAD",  "TWINKLE_PLUCK", "HEARTH_STRINGS", "MIDNIGHT_SYNC", "ELF_CLAV"};

static const patch_t k_patches[GN_PATCH_COUNT] = {
    PATCH({"osc2.detune", 7}),
    PATCH({"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_SAW}, {"osc2.detune", 9}, {"filter.cutoff", 700},
          {"filter.reso", 0.15f}, {"filter.env", 0.65f}, {"fenv.attack", 0.06f}, {"fenv.decay", 0.5f},
          {"fenv.sustain", 0.45f}, {"amp.attack", 0.02f}, {"amp.release", 0.25f}, {"voice.slop", 0.45f}),
    PATCH({"stereo.width", 0.95f}, {"stereo.motion", 0.55f}, {"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_SAW}, {"osc2.detune", 12}, {"filter.cutoff", 2600},
          {"filter.env", 0.1f}, {"amp.attack", 0.45f}, {"amp.release", 1.2f}, {"lfo.pitch", 0.06f}, {"lfo.rate", 5.5f},
          {"voice.slop", 0.5f}, {"voice.spread", 0.9f}, {"chorus.mode", GN_CHORUS_I}),
    PATCH({"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_SAW}, {"osc2.sync", 1}, {"osc2.semi", 12}, {"osc2.detune", 0},
          {"lfo.pitch", 0}, {"filter.cutoff", 5000}, {"filter.env", 0.2f}, {"play.glide", 0.05f}, {"osc.mix", 0.7f},
          {"amp.release", 0.2f}),
    PATCH({"voice.mode", GN_VOICE_MONO}, {"osc1.wave", GN_WAVE_PULSE}, {"osc1.pw", 0.3f}, {"osc2.wave", GN_WAVE_SAW}, {"osc2.semi", -12},
          {"filter.cutoff", 400}, {"filter.reso", 0.4f}, {"filter.env", 0.55f}, {"fenv.decay", 0.3f},
          {"fenv.sustain", 0.1f}, {"amp.release", 0.1f}, {"voice.spread", 0.2f}),
    PATCH({"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_PULSE}, {"filter.mode", 0.5f}, {"filter.reso", 0.6f},
          {"filter.cutoff", 900}, {"lfo.cutoff", 24}, {"lfo.rate", 0.3f}, {"amp.attack", 0.3f}, {"amp.release", 1.5f}),
    PATCH({"osc1.wave", GN_WAVE_PULSE}, {"osc1.pw", 0.15f}, {"osc2.wave", GN_WAVE_TRI}, {"osc2.semi", 12},
          {"filter.cutoff", 1600}, {"filter.env", 0.3f}, {"fenv.decay", 0.8f}, {"fenv.sustain", 0},
          {"amp.decay", 1.2f}, {"amp.sustain", 0.2f}, {"lfo.pwm", 0.35f}, {"lfo.rate", 3}),
    PATCH({"voice.mode", GN_VOICE_MONO}, {"play.mode", GN_PLAY_UNISON}, {"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_SAW}, {"osc2.semi", -12},
          {"filter.cutoff", 600}, {"filter.reso", 0.25f}, {"filter.env", 0.5f}, {"fenv.decay", 0.35f},
          {"voice.slop", 0.6f}, {"play.glide", 0.04f}),
    PATCH({"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_PULSE}, {"filter.cutoff", 500}, {"filter.reso", 0.35f},
          {"filter.env", 0.75f}, {"fenv.attack", 0.001f}, {"fenv.decay", 0.18f}, {"fenv.sustain", 0},
          {"amp.decay", 0.5f}, {"amp.sustain", 0}, {"amp.release", 0.3f}),
    PATCH({"stereo.width", 0.95f}, {"stereo.motion", 0.55f}, {"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_PULSE}, {"osc2.pw", 0.45f}, {"lfo.pwm", 0.25f},
          {"lfo.rate", 0.8f}, {"filter.cutoff", 1200}, {"filter.env", 0.15f}, {"amp.attack", 0.8f},
          {"amp.release", 2.2f}, {"voice.slop", 0.55f}, {"voice.spread", 1}, {"chorus.mode", GN_CHORUS_II}),
    /* NIGHT_GLOW_01: warm glowing keys-pad, chorus I, a little age */
    PATCH({"stereo.width", 0.95f}, {"stereo.motion", 0.55f}, {"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_PULSE}, {"osc2.pw", 0.4f}, {"osc2.detune", 6},
          {"osc.mix", 0.45f}, {"filter.cutoff", 1100}, {"filter.reso", 0.22f}, {"filter.env", 0.35f},
          {"fenv.attack", 0.12f}, {"fenv.decay", 1.4f}, {"fenv.sustain", 0.35f}, {"fenv.release", 1.2f},
          {"amp.attack", 0.08f}, {"amp.decay", 1.5f}, {"amp.sustain", 0.7f}, {"amp.release", 1.4f},
          {"lfo.pwm", 0.2f}, {"lfo.rate", 0.6f}, {"voice.slop", 0.45f}, {"voice.spread", 0.85f},
          {"chorus.mode", GN_CHORUS_I}, {"vintage", 0.25f}),
    /* GNOME_CHOIR: band-pass vowels, slow vibrato fading in */
    PATCH({"stereo.width", 0.95f}, {"stereo.motion", 0.55f}, {"osc1.wave", GN_WAVE_PULSE}, {"osc1.pw", 0.3f}, {"osc2.wave", GN_WAVE_SAW}, {"osc2.semi", 12},
          {"osc2.detune", 4}, {"osc.noise", 0.06f}, {"filter.bp", 1}, {"filter.cutoff", 900}, {"filter.reso", 0.55f},
          {"filter.env", 0.12f}, {"filter.key", 0.3f}, {"amp.attack", 0.6f}, {"amp.release", 1.6f},
          {"lfo.shape", GN_LFO_SINE}, {"lfo.rate", 5.2f}, {"lfo.pitch", 0.12f}, {"lfo.delay", 1.2f},
          {"lfo.cutoff", 3}, {"voice.slop", 0.6f}, {"voice.spread", 1}, {"chorus.mode", GN_CHORUS_II}),
    /* TOADSTOOL_BASS: round, squelchy mono-ish bass */
    PATCH({"voice.mode", GN_VOICE_MONO}, {"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_PULSE}, {"osc2.pw", 0.5f}, {"osc2.semi", -12},
          {"osc2.detune", 3}, {"osc.mix", 0.55f}, {"filter.cutoff", 260}, {"filter.reso", 0.62f},
          {"filter.env", 0.6f}, {"filter.key", 0.2f}, {"fenv.attack", 0.001f}, {"fenv.decay", 0.22f},
          {"fenv.sustain", 0.05f}, {"amp.decay", 0.4f}, {"amp.sustain", 0.6f}, {"amp.release", 0.08f},
          {"play.glide", 0.03f}, {"voice.slop", 0.2f}, {"voice.spread", 0.1f}, {"filter.vel", 0.5f}),
    /* LANTERN_KEYS: soft triangle + pulse electric-piano-ish keys */
    PATCH({"osc1.wave", GN_WAVE_TRI}, {"osc2.wave", GN_WAVE_PULSE}, {"osc2.pw", 0.2f}, {"osc2.semi", 12},
          {"osc2.detune", 2}, {"osc.mix", 0.3f}, {"filter.cutoff", 2200}, {"filter.reso", 0.1f},
          {"filter.env", 0.25f}, {"fenv.decay", 0.9f}, {"fenv.sustain", 0}, {"amp.attack", 0.002f},
          {"amp.decay", 2.2f}, {"amp.sustain", 0.25f}, {"amp.release", 0.5f}, {"amp.vel", 0.8f},
          {"filter.vel", 0.5f}, {"chorus.mode", GN_CHORUS_I}, {"vintage", 0.15f}),
    /* FROST_BELLS: cross-mod bells, bright and glassy */
    PATCH({"osc1.wave", GN_WAVE_TRI}, {"osc2.wave", GN_WAVE_SAW}, {"osc2.semi", 19}, {"osc2.detune", 12},
          {"osc.xmod", 0.45f}, {"osc.mix", 0.15f}, {"filter.cutoff", 3500}, {"filter.reso", 0.15f},
          {"filter.env", 0.3f}, {"fenv.decay", 1.5f}, {"fenv.sustain", 0}, {"amp.attack", 0.001f},
          {"amp.decay", 2.8f}, {"amp.sustain", 0}, {"amp.release", 2.0f}, {"voice.spread", 1},
          {"chorus.mode", GN_CHORUS_II}),
    /* MOSS_PAD: dark notch-swept pad, slow drift */
    PATCH({"stereo.width", 0.95f}, {"stereo.motion", 0.55f}, {"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_SAW}, {"osc2.detune", 14}, {"filter.mode", 0.35f},
          {"filter.cutoff", 700}, {"filter.reso", 0.45f}, {"filter.env", 0.2f}, {"fenv.attack", 1.5f},
          {"fenv.decay", 3}, {"amp.attack", 1.2f}, {"amp.release", 2.5f}, {"lfo.shape", GN_LFO_DRIFT},
          {"lfo.rate", 0.25f}, {"lfo.cutoff", 14}, {"voice.slop", 0.7f}, {"voice.spread", 1}, {"vintage", 0.4f},
          {"chorus.mode", GN_CHORUS_I}),
    /* CHIMNEY_BRASS: punchy unison brass with a swell */
    PATCH({"play.mode", GN_PLAY_UNISON}, {"unison.detune", 9}, {"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_SAW},
          {"osc2.detune", 5}, {"filter.cutoff", 520}, {"filter.reso", 0.12f}, {"filter.env", 0.7f},
          {"fenv.attack", 0.09f}, {"fenv.decay", 0.6f}, {"fenv.sustain", 0.5f}, {"amp.attack", 0.03f},
          {"amp.release", 0.3f}, {"voice.slop", 0.4f}, {"play.glide", 0.02f}),
    /* XMOD_GROWL: snarling cross-mod lead */
    PATCH({"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_SAW}, {"osc2.semi", -5}, {"osc2.detune", 0},
          {"osc.xmod", 0.6f}, {"osc.mix", 0.35f}, {"filter.cutoff", 1400}, {"filter.reso", 0.5f},
          {"filter.env", 0.4f}, {"fenv.decay", 0.4f}, {"fenv.sustain", 0.4f}, {"amp.release", 0.2f},
          {"play.glide", 0.06f}, {"mod.wheel", 0.8f}, {"mod.pressure", 24}),
    /* SNOWFALL_ARP: plucky, the filter breathing in eighth notes (beat sync) */
    PATCH({"osc1.wave", GN_WAVE_PULSE}, {"osc1.pw", 0.25f}, {"osc2.wave", GN_WAVE_SAW}, {"osc2.semi", 12},
          {"osc.mix", 0.4f}, {"filter.cutoff", 900}, {"filter.reso", 0.5f}, {"filter.env", 0.45f},
          {"fenv.decay", 0.25f}, {"fenv.sustain", 0}, {"amp.decay", 0.45f}, {"amp.sustain", 0.1f},
          {"amp.release", 0.35f}, {"lfo.sync", GN_LSYNC_BEAT}, {"lfo.division", 9}, {"lfo.shape", GN_LFO_SAW},
          {"lfo.cutoff", 18}, {"chorus.mode", GN_CHORUS_II}),
    /* WOOLLY_LEAD: soft-edged pulse lead with delayed vibrato */
    PATCH({"osc1.wave", GN_WAVE_PULSE}, {"osc1.pw", 0.42f}, {"osc2.wave", GN_WAVE_TRI}, {"osc2.semi", -12},
          {"osc.mix", 0.35f}, {"filter.cutoff", 1300}, {"filter.reso", 0.3f}, {"filter.env", 0.25f},
          {"amp.attack", 0.02f}, {"amp.release", 0.25f}, {"lfo.shape", GN_LFO_SINE}, {"lfo.rate", 5.8f},
          {"lfo.pitch", 0.15f}, {"lfo.delay", 0.6f}, {"play.glide", 0.08f}, {"vintage", 0.3f}),
    /* TWINKLE_PLUCK: short high-passed sparkle */
    PATCH({"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_TRI}, {"osc2.semi", 24}, {"osc.mix", 0.4f},
          {"filter.mode", 0.8f}, {"filter.cutoff", 450}, {"filter.reso", 0.35f}, {"filter.env", 0.3f},
          {"fenv.decay", 0.15f}, {"fenv.sustain", 0}, {"amp.attack", 0.0005f}, {"amp.decay", 0.5f},
          {"amp.sustain", 0}, {"amp.release", 0.6f}, {"voice.spread", 1}, {"chorus.mode", GN_CHORUS_I_II}),
    /* HEARTH_STRINGS: lush string machine */
    PATCH({"stereo.width", 0.95f}, {"stereo.motion", 0.55f}, {"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_SAW}, {"osc2.semi", 12}, {"osc2.detune", 10},
          {"osc.mix", 0.4f}, {"filter.cutoff", 3200}, {"filter.reso", 0.05f}, {"filter.env", 0.05f},
          {"amp.attack", 0.35f}, {"amp.sustain", 0.9f}, {"amp.release", 1.3f}, {"lfo.pwm", 0},
          {"lfo.pitch", 0.05f}, {"lfo.rate", 4.8f}, {"voice.slop", 0.5f}, {"voice.spread", 1},
          {"chorus.mode", GN_CHORUS_I_II}, {"vintage", 0.2f}),
    /* MIDNIGHT_SYNC: hard-synced pulse lead, the filter slowly breathing */
    PATCH({"osc1.wave", GN_WAVE_SAW}, {"osc2.wave", GN_WAVE_PULSE}, {"osc2.pw", 0.3f}, {"osc2.sync", 1},
          {"osc2.semi", 19}, {"osc2.detune", 0}, {"osc.mix", 0.8f}, {"filter.cutoff", 3000}, {"filter.reso", 0.25f},
          {"filter.env", 0.25f}, {"lfo.shape", GN_LFO_TRI}, {"lfo.rate", 0.4f}, {"lfo.cutoff", 6},
          {"amp.release", 0.35f}, {"play.glide", 0.04f}, {"chorus.mode", GN_CHORUS_I}),
    /* ELF_CLAV: bright, clicky, narrow pulse through a resonant high-ish filter */
    PATCH({"osc1.wave", GN_WAVE_PULSE}, {"osc1.pw", 0.12f}, {"osc2.wave", GN_WAVE_PULSE}, {"osc2.pw", 0.2f},
          {"osc2.semi", 12}, {"osc2.detune", 3}, {"osc.mix", 0.4f}, {"filter.cutoff", 1500}, {"filter.reso", 0.45f},
          {"filter.env", 0.5f}, {"fenv.decay", 0.12f}, {"fenv.sustain", 0}, {"amp.attack", 0.0005f},
          {"amp.decay", 0.5f}, {"amp.sustain", 0.15f}, {"amp.release", 0.08f}, {"amp.vel", 0.8f},
          {"filter.vel", 0.6f}, {"voice.spread", 0.4f}),
};

void gn_patch_values(uint8_t index, void (*set)(void *ctx, const struct gf_param *p, float plain), void *ctx)
{
    if (index >= GN_PATCH_COUNT) return;
    const patch_t *patch = &k_patches[index];
    for (size_t i = 0; i < gn_params.count; i++) {
        const gf_param_t *p = &gn_params.params[i];
        if (!gn_param_in_patch(p)) continue;
        float v = p->def;
        for (uint8_t k = 0; k < patch->count; k++) {
            if (strcmp(patch->values[k].key, p->key) == 0) v = gf_param_clamp(p, patch->values[k].value);
        }
        set(ctx, p, v);
    }
    set(ctx, gf_param_by_key(&gn_params, "part.patch"), (float)index);
}

bool gn_patch_valid(uint8_t index)
{
    if (index >= GN_PATCH_COUNT) return false;
    const patch_t *patch = &k_patches[index];
    for (uint8_t k = 0; k < patch->count; k++) {
        const gf_param_t *p = gf_param_by_key(&gn_params, patch->values[k].key);
        if (!p || !gn_param_in_patch(p) || patch->values[k].value < p->min || patch->values[k].value > p->max) return false;
    }
    return true;
}
