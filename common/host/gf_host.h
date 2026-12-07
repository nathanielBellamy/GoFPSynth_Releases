/*
 * gf_host.h - A family synth inside a host's audio blocks, with midi-ranger as its arpeggiator.
 *
 * Plain C, no plugin SDK (like midi-ranger's mr_plugin): the VST3 shell only converts events
 * and parameters, so everything here is covered by host tests. The STM32 build uses it too.
 *
 *   MIDI in --(Ranger off)--------------------------> channel -> parts -> engine -> audio
 *           \-(Ranger on)--> midi-ranger (mr_plugin) -> its destinations (port, channel) -/
 *
 * Only enabled parts play ("part.on", the engine's; Parts 1, 2 by default: gf_mix.h). What the
 * keyboard plays ("input.mode"):
 *   Layer (default)  every enabled part plays every note, whatever its channel: a layered,
 *                    multitimbral synth. A note-off goes to the parts its note-on went to, so
 *                    enabling / disabling parts never strands a note (or a held pedal).
 *   Channels         each enabled part listens on its MIDI channel ("part.channel", default
 *                    Part n = channel n; several parts on one channel layer): a DAW, a sequencer.
 * With Ranger on, the keyboard also plays midi-ranger, and midi-ranger's parts play its
 * destinations (port, channel). Port 1 is the synth: a destination's channel picks the synth
 * parts listening there, and those parts play the arp (the mixer strip's ARP button) while the
 * other enabled parts keep playing the keys: an arp over a pad. Every port also comes out as MIDI
 * (gf_host_process_midi: port n -> output n - 1), so the arp can drive other instruments too. The
 * family default: midi-ranger Part 1 -> port 1, channel 1, as an arp (gf_host_ranger_default).
 *
 * Sample accuracy: the engine renders up to each event's offset, then takes the event.
 *
 * The host's own settings have their own small table (gf_host_params); the engine's are in
 * engine->params, midi-ranger's in its params.h. A platform gives each table its ID range.
 */
#ifndef GF_HOST_H
#define GF_HOST_H

#include <stdbool.h>
#include <stdint.h>

#include "gf_engine.h"
#include "gf_host_params.h"
#include "gf_params.h"
#include "mr_plugin.h"

#define GF_HOST_MAX_EVENTS 2048
#define GF_HOST_MAX_ENGINE_IDS 8192 /* engine param IDs we can carry across a rate change */


typedef struct {
    const synth_engine_t *eng;
    void *st;
    mr_plugin_t mr;
    uint32_t sample_rate;
    uint8_t edit_part;
    bool ranger;
    uint8_t channel[GF_PARTS];
    uint8_t input;              /* GF_INPUT_* */
    const gf_param_t *on;       /* the engine's "part.on" (NULL: every part is enabled) */
    uint16_t direct;            /* parts the keys play directly (enabled, not fed by the arp) */
    uint16_t held[16][128];     /* the parts each held note went to (bit p = part p) */
    uint16_t pedal;             /* parts the keys put the sustain pedal down on */
    uint16_t bent;              /* parts the keys bent off centre */
    uint32_t events_in, events_engine;
    mr_plugin_event_t mr_out[GF_HOST_MAX_EVENTS];
    gf_engine_midi_t eng_out[GF_HOST_MAX_EVENTS]; /* the engine's own MIDI (its midi_out) */
    float carry[GF_HOST_MAX_ENGINE_IDS];
} gf_host_t;

/* `st` is engine->state_size bytes (16-byte aligned), owned by the caller. Don't move `h`. */
void gf_host_init(gf_host_t *h, const synth_engine_t *eng, void *st, uint32_t sample_rate);
/* Re-inits the engine at the new rate and puts every engine setting back. */
void gf_host_set_sample_rate(gf_host_t *h, uint32_t sample_rate);

/* Host settings, by gf_host_params ID, plain value. */
void gf_host_set_param(gf_host_t *h, uint16_t id, float plain);
float gf_host_get_param(const gf_host_t *h, uint16_t id);

/* midi-ranger's default value index for one of its parameters, as a family synth sets it up
 * (Part 1 arpeggiates); otherwise its own default. */
uint8_t gf_host_ranger_default(uint16_t mr_id);
/* The family's default destinations for midi-ranger: Part 1 -> port 1, channel 1. */
void gf_host_ranger_default_dests(app_config_t *cfg);

/*
 * One block: `in` sorted by offset (MIDI from the host: notes, controllers, bend...).
 * Writes `frames` samples to l and r.
 */
void gf_host_process(gf_host_t *h, const mr_plugin_event_t *in, uint32_t n_in, float *l, float *r,
                     uint32_t frames);
/* The same, and midi-ranger's output as MIDI (event.port = output 0..MR_PLUGIN_OUTS-1, i.e.
 * midi-ranger port 1..8; sorted by offset), plus the engine's own MIDI if it sends any (a drum
 * machine's external tracks: engine->midi_out), merged in by offset. Returns how many went to
 * `out` (at most max_out). */
uint32_t gf_host_process_midi(gf_host_t *h, const mr_plugin_event_t *in, uint32_t n_in, float *l, float *r,
                              uint32_t frames, mr_plugin_event_t *out, uint32_t max_out);

/* Render one block with caller-supplied (already-processed) midi-ranger events and direct-key
 * events (both sorted by offset). Used by gf_scene_host for dual-engine Scene crossfading. */
uint32_t gf_host_render_split(gf_host_t *h, const mr_plugin_event_t *mr_ev, uint32_t n_mr,
                              const mr_plugin_event_t *key_ev, uint32_t n_key, float *l, float *r,
                              uint32_t frames, mr_plugin_event_t *out, uint32_t max_out);

/* The audio inputs for the next gf_host_process* call (audio-reactive modulation, gf_mod.h):
 * in[2k], in[2k + 1] = input k's L, R (GF_MOD_INS inputs; NULL = silent), `frames` = that call's
 * frames. Call it with in = NULL after the block (the pointers are forgotten). Engines without
 * audio_in ignore it. */
void gf_host_audio_in(gf_host_t *h, const float *const *in, uint32_t frames);

/* The extra outputs (Out 2..8: parts' pre-fader copies, "part.output") for the next
 * gf_host_process* call: out[2k], out[2k + 1] = Out k + 2's L, R (NULL: not connected), zeroed
 * and filled by the engine. out = NULL after the block. Engines without audio_out ignore it. */
void gf_host_audio_out(gf_host_t *h, float *const *out, uint32_t frames);

/* Everything off: engine voices released (hard: silenced), midi-ranger's notes and keys forgotten. */
void gf_host_panic(gf_host_t *h, bool hard);

#endif /* GF_HOST_H */
