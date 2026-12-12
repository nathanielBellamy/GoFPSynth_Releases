/*
 * mr_scene_plugin.h - Dual-engine 16-slot Scene wrapper over mr_plugin_t.
 *
 * Runs Scene A (plug[0]) and Scene B (plug[1]) in parallel locked to one host
 * transport, merging their MIDI outputs through mr_scene_mix_t (voice/probability
 * split with ref-counted note-off tracking). Edits apply to `edit_side` and live
 * auto-save into its scene slot (1..16).
 */
#ifndef MR_SCENE_PLUGIN_H
#define MR_SCENE_PLUGIN_H

#include "mr_plugin.h"
#include "mr_scenes.h"
#include "mr_song.h"

#define MR_SCENE_PLUG_EVENTS 2048

typedef struct {
    mr_plugin_t plug[2]; /* 0 = Scene A, 1 = Scene B */
    mr_scene_mix_t mix;
    mr_scene_t *slots; /* caller-owned [MR_SCENE_COUNT] */
    uint8_t scene_a;   /* 0..MR_SCENE_COUNT-1 */
    uint8_t scene_b;   /* 0..MR_SCENE_COUNT-1 */
    uint8_t edit_side; /* 0 = A, 1 = B */
    uint16_t xfade;      /* 0..MR_SCENE_XFADE_MAX */
    uint8_t flush_mask;  /* bit 0 = flush A notes, bit 1 = flush B notes on next process */
    uint8_t retrigger;   /* bit 0/1 = replay held input keys after scene reload */
    uint8_t in_held[16][MIDI_NOTE_COUNT]; /* currently held input key velocity (0 = up) */
    uint32_t pat_rev_seen[2];
    mr_song_t song; /* Song Patterns, Chaining & Live P-Locks (drives both Scene A & B) */
    bool solo_was_active;
    uint8_t solo_held[MR_PLUGIN_OUTS][16][MIDI_NOTE_COUNT / 8]; /* Solo Thru held notes */
    mr_plugin_event_t tmp[2][MR_SCENE_PLUG_EVENTS];
    mr_plugin_event_t rein[MR_SCENE_PLUG_EVENTS];
    mr_plugin_event_t solo_out[MR_SCENE_PLUG_EVENTS];
} mr_scene_plugin_t;

/* Initialize with caller-owned `slots[MR_SCENE_COUNT]` (all 16 initialized to plugin defaults). */
void mr_scene_plugin_init(mr_scene_plugin_t *sp, mr_scene_t *slots, uint32_t sample_rate);
void mr_scene_plugin_set_sample_rate(mr_scene_plugin_t *sp, uint32_t sample_rate);
void mr_scene_plugin_set_transport(mr_scene_plugin_t *sp, uint32_t us_per_quarter, bool has_position,
                                   uint32_t ticks, uint16_t frac16, bool playing);

void mr_scene_plugin_set_xfade(mr_scene_plugin_t *sp, uint16_t xfade);
void mr_scene_plugin_select(mr_scene_plugin_t *sp, uint8_t side, uint8_t slot);
void mr_scene_plugin_set_edit(mr_scene_plugin_t *sp, uint8_t side);
void mr_scene_plugin_copy(mr_scene_plugin_t *sp, uint8_t from_side, uint8_t to_side);

/* Load a scene snapshot directly into `slot` (applies live if `slot` is on A and/or B). */
void mr_scene_plugin_load_slot(mr_scene_plugin_t *sp, uint8_t slot, const mr_scene_t *src);
/* Read a scene snapshot from `slot` (captures live first if `slot` is active on A or B). */
void mr_scene_plugin_save_slot(mr_scene_plugin_t *sp, uint8_t slot, mr_scene_t *dst);

/* Active edit side pointer (convenience for reading harmony, patterns, rec state, etc.). */
mr_plugin_t *mr_scene_plugin_active(mr_scene_plugin_t *sp);
const mr_plugin_t *mr_scene_plugin_active_c(const mr_scene_plugin_t *sp);
uint8_t mr_scene_plugin_active_slot(const mr_scene_plugin_t *sp);

/* Live edits (applied to edit_side + live auto-saved to its slot; mirrored if scene_a == scene_b). */
void mr_scene_plugin_set_param(mr_scene_plugin_t *sp, uint16_t id, uint8_t index);
uint8_t mr_scene_plugin_get_param(const mr_scene_plugin_t *sp, uint16_t id);
void mr_scene_plugin_set_dests(mr_scene_plugin_t *sp, const app_dest_t *dests, uint8_t count);
void mr_scene_plugin_set_memory(mr_scene_plugin_t *sp, const chord_shape_t *shape);
void mr_scene_plugin_set_pattern(mr_scene_plugin_t *sp, uint8_t part_index, const chord_pattern_t *pat);
void mr_scene_plugin_toggle_step(mr_scene_plugin_t *sp, uint8_t part_index, uint8_t step);
void mr_scene_plugin_set_step_field(mr_scene_plugin_t *sp, uint8_t part_index, uint8_t step, uint8_t field,
                                    uint8_t index);
void mr_scene_plugin_panic(mr_scene_plugin_t *sp);

/* Process one host block across both scenes and emit the merged, voice-split MIDI events. */
uint32_t mr_scene_plugin_process(mr_scene_plugin_t *sp, const mr_plugin_event_t *in, uint32_t n_in,
                                 uint32_t n_samples, mr_plugin_event_t *out, uint32_t max_out);

uint32_t mr_scene_plugin_sounding_count(const mr_scene_plugin_t *sp);

/* Song Engine access & helpers (plan/05). Call on the audio thread between process calls. */
mr_song_t *mr_scene_plugin_song(mr_scene_plugin_t *sp);
const mr_song_t *mr_scene_plugin_song_c(const mr_scene_plugin_t *sp);
/* Snapshot a chord from a single root note using the active scene's chord detector + memory. */
void mr_scene_plugin_snapshot_root(const mr_scene_plugin_t *sp, uint8_t root, uint8_t vel, chord_harmony_t *out);
void mr_scene_plugin_song_rec_start(mr_scene_plugin_t *sp, uint8_t pat);
void mr_scene_plugin_song_rec_stop(mr_scene_plugin_t *sp, bool auto_play);

#endif /* MR_SCENE_PLUGIN_H */
