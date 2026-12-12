/*
 * mr_plugin.h - Runs the midi-ranger core inside a plugin host's audio blocks.
 *
 * Plain C, no plugin SDK: the VST3 shell (src/platform/vst3/) only converts
 * events in and out, so everything here is covered by the host unit tests.
 *
 * Ports. Core port 0 is the plugin's MIDI input (any channel). Core ports 1..8 are
 * its 8 MIDI outputs (event output buses 0..7: as many as the STM32 box has DIN
 * outs, plan/04), 16 channels each. The 16 Parts play wherever their destinations
 * say (app_dest_t): by default Parts 1, 2 -> Out 1, channels 1, 2. The host routes by
 * output and channel (e.g. Reaper sends Out 1 channel 1 to one synth track).
 *
 * Time (R2). A sample counter drives the core's microsecond clock. Inside a
 * block the core runs at every input event and at every deadline it reports
 * (app_next_due: a chord settling, later arp steps), so its output lands on
 * the exact sample, whatever the host's block size. The host's tempo and
 * timeline feed the core's transport (mr_plugin_set_transport).
 *
 * Never strand a note: every note-on we output is tracked per output + channel, and
 * mr_plugin_panic() turns them all off on the next process call. The same for
 * pitch bend (vintage drift): a channel we left bent goes back to centre.
 */
#ifndef MR_PLUGIN_H
#define MR_PLUGIN_H

#include <stdbool.h>
#include <stdint.h>

#include "app.h"
#include "params.h"

#define MR_PLUGIN_OUTS 8 /* MIDI outputs = core ports 1..8 (port 0 is the input) */
#define MR_PLUGIN_DEFAULT_DESTS 2 /* Parts 1 and 2 -> Out 1, channels 1 and 2 */
_Static_assert(MR_PLUGIN_OUTS < APP_MAX_PORTS, "every out needs a core port");

/* One short MIDI message at a sample offset inside the current block. */
typedef struct {
    uint32_t offset; /* 0 .. n_samples-1 */
    uint8_t len;     /* 1..3 */
    uint8_t data[3]; /* status, data1, data2 */
    uint8_t port;    /* output events: which output, 0..MR_PLUGIN_OUTS-1 (input: unused) */
} mr_plugin_event_t;

typedef struct {
    uint32_t events_in;
    uint32_t events_out;
    uint32_t out_overflow; /* output events lost because the host buffer was full */
    uint32_t dropped_system; /* SysEx / system bytes the plugin can't output */
    uint32_t stray_note_offs; /* note-offs swallowed: we never sent that note-on */
} mr_plugin_stats_t;

typedef struct {
    app_t app;
    app_config_t cfg; /* what we asked for; app.cfg is what's in effect */

    uint32_t sample_rate;
    uint64_t sample_pos; /* samples since init: the clock */
    uint32_t now_us; /* core time: floor(sample * 1e6 / rate), wraps */

    /* Host transport for the next block (mr_plugin_set_transport). */
    bool transport_pending;
    uint32_t host_us_per_quarter;
    uint32_t host_ticks;
    uint16_t host_frac16;
    bool host_playing;
    bool host_has_position;

    /* Notes we've turned on and not yet off: bit n of sounding[out][ch][n/8]. */
    uint8_t sounding[MR_PLUGIN_OUTS][16][MIDI_NOTE_COUNT / 8];
    uint16_t bent[MR_PLUGIN_OUTS]; /* bit ch: the last bend we sent there isn't centre (M15) */
    bool panic_pending;
    app_mask_t parts_dirty; /* bit n: part n changed, re-voice next block */
    bool dests_dirty;       /* destinations changed (cfg.dest): apply next block */
    bool ensemble_dirty; /* ensemble settings changed: apply next block */
    bool memory_dirty;   /* chord memory to restore next block */
    chord_shape_t memory_in;
    /* The part being edited ("edit.part", 0-based). Recording follows it: Rec / Undo /
     * Clear act on that part. Buttons (rising edge = press) and the arm apply at the
     * start of the next block (they can release notes). */
    uint8_t edit_part;
    uint8_t rec_buttons;    /* bit 0 rec, 1 undo, 2 clear: last value seen */
    uint8_t rec_actions;    /* same bits: pressed, to do next block        */
    bool rec_arm_dirty;     /* arm edit_part next block                    */
    /* The core changed settings itself (auto length, freeze -> Sequence, M13e): copied
     * into `cfg` at the end of the block; `params_changed` tells the shell to report them. */
    uint8_t cfg_rev_seen;
    bool params_changed;

    /* Output buffer for the block being processed (set by mr_plugin_process). */
    mr_plugin_event_t *out;
    uint32_t out_max;
    uint32_t out_count;
    uint32_t cur_offset;

    mr_plugin_stats_t stats;
} mr_plugin_t;

/* Defaults: chord engine on, Parts 1, 2 -> Out 1 channels 1, 2 (mr_plugin_default_dests). Don't
 * move or copy `p` afterwards (the core points into it). */
void mr_plugin_init(mr_plugin_t *p, uint32_t sample_rate);

/* Host changed the sample rate (only while not processing). Keeps the config. */
void mr_plugin_set_sample_rate(mr_plugin_t *p, uint32_t sample_rate);

/*
 * Process one host block.
 *   in      events sorted by offset (ties keep their order); offsets >= n_samples
 *           are treated as n_samples-1
 *   out     filled with output events, sorted by offset
 * Returns the number of output events written. n_samples may be 0 (flush).
 */
uint32_t mr_plugin_process(mr_plugin_t *p, const mr_plugin_event_t *in, uint32_t n_in,
                           uint32_t n_samples, mr_plugin_event_t *out, uint32_t max_out);

/*
 * The host's musical state at the start of the next block: tempo, and (if the
 * host has a timeline) the position in TRANSPORT_PPQ ticks (+ frac16/65536 of a
 * tick: rounding to whole ticks would put steps up to half a tick off) and whether it's
 * playing. While playing, the core is locked to the host's position every
 * block; while stopped it free-runs at the tempo.
 */
void mr_plugin_set_transport(mr_plugin_t *p, uint32_t us_per_quarter, bool has_position,
                             uint32_t ticks, uint16_t frac16, bool playing);

/* Turn off every note we're sounding, at offset 0 of the next process call,
 * and reset the chord engines (forget held keys). */
void mr_plugin_panic(mr_plugin_t *p);

/* Settings. Each one that changes routing panics first, so no note is left
 * hanging on a channel that's no longer ours. */
void mr_plugin_set_chords(mr_plugin_t *p, bool enabled);
void mr_plugin_set_settle_ms(mr_plugin_t *p, uint8_t settle_ms);

/* Destinations (plan/04): where each part plays. Ports are 1..MR_PLUGIN_OUTS (Out 1 =
 * port 1). Applied at the start of the next block (notes are released first). */
void mr_plugin_set_dests(mr_plugin_t *p, const app_dest_t *dests, uint8_t count);
const app_dest_t *mr_plugin_dests(const mr_plugin_t *p, uint8_t *count);
/* The plug-in's defaults: Parts 1 and 2 -> Out 1, channels 1 and 2. */
void mr_plugin_default_dests(app_config_t *cfg);

/* Chord detection (M6): CHORD_MODE_*, key 0-11, CHORD_SCALE_*. Applies from the
 * next chord played (held notes aren't disturbed). */
void mr_plugin_set_detection(mr_plugin_t *p, uint8_t mode, uint8_t key, uint8_t scale);

/* Diatonic reach (CHORD_REACH_*): the first key is the root, a second key shifts
 * the inversion of every part. Live, like detection: applies from the next change. */
void mr_plugin_set_reach(mr_plugin_t *p, uint8_t reach);

/* How part `part_index` (0-based) voices chords: which tones, inversion, octave,
 * range, voices. Changes apply live without a panic: the old voicing's notes
 * are released and the new ones played (at offset 0 of the next process
 * call), common tones keep sounding. */
void mr_plugin_set_part(mr_plugin_t *p, uint8_t part_index, const chord_part_t *part);
const chord_part_t *mr_plugin_part(const mr_plugin_t *p, uint8_t part_index);

/* The ensemble arp (outs join it with rhythm CHORD_RHYTHM_ENSEMBLE). Applied at
 * the start of the next process call. */
void mr_plugin_set_ensemble(mr_plugin_t *p, const chord_ensemble_t *ens);
const chord_ensemble_t *mr_plugin_ensemble(const mr_plugin_t *p);

/* Chord memory (to save/restore with the project). Set applies next block. */
const chord_shape_t *mr_plugin_memory(const mr_plugin_t *p);
void mr_plugin_set_memory(mr_plugin_t *p, const chord_shape_t *shape);

/*
 * Any setting by its parameter-table ID (src/core/params.h) and value index.
 * Routing and output changes panic first; part / ensemble changes re-voice at
 * the start of the next block; detection-type settings switch live. Bypass and
 * panic are the host shell's business (it knows about edges and pass-through):
 * they're ignored here. Unknown IDs are ignored.
 */
void mr_plugin_set_param(mr_plugin_t *p, uint16_t id, uint8_t index);
uint8_t mr_plugin_get_param(const mr_plugin_t *p, uint16_t id);

/* Latch (chord keeps playing after the keys are released). Live. */
void mr_plugin_set_latch(mr_plugin_t *p, bool latch);

/* ---- patterns (M13). Call on the audio thread (between process calls). ---- */
/* By part index (0-based). */
const chord_pattern_t *mr_plugin_pattern(const mr_plugin_t *p, uint8_t part_index);
void mr_plugin_set_pattern(mr_plugin_t *p, uint8_t part_index, const chord_pattern_t *pat);
void mr_plugin_toggle_step(mr_plugin_t *p, uint8_t part_index, uint8_t step);
uint32_t mr_plugin_pattern_rev(const mr_plugin_t *p); /* changes whenever a pattern does */
bool mr_plugin_pattern_pos(const mr_plugin_t *p, uint8_t part_index, uint8_t *step);
/* Step editing (M13f): one field (STEP_F_*, params.h) of one step, by value index. */
void mr_plugin_set_step_field(mr_plugin_t *p, uint8_t part_index, uint8_t step, uint8_t field, uint8_t index);
/* Recording state, and the armed part (-1 = none). */
app_rec_state_t mr_plugin_rec_state(const mr_plugin_t *p, int *armed_part);

/*
 * "Export for board": the config the STM32 box should run to play what the plug-in
 * plays, from parameter values (`values[id]` = value index, for IDs < n; missing ones
 * take their default) and the destinations. Port 0 IN feeds the 16 parts; the plug-in's
 * Out n is the board's OUT port n (its DIN socket n), so destinations carry over as
 * they are. Then settings_dump_sysex() writes it with the patterns as a .syx stream.
 */
void mr_plugin_board_config(app_config_t *cfg, const uint8_t *values, size_t n, const app_dest_t *dests,
                            uint8_t dest_count);

/* How many notes are currently sounding (all outputs and channels). For tests and meters. */
uint32_t mr_plugin_sounding_count(const mr_plugin_t *p);

/* Helpers for wrappers (mr_scene_plugin) that drive mr_song_t sample-accurately across slices:
 * sync host transport before ticking the song, and bind an output buffer so song harmony /
 * P-lock transitions emit directly into it at `offset` with full note tracking. */
void mr_plugin_sync_transport(mr_plugin_t *p);
/* Everything process() applies at a block's start (transport, panic flush, part / ensemble /
 * destination edits): with the output bound, before anything else runs in the block. */
void mr_plugin_apply_pending(mr_plugin_t *p);
void mr_plugin_bind_out(mr_plugin_t *p, uint32_t offset, mr_plugin_event_t *out, uint32_t count, uint32_t max_out);
uint32_t mr_plugin_unbind_out(mr_plugin_t *p);
uint32_t mr_plugin_now_us(const mr_plugin_t *p);

#endif /* MR_PLUGIN_H */
