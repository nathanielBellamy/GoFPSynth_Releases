/*
 * params.h - Every user-facing setting, described once (refactor R6).
 *
 * One table drives the VST3 parameters and editor layout, the hardware front
 * panel (M16), the SysEx editor and MIDI-CC mapping. A feature adds its
 * settings here and nowhere else.
 *
 * Values are *indexes* 0..count-1 (numeric settings display lo + index*step).
 * That's also what a VST3 plain value is, so saved projects keep their
 * meaning as long as IDs and counts never change: IDs are append-only, and
 * test/test_params.c freezes every (key, ID, count).
 *
 * A descriptor can have several instances (one per OUT, or one per ensemble
 * step); instance i has ID `id + i`. Per-part instance i is Part i + 1 =
 * cfg.chord.parts[i] (plan/04: parts are not ports; their destinations say where
 * they play, and those aren't parameters).
 *
 * Editing one part at a time (the panel, and the VST3 editor): "edit.part" picks
 * the part; a per-part control then edits instance `edit.part`, i.e. ID
 * `d->id + edit.part` (param_edit_id). Global and per-step settings are always
 * shown. Recording (Rec / Undo / Clear) acts on the out being edited.
 */
#ifndef MR_PARAMS_H
#define MR_PARAMS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app.h"

#define PARAM_PARTS CHORD_MAX_PARTS        /* per-part instances: parts 0..15 */
#define PARAM_ID_END 734                   /* 1 + the highest ID (test_params checks) */
/* Frozen IDs for UIs/platforms that skip the key lookup (+ part for per-part IDs). */
#define PARAM_ID_BYPASS 0
#define PARAM_ID_LATCH 318
#define PARAM_ID_EDIT_PART 578
#define PARAM_ID_PART_MUTE 634
#define PARAM_ID_PART_SOLO 650
#define PARAM_ID_PART_GAIN 666

typedef enum {
    PARAM_SCOPE_GLOBAL = 0, /* one instance                    */
    PARAM_SCOPE_PART,       /* PARAM_PARTS instances           */
    PARAM_SCOPE_STEP,       /* CHORD_MAX_STEPS instances       */
} param_scope_t;

/* What a change touches, i.e. how a platform applies it live. */
typedef enum {
    PARAM_APPLY_LIVE = 0, /* a config field the engines read directly (detection, latch...) */
    PARAM_APPLY_PART,     /* one part's voicing/rhythm: re-voice that part                  */
    PARAM_APPLY_ENSEMBLE, /* the ensemble arp + step list                                   */
    PARAM_APPLY_ROUTING,  /* routing: release everything, then restart with the new config  */
    PARAM_APPLY_PLATFORM, /* not in app_config_t: the platform handles it (bypass, panic...) */
} param_apply_t;

#define PARAM_FLAG_TOGGLE    0x01u /* off/on (count 2): a checkbox / button          */
#define PARAM_FLAG_MOMENTARY 0x02u /* performance state, never saved (panic, rec, fill)  */
#define PARAM_FLAG_BYPASS    0x04u /* the host's bypass switch                        */
#define PARAM_FLAG_DEF_INST  0x08u /* default index = the instance                    */
#define PARAM_FLAG_PANEL     0x10u /* panel state (which out is shown): saved, not automatable */
#define PARAM_FLAG_NOTE      0x20u /* numeric, shown as a note name (C4 = 60)          */
#define PARAM_FLAG_SIGNED    0x40u /* underlying config field is int8_t                */
#define PARAM_FLAG_COND      0x80u /* trig condition: k_conds[0..AB-1], then A:B pairs */

typedef struct param_desc param_desc_t;
struct param_desc {
    uint16_t id;            /* first instance's ID; stable forever             */
    uint16_t offset;        /* offsetof the field in its base struct           */
    uint8_t scope;          /* param_scope_t                                   */
    uint8_t apply;          /* param_apply_t                                   */
    uint8_t flags;          /* PARAM_FLAG_*                                    */
    uint8_t count;          /* values: index 0..count-1                        */
    int8_t lo, step;        /* numeric display: lo + index * step              */
    uint8_t labels;         /* list ID (params.c); 0 = numeric                 */
    uint8_t base : 4;       /* PARAM_BASE_* / PARAM_CUSTOM_* (params.c)        */
    uint8_t suffix : 3;     /* PARAM_SFX_* (params.c, numeric only)            */
    uint8_t def : 1;        /* default index (PLATFORM params; others: from the defaults) */
#ifndef MR_PARAM_NO_KEYS
    const char *key;        /* stable script name, e.g. "part.inversion"       */
#endif
#ifndef MR_PARAM_NO_LONG_NAMES
    const char *name;       /* "Inversion"                                     */
#endif
    const char *short_name; /* <= 8 chars, for the 128x64 screen               */
};

/* The table, in ID order. */
size_t param_count(void);
const param_desc_t *param_at(size_t i);

/* The descriptor that owns `id` (and which instance it is), or NULL. */
const param_desc_t *param_find(uint16_t id, uint8_t *inst);
const param_desc_t *param_by_key(const char *key);
uint8_t param_instances(const param_desc_t *d);

/* The ID a control for `d` edits while part `edit_part` (0-based) is selected:
 * per-part settings follow the selection, the others don't. */
uint16_t param_edit_id(const param_desc_t *d, uint8_t edit_part);

/* Read / write a value (index) in a config. Not for PLATFORM params (get: 0). */
uint8_t param_get(const param_desc_t *d, const app_config_t *cfg, uint8_t inst);
void param_set(const param_desc_t *d, app_config_t *cfg, uint8_t inst, uint8_t index);

/* The default index (from the default config, or `def` for PLATFORM params). */
uint8_t param_default(const param_desc_t *d, uint8_t inst);

/* The config the defaults come from: chord_default_config + chords on. */
void param_default_config(app_config_t *cfg);

/* Text for a value ("1/16", "+7 st", "50%") / for an instance ("Part 2 inversion").
 * Always NUL-terminated; returns the length. */
size_t param_format(const param_desc_t *d, uint8_t index, char *buf, size_t cap);
size_t param_title(const param_desc_t *d, uint8_t inst, char *buf, size_t cap);

/*
 * Change a setting on a running app, the way the hardware panel (and CC
 * mapping) will: parts re-voice, the ensemble updates, live fields switch,
 * routing changes release notes first (app_apply_settings). Returns false for
 * an unknown ID or a PLATFORM param (the caller handles those).
 */
bool app_set_param(app_t *app, uint16_t id, uint8_t index);
uint8_t app_get_param(const app_t *app, uint16_t id);

#ifndef MR_NO_PART_PATTERNS
/*
 * Step fields (M13f): what a knob edits on one selected pattern step (the panel, the VST3
 * step strip). Like parameters, values are indexes 0..count-1 with their own text, but
 * they live in the pattern (R9), not the config. Editing any field of an empty step
 * makes it a trig; Note n = 0 removes that note.
 */
typedef enum {
    STEP_F_TRIG = 0, /* Off / On (off clears the step)                         */
    STEP_F_ACCENT,   /* 1..127: scales the note velocity, 100 = as played      */
    STEP_F_LENGTH,   /* Part (its Gate %) / 1/4 .. 16 steps, by quarter steps   */
    STEP_F_MICRO,    /* -64..+63 /128 of a step, shown as % of a step           */
    STEP_F_COND,     /* trig condition (the part's list)                        */
    STEP_F_TIE,      /* Off / On: legato into the next trig                     */
    STEP_F_NOTE1,    /* sequence notes: - / C-1 .. G9                            */
    STEP_F_NOTE2,
    STEP_F_NOTE3,
    STEP_F_NOTE4,
    STEP_NUM_FIELDS
} step_field_t;

const char *step_field_name(uint8_t f);      /* "Accent" (<= 8 chars) */
uint8_t step_field_count(uint8_t f);
size_t step_field_format(uint8_t f, uint8_t index, char *buf, size_t cap);
/* A step's value as an index; `rate` = the part's step length in ticks (for Length). */
uint8_t step_field_get(const chord_pat_step_t *s, uint8_t f, uint32_t rate);
void step_field_set(chord_pat_step_t *s, uint8_t f, uint8_t index, uint32_t rate);

/* The same on a running app's pattern of OUT port `port` (re-schedules, bumps the
 * pattern revision; a first note also gives the pattern its reference). */
uint8_t app_step_field(const app_t *app, uint8_t port, uint8_t step, uint8_t f);
void app_set_step_field(app_t *app, uint8_t port, uint8_t step, uint8_t f, uint8_t index);
#endif /* MR_NO_PART_PATTERNS */

#endif /* MR_PARAMS_H */
