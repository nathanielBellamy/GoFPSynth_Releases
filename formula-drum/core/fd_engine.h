/*
 * fd_engine.h - Formula Drum (family member 3, formula-drum/plan.md): a multitimbral drum
 * synthesizer (no samples) with a step sequencer (gf_seq.h) that also plays external gear.
 *
 *   32 tracks: 16 internal (the family's 16 parts) + 16 external (MIDI out, ports 1..8)
 *   internal track = up to 4 voices (layers), summed:
 *     voice: model (BOOM, SNAP, CLAP, METAL, MODAL, TUBE, FM, GRIT, SUB) -> vintage -> EQ ->
 *            filter -> level, pan -> (delay, reverb: its own, from the FX slot pool)
 *     track: EQ -> filter -> compressor -> punch -> vintage -> pan, level -> delay, reverb
 *   master: 4-band EQ -> glue compressor -> drive -> performance FX -> volume -> limiter
 *
 * Each voice layer plays one hit at a time: a new hit crossfades from the old one (two voices a
 * layer), so nothing clicks. Choke groups cut each other (open / closed hats).
 *
 * Voice nudge (v*.nudge, +-FD_NUDGE_MAX): each voice of a hit starts that much before or after the
 * track's hit (a strum, a flam: claps). Sequenced hits are exact both ways: while any voice is
 * nudged early (or a pattern locks a nudge), the sequencer runs FD_NUDGE_MAX ahead and queues the
 * hit at its earliest voice. Live hits (keys, pads) can't start before they arrive: their early
 * voices play on the hit, late ones are delayed.
 *
 * MIDI in ("input.map"): Chromatic (note_on(part) hits track `part`, the note transposes it
 * from 60) or Drum map (a note hits the tracks whose "track.note" it is: GM drum notes by
 * default; any part, deduplicated, so the host's Layer mode works).
 *
 * The sequencer runs inside render(): sample-accurate, at the host's tempo and position while
 * its transport rolls (transport() / clock()), or on its own (seq.play, seq.bpm). Parameter locks
 * apply at a step's trig and hold until the track's next trig (Elektron). External tracks send
 * notes and CCs (locks with GF_SEQ_LOCK_CC) through midi_out(). Live recording (seq.rec) writes
 * the keys into the playing pattern and reports the edits through command_out().
 *
 * Delay and reverb: every voice and track has its own settings; the processors come from a
 * pool of FD_FX_SLOTS (tracks first). A voice without a slot sends into its track's.
 *
 * Size knobs: FD_FX_SLOTS, FD_MAX_SR (buffers), GF_SEQ_* (gf_seq.h). Same rules as the family:
 * no malloc, float in the per-sample path, an rng per owner.
 */
#ifndef FD_ENGINE_H
#define FD_ENGINE_H

#include "gf_engine.h"
#include "gf_mod.h"
#include "gf_params.h"
#include "gf_seq.h"

#ifndef FD_FX_SLOTS
#define FD_FX_SLOTS 24
#endif
#ifndef FD_MAX_SR
#define FD_MAX_SR 192000
#endif
#define FD_TRACKS GF_PARTS /* internal tracks = the family's parts */
#define FD_EXT 16          /* external tracks (sequencer tracks 16..31) */
#define FD_LAYERS 4
#define FD_CTRL 32

extern const synth_engine_t fd_engine;
extern const gf_param_table_t fd_params;

/* Drum models (v*.model). */
enum { FD_BOOM, FD_SNAP, FD_CLAP, FD_METAL, FD_MODAL, FD_TUBE, FD_FM, FD_GRIT, FD_SUB, FD_NUM_MODELS };
extern const char *const fd_model_names[FD_NUM_MODELS];

/* Per-track rows (16 instances: the internal tracks). */
enum {
    FD_T_LEVEL, FD_T_PAN, FD_T_MUTE, FD_T_SOLO, FD_T_ON, FD_T_SAFE, FD_T_PATCH, FD_T_TUNE, FD_T_PUNCH,
    FD_T_EQLOW, FD_T_EQMID, FD_T_EQFREQ, FD_T_EQHIGH,
    FD_T_CTHRESH, FD_T_CRATIO, FD_T_CATTACK, FD_T_CRELEASE, FD_T_CMAKEUP,
    FD_T_FTYPE, FD_T_CUTOFF, FD_T_RESO, FD_T_VINTAGE,
    FD_T_DELAY, FD_T_DTIME, FD_T_DFB, FD_T_REVERB, FD_T_RSIZE, FD_T_RDAMP,
    FD_T_CHOKE, FD_T_NOTE, FD_T_ACCENT,
    FD_T_MOD0, /* audio-reactive modulation: GF_MOD_NROWS rows (gf_mod.h) */
    FD_T_OUT = FD_T_MOD0 + GF_MOD_NROWS, /* part.output: a pre-fader copy to Out 2..8 */
    FD_NT
};
/* Per-voice rows (4 layers x 16 instances). */
enum {
    FD_V_ON, FD_V_MODEL, FD_V_TUNE, FD_V_DECAY, FD_V_SWEEP, FD_V_STIME, FD_V_TONE, FD_V_COLOR, FD_V_SNAP, FD_V_DRIVE,
    FD_V_LEVEL, FD_V_PAN, FD_V_EQLOW, FD_V_EQMID, FD_V_EQFREQ, FD_V_EQHIGH, FD_V_FTYPE, FD_V_CUTOFF, FD_V_RESO,
    FD_V_VINTAGE, FD_V_DELAY, FD_V_DTIME, FD_V_DFB, FD_V_REVERB, FD_V_RSIZE, FD_V_VEL, FD_V_ATTACK, FD_V_NUDGE,
    FD_NVP
};
/* A voice row's ID (first instance): layer L's row n (fd_params.c's layout). */
#define FD_VOICE_ID(L, n) ((uint16_t)(2000 + ((L) * 48 + (n)) * GF_PARTS))
/* v*.nudge: a voice's microtiming against its track's hit, seconds (- early, + late). */
#define FD_NUDGE_MAX 0.05f
/* External track rows (16 instances: tracks 17..32). */
enum { FD_X_PORT, FD_X_CHANNEL, FD_X_NOTE, FD_X_MUTE, FD_X_SOLO, FD_X_ON, FD_X_SAFE, FD_X_LEVEL, FD_NX };
/* Globals. */
enum {
    FD_G_VOLUME, FD_G_DRIVE, FD_G_COMP, FD_G_EQLOW, FD_G_EQLMID, FD_G_EQHMID, FD_G_EQHIGH,
    FD_G_PLAY, FD_G_BPM, FD_G_SWING, FD_G_PATTERN, FD_G_FILL, FD_G_FILLEVERY, FD_G_FILLSTYLE, FD_G_REC, FD_G_RECQ,
    FD_G_PERF, FD_G_PERFAMT, FD_G_INPUT, FD_G_SWITCH, FD_G_KIT,
    FD_G_MOD0, /* the master's modulation slots: GF_MOD_NROWS rows */
    FD_NG = FD_G_MOD0 + GF_MOD_NROWS
};
/* Audio-reactive modulation destinations ("modN.dest": track rows; "master.modN.dest"). */
#define FD_MOD_NDEST 17
#define FD_MOD_NMDEST 8
extern const char *const fd_mod_dest_names[FD_MOD_NDEST], *const fd_mod_dest_keys[FD_MOD_NDEST];
extern const char *const fd_mod_mdest_names[FD_MOD_NMDEST], *const fd_mod_mdest_keys[FD_MOD_NMDEST];
/* gf_param_t.slot: what a row is (the low bits: its index above). */
#define FD_SLOT_TRACK 0x0000u
#define FD_SLOT_VOICE 0x1000u /* | layer << 8 | FD_V_* */
#define FD_SLOT_EXT 0x2000u
#define FD_SLOT_GLOBAL 0x3000u

enum { FD_FILTER_OFF, FD_FILTER_LP, FD_FILTER_BP, FD_FILTER_HP, FD_NUM_FILTERS };
enum { FD_INPUT_CHROMATIC, FD_INPUT_DRUM_MAP, FD_NUM_INPUTS };
enum { FD_SWITCH_END, FD_SWITCH_NOW, FD_NUM_SWITCHES };
/* Performance FX (perf.fx): held from the pads, on the master. */
enum {
    FD_PERF_OFF, FD_PERF_STUTTER4, FD_PERF_STUTTER8, FD_PERF_STUTTER16, FD_PERF_STUTTER32, FD_PERF_TAPESTOP,
    FD_PERF_LPF, FD_PERF_HPF, FD_PERF_CRUSH, FD_PERF_REVERSE, FD_PERF_ECHO, FD_NUM_PERF
};
extern const char *const fd_perf_names[FD_NUM_PERF];
/* Delay times (delay.time), synced: their length in quarter notes. */
#define FD_NUM_DTIMES 10
extern const float fd_dtime_beats[FD_NUM_DTIMES];
extern const char *const fd_dtime_names[FD_NUM_DTIMES];
/* fill.every: bars (0 = off). */
#define FD_NUM_FILLEVERY 5
extern const uint8_t fd_fill_every[FD_NUM_FILLEVERY];

/* The general MIDI drum note of track t (Drum map defaults). */
uint8_t fd_gm_note(uint8_t track);

/* ---- status_ex layout (SynthInfo: count FD_EX_COUNT, peaks FD_EX_PEAKS) ---- */
#define FD_EX_VOICE 0      /* + track * 4 + layer: voice peaks (64)                     */
#define FD_EX_TRACK 64     /* + track: track peaks, external = its last velocity (32)  */
#define FD_EX_MASTER 96    /* L, R                                                      */
#define FD_EX_PEAKS 98
#define FD_EX_PLAYING 98   /* 1 while the sequencer runs                                */
#define FD_EX_PATTERN 99   /* playing pattern                                           */
#define FD_EX_QUEUED 100   /* queued pattern, -1                                        */
#define FD_EX_HITS 101     /* master transients so far (a count), then its last peak    */
#define FD_EX_HITPEAK 102
#define FD_EX_THITS 103    /* + track: hits so far per track (32)                       */
#define FD_EX_THITPEAK 135 /* + track: the last hit's level (32)                       */
#define FD_EX_STEP 167     /* + track: the step playing, -1 (32)                       */
#define FD_EX_BEAT 199     /* position in beats                                         */
#define FD_EX_FILL 200     /* a fill is playing                                         */
#define FD_EX_SLOTS 201    /* FX slots in use                                           */
#define FD_EX_BPM 202      /* the tempo playing                                         */
#define FD_EX_MOD 203      /* + GF_MOD_EX_*: modulation meters (inputs, slot envelopes) */
#define FD_EX_COUNT (FD_EX_MOD + GF_MOD_EX_COUNT)

/* ---- the engine's data (patterns), for hosts (SynthInfo.data*) ---- */
gf_seq_data_t *fd_data(void *st);
void fd_data_load(void *st, const gf_seq_data_t *d); /* audio thread: replaces it all */

/* ---- factory content ----
 * Sounds: one internal track's whole sound (its 4 voices and its track settings): "part.patch".
 * Kits (projects): 16 sounds, mixer, master and patterns. */
#define FD_SOUND_COUNT 32
extern const char *const fd_sound_names[FD_SOUND_COUNT];
void fd_sound_values(uint8_t index, void (*set)(void *ctx, const struct gf_param *p, float plain), void *ctx);
bool fd_sound_valid(uint8_t index); /* every key names a sound setting, values in range (tests) */
bool fd_param_in_sound(const gf_param_t *p); /* per-track row that a sound sets (not the mixer) */

#define FD_KIT_COUNT 8
extern const char *const fd_kit_names[FD_KIT_COUNT];
/* Every setting of a kit, as (param, instance, plain): sounds per track, mixer, globals. */
void fd_kit_values(uint8_t index, void (*set)(void *ctx, const struct gf_param *p, uint8_t inst, float plain), void *ctx);
/* Its patterns. */
void fd_kit_data(uint8_t index, gf_seq_data_t *d);

#endif /* FD_ENGINE_H */
