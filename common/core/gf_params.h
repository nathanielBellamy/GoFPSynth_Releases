/*
 * gf_params.h - A synth's parameters, described once (the family's take on midi-ranger's R6).
 *
 * Every synth in the family describes its settings in one flat table of gf_param_t. The same
 * table drives the engine (gf_engine.h: set_param), the VST3 parameters and editor, presets and
 * SysEx (gf_preset.h), and later the hardware panel. A synth adds settings here and nowhere else.
 *
 * Values. Each parameter has a *plain* value in its own unit (Hz, seconds, dB, an index into a
 * list...) and a *normalized* value 0..1 (what hosts automate and presets store). The table
 * says how they map (curve) and how the plain value reads ("1.2 kHz", "350 ms", "LP24").
 *
 * IDs are stable forever: append only, never reuse or renumber (projects and presets store
 * them). A per-part parameter has GF_PARTS instances: instance i (Part i + 1) has ID `id + i`,
 * so a per-part row reserves GF_PARTS IDs. Global ones have one instance.
 *
 * C11, no heap, no hardware.
 */
#ifndef GF_PARAMS_H
#define GF_PARAMS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GF_PARTS 16 /* multitimbral parts, = MIDI channels (midi-ranger's PARAM_PARTS too) */
#define GF_DEFAULT_PARTS 2 /* parts enabled by default (GF_PF_DEF_LAYER): multitimbral out of the box */

typedef enum {
    GF_SCOPE_GLOBAL = 0, /* one instance                        */
    GF_SCOPE_PART,       /* GF_PARTS instances: id + part         */
} gf_scope_t;

typedef enum {
    GF_KIND_FLOAT = 0, /* continuous: min..max along `curve`                         */
    GF_KIND_INT,       /* whole numbers min..max (plain = the number)                 */
    GF_KIND_LIST,      /* labels[0..count-1] (plain = the index)                      */
    GF_KIND_TOGGLE,    /* Off / On (plain 0 / 1)                                      */
} gf_kind_t;

typedef enum {
    GF_CURVE_LIN = 0, /* min + n * (max - min)                                         */
    GF_CURVE_EXP,     /* min * (max / min)^n: frequencies, rates (min > 0)             */
    GF_CURVE_SQR,     /* min + n^2 * (max - min): times, where the short end matters   */
    GF_CURVE_CUBE,    /* min + n^3 * (max - min): long envelope times                  */
    GF_CURVE_FADER,   /* dB, a mixing desk's law: 0 dB at 75 %, max (> 0) at the top,
                       * gain (n / 0.75)^2 below (50 % = -7 dB, 25 % = -19 dB: even
                       * loudness across the travel), min (< 0, "-inf") at the bottom  */
} gf_curve_t;

#define GF_FADER_UNITY 0.75 /* GF_CURVE_FADER: where 0 dB sits */

typedef enum {
    GF_UNIT_NONE = 0,
    GF_UNIT_PCT,    /* 0..1 shown as 0..100 %                    */
    GF_UNIT_BIPCT,  /* -1..1 shown as -100..+100 %               */
    GF_UNIT_HZ,     /* "440 Hz", "1.2 kHz"                       */
    GF_UNIT_SEC,    /* "12 ms", "1.5 s"                          */
    GF_UNIT_ST,     /* semitones, signed                         */
    GF_UNIT_CENTS,  /* cents, signed                             */
    GF_UNIT_DB,     /* dB; the minimum reads "-inf"              */
    GF_UNIT_PAN,    /* -1..1: "L 40", "C", "R 40"                */
    GF_UNIT_OCT,    /* octaves, signed                           */
} gf_unit_t;

#define GF_PF_NOAUTO   0x01u /* saved, but not automatable (editor state, patch names)     */
#define GF_PF_DEF_INST 0x02u /* the default is the instance (Part n -> n - 1: MIDI channel) */
#define GF_PF_VOICE    0x04u /* voice-level: a key-map lock may override it (plan S3b)     */
#define GF_PF_HIDDEN   0x08u /* not shown in generic editors                               */
#define GF_PF_DEF_LAYER 0x10u /* the default is max for the first GF_DEFAULT_PARTS, else min */
#define GF_PF_DEF_GM    0x20u /* the default is a General MIDI drum note for the instance (drum machines' maps) */

/* The GM drum note a drum machine's track `inst` answers to by default: kick, snare, closed hat,
 * open hat, clap, low / mid / high tom, crash, ride, rim, cowbell, tambourine, hi / low conga,
 * maracas. */
uint8_t gf_gm_drum_note(uint8_t inst);

typedef struct gf_param {
    uint16_t id;            /* first instance's ID; stable forever                        */
    uint16_t slot;          /* the engine's own index for it (private to the engine)      */
    const char *key;        /* stable script name, e.g. "filter.cutoff"                   */
    const char *name;       /* "Filter cutoff"                                            */
    const char *short_name; /* <= 8 chars: "Cutoff"                                       */
    uint8_t scope, kind, curve, unit, flags;
    uint8_t count;          /* LIST: number of labels                                     */
    float min, max, def;    /* plain values (LIST/TOGGLE: indexes)                        */
    const char *const *labels;
} gf_param_t;

typedef struct {
    const gf_param_t *params; /* in ID order */
    size_t count;
    uint16_t id_end;          /* 1 + the highest instance ID */
} gf_param_table_t;

const gf_param_t *gf_param_find(const gf_param_table_t *t, uint16_t id, uint8_t *inst);
const gf_param_t *gf_param_by_key(const gf_param_table_t *t, const char *key);
uint8_t gf_param_instances(const gf_param_t *p);
/* The ID a control for `p` edits while part `part` (0-based) is selected. */
uint16_t gf_param_edit_id(const gf_param_t *p, uint8_t part);

/* Steps between values (0 = continuous): LIST count-1, INT max-min, TOGGLE 1. */
uint32_t gf_param_steps(const gf_param_t *p);
float gf_param_to_plain(const gf_param_t *p, double norm);
double gf_param_to_norm(const gf_param_t *p, float plain);
float gf_param_clamp(const gf_param_t *p, float plain); /* into range, and snapped for steps */
float gf_param_default(const gf_param_t *p, uint8_t inst);

/* "1.2 kHz", "LP24", "-inf". Always NUL-terminated; returns the length. */
size_t gf_param_format(const gf_param_t *p, float plain, char *buf, size_t cap);
/* "Part 3 Cutoff" / "Master". */
size_t gf_param_title(const gf_param_t *p, uint8_t inst, char *buf, size_t cap);
/* Parse text as typed by a user ("1.2k", "350 ms", "LP24"); false if it doesn't read. */
bool gf_param_parse(const gf_param_t *p, const char *text, float *plain);

/* Sanity check for tests: IDs ascending and non-overlapping, keys unique, defaults in range. */
bool gf_param_table_valid(const gf_param_table_t *t, char *why, size_t cap);

#endif /* GF_PARAMS_H */
