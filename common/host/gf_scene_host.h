/*
 * gf_scene_host.h - Dual-engine voice-stealing & continuous-morph Scene host over gf_host_t.
 *
 * Portable C11, no malloc. Two operating modes:
 *   GF_SCENE_MODE_DUAL_VOICE  (Fuzz Buck, Gnomerheim):
 *     Two full gf_host_t instances (host[0] = Scene A, host[1] = Scene B) run in parallel
 *     locked to one clock. Direct keyboard notes split proportionally across A and B, and
 *     currently-held notes actively migrate/steal between A and B as `xfade` moves. Each
 *     scene's embedded midi-ranger runs in parallel and splits arp notes via mr_scene_mix_t.
 *   GF_SCENE_MODE_MORPH  (Formula Drum):
 *     One gf_host_t (host[0]) runs with Octatrack-style continuous morphing of float
 *     parameters in normalized space between Scene A and Scene B, while discrete parameters
 *     snap cleanly at xfade >= 0.5 (skipping transport/record toggles during sweeps).
 */
#ifndef GF_SCENE_HOST_H
#define GF_SCENE_HOST_H

#include <stdbool.h>
#include <stdint.h>

#include "gf_host.h"
#include "gf_mod.h"
#include "mr_scenes.h"

#define GF_SCENE_MAX_HELD 64
#define GF_SCENE_CHUNK 512
#define GF_SCENE_HOST_IDS 64

typedef enum {
    GF_SCENE_MODE_DUAL_VOICE = 0,
    GF_SCENE_MODE_MORPH = 1,
} gf_scene_mode_t;

typedef struct {
    uint8_t ch;
    uint8_t note;
    uint8_t vel;
    uint8_t side; /* 0 = Scene A, 1 = Scene B */
    uint32_t seq;
} gf_scene_held_t;

typedef struct {
    gf_scene_mode_t mode;
    const synth_engine_t *eng;
    gf_host_t host[2]; /* MORPH uses only host[0] */
    float xfade;       /* 0.0 = 100% A .. 1.0 = 100% B */

    /* ---- DUAL_VOICE state ---- */
    gf_scene_held_t held[GF_SCENE_MAX_HELD];
    uint8_t n_held;
    uint32_t press_seq;
    float mono_err;
    mr_scene_mix_t mr_mix;
    uint8_t ext_held[2][APP_MAX_PORTS][16][MIDI_NOTE_COUNT / 8];
    uint8_t flush_mr_mask;
    uint8_t retrigger_mr_mask;
    uint8_t mr_in_held[16][MIDI_NOTE_COUNT];
    uint32_t idle_frames[2];
    uint16_t last_chains[2];

    const float *aux_in[2 * GF_MOD_INS];
    uint32_t aux_in_frames;
    float *aux_out[2 * GF_AUX_OUTS];
    uint32_t aux_out_frames;

    mr_plugin_event_t side_keys[2][GF_HOST_MAX_EVENTS];
    mr_plugin_event_t mr_raw[2][GF_HOST_MAX_EVENTS];
    mr_plugin_event_t mr_filt[2][GF_HOST_MAX_EVENTS];
    mr_plugin_event_t mr_rein[GF_HOST_MAX_EVENTS];
    mr_plugin_event_t chunk_in[GF_HOST_MAX_EVENTS];
    float tmp_l[GF_SCENE_CHUNK];
    float tmp_r[GF_SCENE_CHUNK];
    float tmp_aux[2 * GF_AUX_OUTS][GF_SCENE_CHUNK];

    /* ---- MORPH state ---- */
    float morph_eng[2][GF_HOST_MAX_ENGINE_IDS]; /* normalized 0..1 per scene */
    float morph_applied[GF_HOST_MAX_ENGINE_IDS];
    uint8_t morph_valid[GF_HOST_MAX_ENGINE_IDS];
    float morph_host[2][GF_SCENE_HOST_IDS]; /* plain values */
    bool morph_dirty;
    uint16_t skip_ids[4]; /* seq.play, seq.rec, seq.fill (0xFFFF = unused) */
} gf_scene_host_t;

/* Initialize. In DUAL_VOICE mode both `st_a` and `st_b` must be non-NULL (caller-owned,
 * 16-byte aligned, eng->state_size bytes each). In MORPH mode `st_b` may be NULL. */
void gf_scene_host_init(gf_scene_host_t *sh, const synth_engine_t *eng, gf_scene_mode_t mode, void *st_a,
                        void *st_b, uint32_t sample_rate);
void gf_scene_host_set_sample_rate(gf_scene_host_t *sh, uint32_t sample_rate);
void gf_scene_host_set_transport(gf_scene_host_t *sh, uint32_t us_per_quarter, bool has_position, uint32_t ticks,
                                 uint16_t frac16, bool playing);

void gf_scene_host_set_xfade(gf_scene_host_t *sh, float xfade);
float gf_scene_host_xfade(const gf_scene_host_t *sh);

/* Access underlying host (in MORPH mode both sides return &sh->host[0]). */
gf_host_t *gf_scene_host_side(gf_scene_host_t *sh, uint8_t side);
const gf_host_t *gf_scene_host_side_c(const gf_scene_host_t *sh, uint8_t side);

/* Call before replacing Scene A (0) or Scene B (1) settings in DUAL_VOICE mode so held notes
 * release cleanly on that side and midi-ranger retriggers held keys after reload. */
void gf_scene_host_flush_side(gf_scene_host_t *sh, uint8_t side);
void gf_scene_host_panic(gf_scene_host_t *sh, bool hard);

void gf_scene_host_audio_in(gf_scene_host_t *sh, const float *const *in, uint32_t frames);
void gf_scene_host_audio_out(gf_scene_host_t *sh, float *const *out, uint32_t frames);

uint32_t gf_scene_host_process_midi(gf_scene_host_t *sh, const mr_plugin_event_t *in, uint32_t n_in, float *l,
                                    float *r, uint32_t frames, mr_plugin_event_t *out, uint32_t max_out);

/* Combined status / status_ex across both engines (DUAL_VOICE) or the single engine (MORPH). */
void gf_scene_host_status(gf_scene_host_t *sh, gf_engine_status_t *out);
uint32_t gf_scene_host_status_ex(gf_scene_host_t *sh, float *out, uint32_t cap);

/* MORPH-mode scene endpoints (normalized engine params 0..1, plain host params). */
void gf_scene_host_morph_set(gf_scene_host_t *sh, uint8_t side, uint16_t eng_id, float norm);
void gf_scene_host_morph_set_host(gf_scene_host_t *sh, uint8_t side, uint16_t host_id, float plain);
void gf_scene_host_morph_apply(gf_scene_host_t *sh);
bool gf_scene_host_morph_side_b(const gf_scene_host_t *sh);

/* Inspection helper: how many currently-held direct notes live on A vs B (DUAL_VOICE). */
void gf_scene_host_held_counts(const gf_scene_host_t *sh, uint32_t *count_a, uint32_t *count_b);

#endif /* GF_SCENE_HOST_H */
