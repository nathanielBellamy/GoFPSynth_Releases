/*
 * gf_mod.h - Audio-reactive modulation (docs/audio-mod-plan.md): sidechain ducking, generalised.
 *
 * Sources: 4 stereo audio inputs (the plug-in's "Sidechain 1..4" buses, a board's ADC), the
 * engine's own parts (pre-fader: a muted "ghost kick" still ducks), and on a drum machine its
 * tracks' hits (a trigger, whatever the sound does after it).
 *
 * Every part has GF_MOD_SLOTS slots, and the master has GF_MOD_SLOTS more. A slot: source, band
 * (Full / Low / Mid / High), destination (a parameter of the engine's own list), amount (-100 %
 * .. +100 %), attack, release, threshold. Its envelope (0..1) x amount offsets the destination:
 *   a fader (GF_CURVE_FADER, a level): gain x (1 + offset): -100 % cuts to silence, +100 % = x2;
 *   anything else: the offset is added to the knob's normalized value (clamped).
 * Several slots on one destination add. The parameters themselves never change (automation,
 * locks and knobs keep their values): engines read a modulated view (gf_mod_view / _value).
 *
 * Timing. Detection is per sample, as the engine renders; slots run at its control rate on what
 * the last control period heard: every source is one period late (32 samples, 0.7 ms at 48 kHz).
 * That keeps a render identical in any block size (reading ahead would depend on where the
 * host's blocks end) and makes cycles harmless (A ducks on B while B ducks on A).
 *
 * Per engine: embed a gf_mod_t; gf_mod_init with its destination keys; engine->audio_in calls
 * gf_mod_audio_in; at each control tick gf_mod_tick; after each rendered span gf_mod_advance;
 * part buses go to gf_mod_feed (pre-fader), hits to gf_mod_hit. The settings are ordinary
 * parameter rows (GF_MOD_PART_ROWS / GF_MOD_MASTER_ROWS below), not part of a patch: ducking
 * belongs to the song.
 *
 * C11, no malloc, float only.
 */
#ifndef GF_MOD_H
#define GF_MOD_H

#include <stdbool.h>
#include <stdint.h>

#include "gf_params.h"

#define GF_MOD_INS 4        /* stereo audio inputs */
#define GF_AUX_OUTS 7       /* stereo outputs besides Main: Out 2..8 (a part's pre-fader copy) */
#define GF_MOD_SLOTS 4      /* per part, and on the master */
#define GF_MOD_ROWS 7       /* settings per slot */
#define GF_MOD_NROWS (GF_MOD_SLOTS * GF_MOD_ROWS) /* 28 */
#define GF_MOD_MAX_DESTS 32
#define GF_MOD_MASTER GF_PARTS /* "part" index of the master's slots */
#define GF_MOD_RANGE_DB 24.f   /* the threshold .. threshold + this maps to 0 .. 1 */

/* A slot's rows, in order (slot k's row r: base + k * GF_MOD_ROWS + r). */
enum { GF_MOD_R_SOURCE, GF_MOD_R_BAND, GF_MOD_R_DEST, GF_MOD_R_AMOUNT, GF_MOD_R_ATTACK, GF_MOD_R_RELEASE, GF_MOD_R_THRESH };

/* Sources (the "modN.source" list). Synths list the first GF_MOD_NSRC_SYNTH, drum machines all. */
enum {
    GF_MOD_SRC_OFF = 0,
    GF_MOD_SRC_IN = 1,                          /* + input 0..3 */
    GF_MOD_SRC_PART = GF_MOD_SRC_IN + GF_MOD_INS, /* + part 0..15 (pre-fader) */
    GF_MOD_SRC_HIT = GF_MOD_SRC_PART + GF_PARTS,  /* + track 0..15: its hits (drum machines) */
    GF_MOD_NSRC_DRUM = GF_MOD_SRC_HIT + GF_PARTS,
    GF_MOD_NSRC_SYNTH = GF_MOD_SRC_HIT,
};
enum { GF_MOD_BAND_FULL, GF_MOD_BAND_LOW, GF_MOD_BAND_MID, GF_MOD_BAND_HIGH, GF_MOD_NBANDS };

extern const char *const gf_mod_src_synth[GF_MOD_NSRC_SYNTH]; /* "Off", "In 1".., "Part 1".. */
extern const char *const gf_mod_src_drum[GF_MOD_NSRC_DRUM];   /* "Off", "In 1".., "Track 1".., "Hit 1".. */
extern const char *const gf_mod_band_names[GF_MOD_NBANDS];

/* status_ex block (gf_mod_status): input levels, then every slot's envelope (0..1). */
#define GF_MOD_EX_IN 0                                   /* + input: level 0..1 (decaying peak) */
#define GF_MOD_EX_ENV GF_MOD_INS                         /* + part * GF_MOD_SLOTS + slot (master = part 16) */
#define GF_MOD_EX_COUNT (GF_MOD_INS + (GF_PARTS + 1) * GF_MOD_SLOTS)

typedef struct {
    float dc, lo1, lo2, hi; /* one-pole states: DC block, low band (2 poles), the high band's split */
    float pk[GF_MOD_NBANDS]; /* peaks since the last tick */
} gf_mod_det_t;

typedef struct {
    float env, att, rel; /* envelope; its coefficients for ... */
    float att_s, rel_s;  /* ... these times (recomputed when they change) */
    uint32_t hold;       /* hit sources: control periods the hit holds */
    float hv;
} gf_mod_env_t;

typedef struct {
    float sr, T;    /* sample rate, control period (s) */
    uint32_t ctrl;  /* control period (samples) */
    float c_dc, c_lo, c_hi;
    /* the inputs for the block being rendered (engine->audio_in) */
    const float *in[2 * GF_MOD_INS];
    uint32_t in_len, in_read, in_pos; /* frames; read up to; rendered up to */
    gf_mod_det_t det[GF_MOD_INS + GF_PARTS];
    float hit[GF_PARTS];
    uint32_t used; /* detectors some slot reads (bit = det index) */
    uint32_t active; /* parts (bit 16: master) with a non-zero offset */
    uint8_t ndest[2];
    const gf_param_t *dest[2][GF_MOD_MAX_DESTS]; /* [0] parts, [1] master */
    gf_mod_env_t env[GF_PARTS + 1][GF_MOD_SLOTS];
    float off[GF_PARTS + 1][GF_MOD_MAX_DESTS];
    float meter[GF_MOD_INS];
    /* the copy outputs for the block being rendered (engine->audio_out) */
    float *out[2 * GF_AUX_OUTS];
    uint32_t out_len, out_pos;
    uint8_t copy[GF_PARTS]; /* 0: none; k: Out k + 1 ("part.output") */
} gf_mod_t;

/* "part.output": a part's pre-fader copy to Out 2..8 (it stays in the main mix too). */
#define GF_OUT_NAMES_COUNT (1 + GF_AUX_OUTS)
extern const char *const gf_out_names[GF_OUT_NAMES_COUNT]; /* "Off", "Out 2".."Out 8" */

/* `dests` / `mdests`: the destinations' parameter keys in the engine's table (per-part and
 * global), in the order of the "modN.dest" / "master.modN.dest" lists. A per-part key on the
 * master's list isn't applied by gf_mod_view / _value: the engine applies it to every part
 * itself (m->off[GF_MOD_MASTER][d], e.g. "all parts' cutoff"). */
void gf_mod_init(gf_mod_t *m, float sample_rate, uint32_t ctrl, const gf_param_table_t *t, const char *const *dests,
                 uint8_t ndests, const char *const *mdests, uint8_t nmdests);
/* The audio for the next render() call: in[2k], in[2k + 1] = input k's L, R (NULL: silent), frames
 * long; in = NULL: no input (the pointers are forgotten). */
void gf_mod_audio_in(gf_mod_t *m, const float *const *in, uint32_t frames);
/* A control tick. rows[p] = part p's GF_MOD_NROWS settings (plain; NULL: none),
 * rows[GF_MOD_MASTER] the master's. Takes the peaks heard since the last tick. */
void gf_mod_tick(gf_mod_t *m, const float *const rows[GF_PARTS + 1]);
/* n samples were rendered. */
void gf_mod_advance(gf_mod_t *m, uint32_t n);
/* Part p's audio (pre-fader), for part sources. Cheap to call when no slot reads it. */
void gf_mod_feed(gf_mod_t *m, uint8_t part, const float *l, const float *r, uint32_t n);
static inline bool gf_mod_wants(const gf_mod_t *m, uint8_t part) { return (m->used >> (GF_MOD_INS + part)) & 1u; }
/* The copy outputs for the next render() call(s), `frames` in all: out[2k], out[2k + 1] = Out k + 2
 * L, R (NULL: not connected). Zeroed here; parts copied to an output add into it as they render.
 * out = NULL: forgotten. */
void gf_mod_audio_out(gf_mod_t *m, float *const *out, uint32_t frames);
/* Part p's copy output: 0 = none, 1..GF_AUX_OUTS = Out 2..8. */
static inline void gf_mod_set_copy(gf_mod_t *m, uint8_t part, uint8_t out)
{
    if (part < GF_PARTS) m->copy[part] = out <= GF_AUX_OUTS ? out : 0;
}
/* Part p's audio, pre-fader: a source for slots (gf_mod_feed) and its copy output. */
void gf_mod_tap(gf_mod_t *m, uint8_t part, const float *l, const float *r, uint32_t n);
static inline bool gf_mod_taps(const gf_mod_t *m, uint8_t part)
{
    return gf_mod_wants(m, part) || (part < GF_PARTS && m->copy[part] && m->out_len);
}
/* Track `part` was hit (vel 0..1). */
void gf_mod_hit(gf_mod_t *m, uint8_t part, float vel);

/* Is part p (GF_MOD_MASTER: the master) modulated right now? */
static inline bool gf_mod_on(const gf_mod_t *m, int part) { return (m->active >> part) & 1u; }
/* A parameter's value, modulated by `off` (the sum of its slots). */
float gf_mod_apply(const gf_param_t *p, float plain, float off);
/* `src` (an engine's settings array, by slot & 0xFF) with part p's modulation applied, in dst
 * (n floats); returns dst, or src when nothing modulates p. */
const float *gf_mod_view(const gf_mod_t *m, int part, const float *src, float *dst, uint32_t n);
/* One setting (slot & 0xFF) of part p, modulated. */
float gf_mod_value(const gf_mod_t *m, int part, uint16_t slot, float plain);
/* GF_MOD_EX_COUNT floats (status_ex). */
void gf_mod_status(gf_mod_t *m, float *out);

/* ---- parameter rows ----
 * GF_MOD_PART_ROWS(id0, slot0, nsrc, srcs, ndest, dests): 28 per-part rows, IDs id0 + 16 * i;
 * GF_MOD_MASTER_ROWS(id0, slot0, ...): 28 global rows, IDs id0 + i. Slots slot0 + i. */
#define GF_MOD_ROW_(ID, SLOT, KEY, NAME, SHORT, SCOPE, KIND, CURVE, UNIT, FLAGS, COUNT, MIN, MAX, DEF, LABELS)      \
    {(uint16_t)(ID), (uint16_t)(SLOT), KEY, NAME, SHORT, SCOPE, KIND, CURVE, UNIT, FLAGS, COUNT, MIN, MAX, DEF, LABELS}
#define GF_MOD_SLOT_ROWS_(ID0, STEP, SLOT0, K, KP, NP, SP, SCOPE, NSRC, SRCS, NDST, DSTS)                              \
    GF_MOD_ROW_((ID0) + (((K) - 1) * GF_MOD_ROWS + 0) * (STEP), (SLOT0) + ((K) - 1) * GF_MOD_ROWS + 0, KP #K ".source",  \
                NP #K " source", SP #K "Src", SCOPE, GF_KIND_LIST, GF_CURVE_LIN, GF_UNIT_NONE, GF_PF_NOAUTO, NSRC, 0,     \
                (NSRC) - 1, 0, SRCS),                                                                                    \
    GF_MOD_ROW_((ID0) + (((K) - 1) * GF_MOD_ROWS + 1) * (STEP), (SLOT0) + ((K) - 1) * GF_MOD_ROWS + 1, KP #K ".band",   \
                NP #K " band", SP #K "Band", SCOPE, GF_KIND_LIST, GF_CURVE_LIN, GF_UNIT_NONE, GF_PF_NOAUTO,               \
                GF_MOD_NBANDS, 0, GF_MOD_NBANDS - 1, 0, gf_mod_band_names),                                              \
    GF_MOD_ROW_((ID0) + (((K) - 1) * GF_MOD_ROWS + 2) * (STEP), (SLOT0) + ((K) - 1) * GF_MOD_ROWS + 2, KP #K ".dest",   \
                NP #K " destination", SP #K "Dest", SCOPE, GF_KIND_LIST, GF_CURVE_LIN, GF_UNIT_NONE, GF_PF_NOAUTO, NDST, \
                0, (NDST) - 1, 0, DSTS),                                                                                 \
    GF_MOD_ROW_((ID0) + (((K) - 1) * GF_MOD_ROWS + 3) * (STEP), (SLOT0) + ((K) - 1) * GF_MOD_ROWS + 3, KP #K ".amount", \
                NP #K " amount", SP #K "Amt", SCOPE, GF_KIND_FLOAT, GF_CURVE_LIN, GF_UNIT_BIPCT, 0, 0, -1, 1, 0, NULL),   \
    GF_MOD_ROW_((ID0) + (((K) - 1) * GF_MOD_ROWS + 4) * (STEP), (SLOT0) + ((K) - 1) * GF_MOD_ROWS + 4, KP #K ".attack", \
                NP #K " attack", SP #K "Atk", SCOPE, GF_KIND_FLOAT, GF_CURVE_SQR, GF_UNIT_SEC, 0, 0, 0.0005f, 0.25f,     \
                0.003f, NULL),                                                                                           \
    GF_MOD_ROW_((ID0) + (((K) - 1) * GF_MOD_ROWS + 5) * (STEP), (SLOT0) + ((K) - 1) * GF_MOD_ROWS + 5, KP #K ".release",\
                NP #K " release", SP #K "Rel", SCOPE, GF_KIND_FLOAT, GF_CURVE_SQR, GF_UNIT_SEC, 0, 0, 0.005f, 2.f,       \
                0.15f, NULL),                                                                                            \
    GF_MOD_ROW_((ID0) + (((K) - 1) * GF_MOD_ROWS + 6) * (STEP), (SLOT0) + ((K) - 1) * GF_MOD_ROWS + 6, KP #K ".thresh", \
                NP #K " threshold", SP #K "Thr", SCOPE, GF_KIND_FLOAT, GF_CURVE_LIN, GF_UNIT_DB, 0, 0, -60, 0, -30, NULL)
#define GF_MOD_ROWS_(ID0, STEP, SLOT0, KP, NP, SP, SCOPE, NSRC, SRCS, NDST, DSTS)                                     \
    GF_MOD_SLOT_ROWS_(ID0, STEP, SLOT0, 1, KP, NP, SP, SCOPE, NSRC, SRCS, NDST, DSTS),                                 \
    GF_MOD_SLOT_ROWS_(ID0, STEP, SLOT0, 2, KP, NP, SP, SCOPE, NSRC, SRCS, NDST, DSTS),                                 \
    GF_MOD_SLOT_ROWS_(ID0, STEP, SLOT0, 3, KP, NP, SP, SCOPE, NSRC, SRCS, NDST, DSTS),                                 \
    GF_MOD_SLOT_ROWS_(ID0, STEP, SLOT0, 4, KP, NP, SP, SCOPE, NSRC, SRCS, NDST, DSTS)
#define GF_MOD_PART_ROWS(ID0, SLOT0, NSRC, SRCS, NDST, DSTS)                                                           \
    GF_MOD_ROWS_(ID0, GF_PARTS, SLOT0, "mod", "Mod ", "M", GF_SCOPE_PART, NSRC, SRCS, NDST, DSTS)
#define GF_MOD_MASTER_ROWS(ID0, SLOT0, NSRC, SRCS, NDST, DSTS)                                                         \
    GF_MOD_ROWS_(ID0, 1, SLOT0, "master.mod", "Master mod ", "MM", GF_SCOPE_GLOBAL, NSRC, SRCS, NDST, DSTS)

#endif /* GF_MOD_H */
