/*
 * gf_engine.h - What makes synth cores swappable (fuzz-buck/plan.md, "Engine interface").
 *
 * Portable C11, no malloc, no hardware. The caller provides `state_size` bytes (16-byte
 * aligned) and owns them; an engine never allocates. Every call is on the audio thread
 * (or the one thread that renders): engines take no locks.
 *
 * Parts are the multitimbral slots (0..GF_PARTS-1). The host maps MIDI channels onto parts
 * (gf_host.h): midi-ranger's destinations address (port, channel), and the synth's parts are
 * those channels.
 *
 * Two engines can coexist: two states, both rendered, summed.
 */
#ifndef GF_ENGINE_H
#define GF_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gf_params.h"

/* What the UI shows: levels and voice use. Read by the host after render. */
typedef struct {
    float part_peak[GF_PARTS]; /* since the last call (max |sample| after part fx), 0..~1 */
    float out_peak[2];         /* master L, R                                             */
    uint16_t part_voices[GF_PARTS]; /* chains in use per part                             */
    uint16_t chains_used, chains_total;
    uint32_t steals;           /* voices stolen since init                                */
} gf_engine_status_t;

/* MIDI an engine sends (a drum machine's external tracks): `time` is the engine's own sample
 * clock (samples rendered since init, wrapping), port 0..7 = output 1..8. */
typedef struct {
    uint32_t time;
    uint8_t port, len, data[3];
} gf_engine_midi_t;

typedef struct synth_engine {
    const char *name;                 /* "supersaw" */
    size_t state_size;                /* caller provides the memory (16-byte aligned) */
    const gf_param_table_t *params;   /* every setting (gf_params.h) */

    /* Reset everything to the table's defaults at this rate. Also how the rate changes. */
    void (*init)(void *st, float sample_rate);
    void (*note_on)(void *st, uint8_t part, uint8_t note, uint8_t vel); /* vel 0 = note off */
    void (*note_off)(void *st, uint8_t part, uint8_t note);
    void (*cc)(void *st, uint8_t part, uint8_t ctrl, uint8_t val);
    void (*bend)(void *st, uint8_t part, int16_t value);     /* -8192..+8191 */
    void (*pressure)(void *st, uint8_t part, uint8_t value); /* channel aftertouch */
    /* A parameter instance by ID, as a plain value (gf_param_to_plain). Unknown IDs: ignored. */
    void (*set_param)(void *st, uint16_t id, float plain);
    float (*get_param)(const void *st, uint16_t id);
    /* Writes (not adds) `frames` samples to l and r. Any frame count, including 0. */
    void (*render)(void *st, float *l, float *r, uint32_t frames);
    /* Release every voice; hard = silence now (and clear fx tails). */
    void (*all_off)(void *st, bool hard);
    /* Levels since the last call (peaks reset), voice use. */
    void (*status)(void *st, gf_engine_status_t *s);
    /* Optional (NULL: the engine keeps no musical time). The song position at the start of the
     * next render call, in quarter notes (wrapped to 0..GF_BEAT_WRAP), and the tempo. Hosts call
     * it once a block; between calls the engine advances at the tempo. Beat-synced LFOs. */
    void (*clock)(void *st, float beats, float beats_per_sec);

    /* ---- optional (NULL: not supported), for engines with a sequencer (Formula Drum) ---- */
    /* Is the host's transport rolling? Called once a block, before clock(). */
    void (*transport)(void *st, bool playing);
    /* MIDI the engine produced since the last call, in time order (at most max); `*now` = its
     * sample clock after the last render, so a host can place each event in its block. */
    uint32_t (*midi_out)(void *st, gf_engine_midi_t *out, uint32_t max, uint32_t *now);
    /* More meters than status() has (per voice, per track, playheads...): floats in an
     * engine-defined layout, at most cap of them; returns how many. Peaks reset. */
    uint32_t (*status_ex)(void *st, float *out, uint32_t cap);
    /* The engine's editable data that isn't parameters (patterns): edits arrive as fixed-size
     * commands (GF_ENGINE_CMD bytes), applied on the audio thread; edits the engine makes itself
     * (live recording) come back out the same way, so an editor's copy stays in step. */
    void (*command)(void *st, const uint8_t *cmd);
    uint32_t (*command_out)(void *st, uint8_t *cmds, uint32_t max); /* max commands */

    /* ---- optional (NULL: no audio inputs): audio-reactive modulation (gf_mod.h) ----
     * The audio of the block the host is about to render (one or more render() calls, `frames`
     * in all): in[2k], in[2k + 1] = input k's L, R (GF_MOD_INS inputs; NULL = silent). Valid
     * until the next call; hosts call it again with in = NULL after the block. */
    void (*audio_in)(void *st, const float *const *in, uint32_t frames);
    /* Optional (NULL: Main only): the extra outputs for the block the host is about to render,
     * `frames` in all: out[2k], out[2k + 1] = Out k + 2's L, R (GF_AUX_OUTS outputs; NULL = not
     * connected). The engine zeroes them and adds the parts copied there ("part.output",
     * pre-fader). Hosts call it again with out = NULL after the block. */
    void (*audio_out)(void *st, float *const *out, uint32_t frames);
} synth_engine_t;

#define GF_ENGINE_CMD 16 /* bytes in a command */

/* Positions passed to clock() wrap here: a whole number of every musical division (8 bars of
 * 4/4 x 3 for triplets, and dotted notes), so a beat-synced phase never jumps at the wrap. */
#define GF_BEAT_WRAP 96.0

#endif /* GF_ENGINE_H */
