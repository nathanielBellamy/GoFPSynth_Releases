/*
 * mr_scenes.h - 16-slot global Scenes and dual-engine voice/probability crossfader.
 *
 * Portable C11 (no malloc, integer-only). Used by the VST3 plug-in, the STM32H753
 * firmware, and GoFPSynth's embedded midi-ranger. Compiled out on the FM-1
 * (MR_NO_SCENES: flash budget).
 *
 * A Scene captures the entire midi-ranger state: app_config_t (all 16 parts, chords,
 * ensemble, clock, destinations, recording settings), chord memory, and all 16
 * patterns. Two scenes (A and B) run in parallel locked to one clock; the crossfader
 * (0..1000) performs a voice/probability split across emitted notes with ref-counted
 * note-off tracking so shared (port, channel) pitches never double-trigger or stick.
 */
#ifndef MR_SCENES_H
#define MR_SCENES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app.h"
#include "settings.h"

#define MR_SCENE_COUNT 16u
#define MR_SCENE_XFADE_MAX 1000u /* 0 = 100% A, 500 = 50/50, 1000 = 100% B */

/* MIDI control (VST3 IMidiMapping + STM32 board, docs/midi.md). */
#define MR_SCENE_CC_XFADE 48u    /* Octatrack crossfader CC */
#define MR_SCENE_CC_A 108u       /* select Scene A slot (0..15) */
#define MR_SCENE_CC_B 109u       /* select Scene B slot (0..15) */
#define MR_SCENE_CC_SAVE 110u    /* >= 64: copy active scene to the other side */
#define MR_SCENE_SYSEX_SLOT 0x04 /* F0 7D 'M' 'R' 04 <slot 0..15> F7 */

/* One complete Midi Ranger scene snapshot. */
typedef struct {
    app_config_t cfg;
    chord_shape_t memory;
    chord_pattern_t patterns[CHORD_MAX_PARTS];
    uint8_t used;
} mr_scene_t;

typedef void (*mr_scene_emit_fn)(void *ctx, uint8_t port, const uint8_t *data, uint8_t len);

/*
 * Dual-scene MIDI voice/probability splitter with ref-counted note tracking.
 *
 * Two scenes (side 0 = A, side 1 = B) feed their emitted MIDI messages through
 * mr_scene_mix_filter(). Note-ons pass with probability (1 - xfade) for A and
 * xfade for B. Every note-on that passes is tracked per (side, port, ch, note)
 * so its matching note-off always passes and never strands a note.
 *
 * When `allow_overlap` is false (merged MIDI bus: standalone midi-ranger / external
 * MIDI outs), notes held by both sides are ref-counted so a shared pitch gets one
 * Note-On and waits for both sides to release before sending Note-Off. When true
 * (separate synth engines A & B), each side tracks only its own notes independently.
 */
typedef struct {
    uint16_t xfade; /* 0..MR_SCENE_XFADE_MAX */
    uint32_t rng;   /* deterministic xorshift32 */
    bool allow_overlap;
    uint8_t held[2][APP_MAX_PORTS][16][MIDI_NOTE_COUNT / 8];
} mr_scene_mix_t;

void mr_scene_mix_init(mr_scene_mix_t *m, bool allow_overlap);
void mr_scene_mix_set_xfade(mr_scene_mix_t *m, uint16_t xfade);

/* Returns true if this message from `side` (0=A, 1=B) on `port` should be emitted. */
bool mr_scene_mix_filter(mr_scene_mix_t *m, uint8_t side, uint8_t port, const uint8_t *data, uint8_t len);

/* Release every note currently held by `side` (only emitting Note-Offs not held by the other side
 * when !allow_overlap). Call before reloading/switching a scene or on panic. */
void mr_scene_mix_flush_side(mr_scene_mix_t *m, uint8_t side, mr_scene_emit_fn emit, void *ctx);
void mr_scene_mix_flush_all(mr_scene_mix_t *m, mr_scene_emit_fn emit, void *ctx);

/* Unique sounding notes currently on the output (union of sides if !allow_overlap, sum if true). */
uint32_t mr_scene_mix_sounding(const mr_scene_mix_t *m);

/* Capture / apply a full scene snapshot on a running app_t. */
void mr_scene_capture(const app_t *app, mr_scene_t *dst);
void mr_scene_apply(app_t *app, const mr_scene_t *src);

/* Serialize / parse one scene as the standard midi-ranger .syx stream (settings + all 16 patterns). */
size_t mr_scene_to_sysex(const mr_scene_t *s, uint8_t *out, size_t cap);
bool mr_scene_from_sysex(mr_scene_t *s, const uint8_t *msgs, size_t len);

/* True if `msg` is F0 7D 'M' 'R' 04 <slot 0..15> F7 (target scene slot for hardware SysEx). */
bool mr_scene_sysex_slot(const uint8_t *msg, size_t len, uint8_t *slot);

#endif /* MR_SCENES_H */
