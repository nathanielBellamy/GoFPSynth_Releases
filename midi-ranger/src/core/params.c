#include "params.h"

#include "strbuf.h"

#include <string.h>

enum {
    PARAM_BASE_NONE = 0,
    PARAM_BASE_CHORD,
    PARAM_BASE_PART,
    PARAM_BASE_ENS,
    PARAM_BASE_STEP,
    PARAM_BASE_APP,
    PARAM_CUSTOM_CHORDS,
    PARAM_CUSTOM_ROLE,
    PARAM_CUSTOM_BALANCE,
    PARAM_CUSTOM_FOLLOW,
    PARAM_CUSTOM_NEIGHBOR,
#ifndef MR_PARAMS_PANEL_ONLY
    PARAM_CUSTOM_STEP_PART,
#endif
};

enum { SFX_NONE = 0, SFX_MS, SFX_PCT, SFX_OCT, SFX_ST, SFX_X };
static const char k_suffixes[] = "\0" " ms\0" "%\0" " oct\0" " st\0" "x";

static const char *param_nth_str(const char *pool, uint8_t idx)
{
    while (idx) {
        if (!*pool++) idx--;
    }
    return pool;
}

/* ---- value names (saved projects store indexes into these: append only) ----
 * Packed as NUL-separated pools to avoid pointer arrays in flash; every entry
 * ends with "\0" followed by a new string literal so digits never form octal escapes. */

static const char k_toggle[] = "Off\0" "On";
static const char k_inversions[] = "Root position\0" "1st inversion\0" "2nd inversion\0" "3rd inversion";
static const char k_rhythms[] =
    "Hold\0" "Arp up\0" "Arp down\0" "Arp up-down\0" "Chord\0" "Ensemble\0" "Echo\0" "Arp as played\0"
    "Arp random\0" "Sequence";
static const char k_harmony_modes[] = "Retrigger\0" "Leapfrog";
static const char k_rates[] =
    "16 bars\0" "8 bars\0" "4 bars\0" "2 bars\0" "1 bar\0" "1/2\0"
    "1/4.\0" "1/4\0" "1/4T\0" "1/8.\0" "1/8\0" "1/8T\0"
    "1/16.\0" "1/16\0" "1/16T\0" "1/32\0" "1/32T";
static const char k_delays[] =
    "1/16\0" "1/8T\0" "1/8\0" "1/8.\0" "1/4\0" "1/4.\0" "1/2\0" "1/2.\0" "1 bar\0" "2 bars";
static const char k_ens_patterns[] = "Up\0" "Down\0" "Up-down\0" "Random";
static const char k_deals[] = "Round-robin\0" "Ping-pong\0" "Random\0" "By part\0" "Steps";
/* Step list: who plays (0 = rest, 1-16 = Part n = part n - 1, 17 = every member) and which tone. */
#define STEP_PART_ALL (PARAM_PARTS + 1)
#ifndef MR_PARAMS_PANEL_ONLY
static const char k_step_tones[] =
    "R\0" "3\0" "5\0" "7\0" "R \xE2\x86\x91\0" "3 \xE2\x86\x91\0" "5 \xE2\x86\x91\0" "7 \xE2\x86\x91"; /* ↑: octave up */
static const char k_scene_sides[] = "A\0" "B";
#endif
static const char k_modes[] = "Casio\0" "Fingered\0" "Diatonic\0" "Memory";
static const char k_keys[] = "C\0" "C#\0" "D\0" "Eb\0" "E\0" "F\0" "F#\0" "G\0" "Ab\0" "A\0" "Bb\0" "B";
static const char k_scale_names[] = "Major\0" "Minor\0" "Dorian\0" "Mixolydian\0" "Harmonic minor";
static const char k_vel_curves[] = "As played\0" "Soft\0" "Hard\0" "Fixed 64\0" "Fixed 96\0" "Fixed 127";
static const char k_strum_dirs[] = "Up\0" "Down\0" "Alternate";
static const char k_reaches[] = "Off\0" "Inversion";
static const char k_inv_follows[] = "Shift\0" "Off\0" "Bass";
/* Trig conditions (M14): named conditions in CHORD_COND_* order; A:B pairs (CHORD_COND_AB+)
 * are formatted algorithmically in format_cond() to save flash. */
static const char k_conds[] =
    "Always\0" "1st\0" "Not 1st\0" "Fill\0" "Not fill\0" "Pre\0" "Not pre\0" "Nei\0" "Not nei";
static const char k_drifts[] = "Slow\0" "Medium\0" "Fast";
#ifndef MR_NO_PART_PATTERNS
static const char k_clocks[] = "Rate\0" "Pattern";
static const char k_seq_modes[] = "Off\0" "Chromatic\0" "In key\0" "Chord";
static const char k_seq_gates[] = "Free\0" "Held";
#endif
#ifndef MR_NO_RECORDING
static const char k_rec_sources[] = "Keys\0" "Above split\0" "Part output";
static const char k_rec_lengths[] = "Fixed\0" "Auto";
#endif
static const char k_pat_resets[] = "Off\0" "1 bar\0" "2 bars\0" "4 bars\0" "8 bars\0" "16 bars";

/* "Plays": which chord tones, as named roles, or the chord rebuilt as another one on its
 * root (chord_part_t.color: the harmony's third and 7th carry over, see chord.h). */
static const char k_roles[] =
    "Full chord\0" "Bass (root)\0" "Upper (no root)\0" "Shell (R 3 7)\0"
    "Guide tones (3 7)\0" "Power (R 5)\0"
    "6th\0" "Sus2\0" "Sus4\0" "7sus4\0" "Add9\0" "6/9\0" "7th\0"
    "9th (no root)\0" "11th\0" "13th\0" "Maj7#11\0" "Altered\0"
    "Quartal\0" "Dim7\0" "Aug\0" "Off";
static const uint8_t k_role_tones[] = {
    CHORD_TONES_ALL,
    CHORD_TONE_ROOT,
    CHORD_TONES_ALL & ~CHORD_TONE_ROOT,
    CHORD_TONE_ROOT | CHORD_TONE_THIRD | CHORD_TONE_SEVENTH,
    CHORD_TONE_THIRD | CHORD_TONE_SEVENTH,
    CHORD_TONE_ROOT | CHORD_TONE_FIFTH,
    0,
};
#define NUM_TONE_ROLES 6 /* then the colors (full chord), then Off */
#define NUM_ROLES ((uint8_t)(NUM_TONE_ROLES + (CHORD_NUM_COLORS - 1) + 1))

/* "Balance": velocity offsets of the bass / inner / top voices, as presets. */
static const char k_balances[] =
    "Even\0" "Top +10\0" "Bass +10\0" "Inner -10\0"
    "Top +10 inner -10\0" "Bass & top +10\0" "Top -10";
static const int8_t k_balance_vel[][3] = {{0, 0, 0},  {0, 0, 10},  {10, 0, 0}, {0, -10, 0},
                                          {0, -10, 10}, {10, 0, 10}, {0, 0, -10}};
#define NUM_BALANCES ((uint8_t)(sizeof k_balance_vel / sizeof k_balance_vel[0]))

enum {
    LBL_NONE = 0,
    LBL_PARTS,
    LBL_CONDS,
#ifndef MR_PARAMS_PANEL_ONLY
    LBL_STEP_PARTS,
    LBL_SCENE_SLOTS,
#endif
    LBL_FIRST_POOL,
    LBL_TOGGLE = LBL_FIRST_POOL,
    LBL_INVERSIONS,
    LBL_RHYTHMS,
    LBL_HARMONY_MODES,
    LBL_RATES,
    LBL_DELAYS,
    LBL_ENS_PATTERNS,
    LBL_DEALS,
#ifndef MR_PARAMS_PANEL_ONLY
    LBL_STEP_TONES,
    LBL_SCENE_SIDES,
#endif
    LBL_MODES,
    LBL_KEYS,
    LBL_SCALES,
    LBL_VEL_CURVES,
    LBL_STRUM_DIRS,
    LBL_REACHES,
    LBL_INV_FOLLOWS,
    LBL_LOCKS,
    LBL_DRIFTS,
#ifndef MR_NO_PART_PATTERNS
    LBL_CLOCKS,
    LBL_SEQ_MODES,
    LBL_SEQ_GATES,
#endif
#ifndef MR_NO_RECORDING
    LBL_REC_SOURCES,
    LBL_REC_LENGTHS,
#endif
    LBL_PAT_RESETS,
    LBL_ROLES,
    LBL_BALANCES,
};

static const char *const k_label_pools[] = {
    [LBL_TOGGLE - LBL_FIRST_POOL] = k_toggle,
    [LBL_INVERSIONS - LBL_FIRST_POOL] = k_inversions,
    [LBL_RHYTHMS - LBL_FIRST_POOL] = k_rhythms,
    [LBL_HARMONY_MODES - LBL_FIRST_POOL] = k_harmony_modes,
    [LBL_RATES - LBL_FIRST_POOL] = k_rates,
    [LBL_DELAYS - LBL_FIRST_POOL] = k_delays,
    [LBL_ENS_PATTERNS - LBL_FIRST_POOL] = k_ens_patterns,
    [LBL_DEALS - LBL_FIRST_POOL] = k_deals,
#ifndef MR_PARAMS_PANEL_ONLY
    [LBL_STEP_TONES - LBL_FIRST_POOL] = k_step_tones,
    [LBL_SCENE_SIDES - LBL_FIRST_POOL] = k_scene_sides,
#endif
    [LBL_MODES - LBL_FIRST_POOL] = k_modes,
    [LBL_KEYS - LBL_FIRST_POOL] = k_keys,
    [LBL_SCALES - LBL_FIRST_POOL] = k_scale_names,
    [LBL_VEL_CURVES - LBL_FIRST_POOL] = k_vel_curves,
    [LBL_STRUM_DIRS - LBL_FIRST_POOL] = k_strum_dirs,
    [LBL_REACHES - LBL_FIRST_POOL] = k_reaches,
    [LBL_INV_FOLLOWS - LBL_FIRST_POOL] = k_inv_follows,
    [LBL_LOCKS - LBL_FIRST_POOL] = k_pat_resets, /* first 5 entries match: Off..8 bars */
    [LBL_DRIFTS - LBL_FIRST_POOL] = k_drifts,
#ifndef MR_NO_PART_PATTERNS
    [LBL_CLOCKS - LBL_FIRST_POOL] = k_clocks,
    [LBL_SEQ_MODES - LBL_FIRST_POOL] = k_seq_modes,
    [LBL_SEQ_GATES - LBL_FIRST_POOL] = k_seq_gates,
#endif
#ifndef MR_NO_RECORDING
    [LBL_REC_SOURCES - LBL_FIRST_POOL] = k_rec_sources,
    [LBL_REC_LENGTHS - LBL_FIRST_POOL] = k_rec_lengths,
#endif
    [LBL_PAT_RESETS - LBL_FIRST_POOL] = k_pat_resets,
    [LBL_ROLES - LBL_FIRST_POOL] = k_roles,
    [LBL_BALANCES - LBL_FIRST_POOL] = k_balances,
};

/* ---- custom mappings ----------------------------------------------------- */

static chord_part_t *part_of(app_config_t *c, uint8_t inst) { return &c->chord.parts[inst]; }
static const chord_part_t *cpart_of(const app_config_t *c, uint8_t inst) { return &c->chord.parts[inst]; }

static uint8_t get_role(const app_config_t *c, uint8_t inst)
{
    const chord_part_t *p = cpart_of(c, inst);
    uint8_t tones = p->tones & CHORD_TONES_ALL;
    if (tones == 0) return NUM_ROLES - 1; /* Off */
    if (p->color != CHORD_COLOR_AS_PLAYED && p->color < CHORD_NUM_COLORS) {
        return (uint8_t)(NUM_TONE_ROLES + p->color - 1);
    }
    for (uint8_t i = 0; i < NUM_TONE_ROLES; i++) {
        if (k_role_tones[i] == tones) return i;
    }
    return 0; /* a mask with no name (e.g. set by SysEx): shown as the full chord */
}
static void set_role(app_config_t *c, uint8_t inst, uint8_t index)
{
    chord_part_t *p = part_of(c, inst);
    if (index >= NUM_ROLES) index = 0;
    p->color = CHORD_COLOR_AS_PLAYED;
    if (index == NUM_ROLES - 1) {
        p->tones = 0; /* Off */
    } else if (index >= NUM_TONE_ROLES) {
        p->tones = CHORD_TONES_ALL;
        p->color = (uint8_t)(index - NUM_TONE_ROLES + 1);
    } else {
        p->tones = k_role_tones[index];
    }
}

static uint8_t get_balance(const app_config_t *c, uint8_t inst)
{
    const chord_part_t *p = cpart_of(c, inst);
    for (uint8_t i = 0; i < NUM_BALANCES; i++) {
        if (k_balance_vel[i][0] == p->vel_bass && k_balance_vel[i][1] == p->vel_inner &&
            k_balance_vel[i][2] == p->vel_top) {
            return i;
        }
    }
    return 0;
}
static void set_balance(app_config_t *c, uint8_t inst, uint8_t index)
{
    chord_part_t *p = part_of(c, inst);
    const int8_t *b = k_balance_vel[index < NUM_BALANCES ? index : 0];
    p->vel_bass = b[0];
    p->vel_inner = b[1];
    p->vel_top = b[2];
}

/* ---- the table ------------------------------------------------------------- */

#define OFF_C(f) .base = PARAM_BASE_CHORD, .offset = (uint16_t)offsetof(chord_config_t, f)
#define OFF_P(f) .base = PARAM_BASE_PART, .offset = (uint16_t)offsetof(chord_part_t, f)
#define OFF_E(f) .base = PARAM_BASE_ENS, .offset = (uint16_t)offsetof(chord_ensemble_t, f)
#define OFF_S(f) .base = PARAM_BASE_STEP, .offset = (uint16_t)offsetof(chord_step_t, f)
#define OFF_A(f) .base = PARAM_BASE_APP, .offset = (uint16_t)offsetof(app_config_t, f)
#define CUSTOM(c) .base = (c), .offset = 0
#define NOWHERE   .base = PARAM_BASE_NONE, .offset = 0

/* Shorthands. LIST: a named list. NUM: lo..hi by step. */
#define LIST(lbl, n) .count = (n), .lo = 0, .step = 1, .suffix = SFX_NONE, .labels = (lbl)
#define NUM(lo_, hi_, step_, sfx) .count = (uint8_t)(((hi_) - (lo_)) / (step_) + 1), .lo = (lo_), .step = (step_), .suffix = (sfx), .labels = LBL_NONE
#define TOGGLE .count = 2, .lo = 0, .step = 1, .suffix = SFX_NONE, .labels = LBL_TOGGLE
#define COND_LIST .count = CHORD_NUM_CONDS, .lo = 0, .step = 1, .suffix = SFX_NONE, .labels = LBL_CONDS

enum { G = PARAM_SCOPE_GLOBAL, O = PARAM_SCOPE_PART, S = PARAM_SCOPE_STEP };
enum {
    LIVE = PARAM_APPLY_LIVE,
    PART = PARAM_APPLY_PART,
    ENS = PARAM_APPLY_ENSEMBLE,
    ROUTE = PARAM_APPLY_ROUTING,
    PLAT = PARAM_APPLY_PLATFORM
};

/* Rows a build may leave out (the FM-1, stage.sh: flash). IDs stay as they are; lookups scan by
 * ID and key. PANEL_ONLY drops the plug-in's own controls (panic, fill, the ensemble step list,
 * the record buttons); NO_RECORDING the recorder's settings (nothing there arms it). */
#ifdef MR_PARAMS_PANEL_ONLY
#define PLUGIN_ROW(...)
#else
#define PLUGIN_ROW(...) __VA_ARGS__,
#endif
#ifdef MR_NO_RECORDING
#define REC_ROW(...)
#else
#define REC_ROW(...) __VA_ARGS__,
#endif
#ifdef MR_NO_PART_PATTERNS
#define PAT_ROW(...)
#else
#define PAT_ROW(...) __VA_ARGS__,
#endif

/* Long names and keys are omitted from param_desc_t when MR_PARAM_NO_LONG_NAMES / MR_PARAM_NO_KEYS
 * are set (the FM-1, stage.sh: flash). */
#ifdef MR_PARAM_NO_LONG_NAMES
#define PNAME(s)
#else
#define PNAME(s) .name = (s),
#endif
#ifdef MR_PARAM_NO_KEYS
#define PKEY(s)
#else
#define PKEY(s) .key = (s),
#endif

#define PD(id_, key_, name_, short_, scope_, apply_, flags_, vals_, def_, loc_, signed_) \
    { .id = (id_), .def = (def_), loc_, .scope = (scope_), .apply = (apply_), \
      .flags = (uint8_t)((flags_) | ((signed_) ? PARAM_FLAG_SIGNED : 0u)), vals_, \
      key_ name_ .short_name = (short_) }

static const param_desc_t k_params[] = {
    /* id  key                name               short       scope apply flags                         values                       def base/offset */
    PD(0, PKEY("bypass"), PNAME("Bypass"), "Bypass", G, PLAT, PARAM_FLAG_TOGGLE | PARAM_FLAG_BYPASS, TOGGLE, 0, NOWHERE, false),
    PD(1, PKEY("chords"), PNAME("Chords"), "Chords", G, ROUTE, PARAM_FLAG_TOGGLE, TOGGLE, 0, CUSTOM(PARAM_CUSTOM_CHORDS), false),
    PD(2, PKEY("settle"), PNAME("Settle"), "Settle", G, LIVE, 0, NUM(0, 100, 1, SFX_MS), 0, OFF_C(settle_ms), false),
    PLUGIN_ROW(PD(3, PKEY("panic"), PNAME("Panic"), "Panic", G, PLAT, PARAM_FLAG_TOGGLE | PARAM_FLAG_MOMENTARY, TOGGLE, 0, NOWHERE, false))
    PD(4, PKEY("part.plays"), PNAME("Plays"), "Plays", O, PART, 0, LIST(LBL_ROLES, NUM_ROLES), 0, CUSTOM(PARAM_CUSTOM_ROLE), false),
    PD(20, PKEY("part.inversion"), PNAME("Inversion"), "Invert", O, PART, 0, LIST(LBL_INVERSIONS, 4), 0, OFF_P(inversion), false),
    PD(36, PKEY("part.octave"), PNAME("Octave"), "Octave", O, PART, 0, NUM(-3, 3, 1, SFX_NONE), 0, OFF_P(octave), true),
    PD(52, PKEY("part.voices"), PNAME("Voices"), "Voices", O, PART, 0, NUM(1, CHORD_MAX_VOICES, 1, SFX_NONE), 0, OFF_P(max_voices), false),
    PD(68, PKEY("part.rhythm"), PNAME("Rhythm"), "Rhythm", O, PART, 0, LIST(LBL_RHYTHMS, CHORD_NUM_RHYTHMS), 0, OFF_P(rhythm), false),
    PD(84, PKEY("part.rate"), PNAME("Rate"), "Rate", O, PART, 0, LIST(LBL_RATES, CHORD_NUM_RATES), 0, OFF_P(rate), false),
    PD(100, PKEY("part.gate"), PNAME("Gate"), "Gate", O, PART, 0, NUM(5, 100, 5, SFX_PCT), 0, OFF_P(gate), false),
    PD(116, PKEY("part.span"), PNAME("Span"), "Span", O, PART, 0, NUM(1, CHORD_MAX_SPAN, 1, SFX_OCT), 0, OFF_P(span), false),
    PD(132, PKEY("part.strum"), PNAME("Strum"), "Strum", O, PART, 0, NUM(0, 100, 5, SFX_MS), 0, OFF_P(strum_ms), false),
    PD(148, PKEY("ens.pattern"), PNAME("Ensemble pattern"), "Pattern", G, ENS, 0, LIST(LBL_ENS_PATTERNS, CHORD_NUM_ENS_PATTERNS), 0, OFF_E(pattern), false),
    PD(149, PKEY("ens.deal"), PNAME("Ensemble deal"), "Deal", G, ENS, 0, LIST(LBL_DEALS, CHORD_NUM_DEALS), 0, OFF_E(deal), false),
    PD(150, PKEY("ens.rate"), PNAME("Ensemble rate"), "Rate", G, ENS, 0, LIST(LBL_RATES, CHORD_NUM_RATES), 0, OFF_E(rate), false),
    PD(151, PKEY("ens.gate"), PNAME("Ensemble gate"), "Gate", G, ENS, 0, NUM(5, 100, 5, SFX_PCT), 0, OFF_E(gate), false),
    PD(152, PKEY("ens.span"), PNAME("Ensemble span"), "Span", G, ENS, 0, NUM(1, CHORD_MAX_SPAN, 1, SFX_OCT), 0, OFF_E(span), false),
    PD(153, PKEY("ens.density"), PNAME("Ensemble density"), "Density", G, ENS, 0, NUM(1, PARAM_PARTS, 1, SFX_NONE), 0, OFF_E(density), false),
    PD(154, PKEY("part.follow"), PNAME("Follows"), "Follows", O, PART, 0, LIST(LBL_PARTS, PARAM_PARTS), 0, CUSTOM(PARAM_CUSTOM_FOLLOW), false),
    PD(170, PKEY("part.delay"), PNAME("Echo delay"), "Delay", O, PART, 0, LIST(LBL_DELAYS, CHORD_NUM_DELAYS), 0, OFF_P(delay), false),
    PD(186, PKEY("part.shift"), PNAME("Echo shift"), "Shift", O, PART, 0, NUM(-12, 12, 1, SFX_ST), 0, OFF_P(transpose), true),
    PD(202, PKEY("part.level"), PNAME("Echo level"), "Level", O, PART, 0, NUM(10, 100, 5, SFX_PCT), 0, OFF_P(level), false),
    PD(218, PKEY("steps.length"), PNAME("Steps length"), "Length", G, ENS, 0, NUM(1, CHORD_MAX_STEPS, 1, SFX_NONE), 0, OFF_E(length), false),
    PLUGIN_ROW(PD(219, PKEY("step.part"), PNAME("Part"), "Part", S, ENS, 0, LIST(LBL_STEP_PARTS, PARAM_PARTS + 2), 0, CUSTOM(PARAM_CUSTOM_STEP_PART), false))
    PLUGIN_ROW(PD(227, PKEY("step.tone"), PNAME("Tone"), "Tone", S, ENS, 0, LIST(LBL_STEP_TONES, 8), 0, OFF_S(tone), false))
    PD(235, PKEY("detect.mode"), PNAME("Chord mode"), "Mode", G, LIVE, 0, LIST(LBL_MODES, CHORD_NUM_MODES), 0, OFF_C(mode), false),
    PD(236, PKEY("detect.key"), PNAME("Key"), "Key", G, LIVE, 0, LIST(LBL_KEYS, 12), 0, OFF_C(key), false),
    PD(237, PKEY("detect.scale"), PNAME("Scale"), "Scale", G, LIVE, 0, LIST(LBL_SCALES, CHORD_NUM_SCALES), 0, OFF_C(scale), false),
    PD(238, PKEY("part.velocity"), PNAME("Velocity"), "Velocity", O, PART, 0, LIST(LBL_VEL_CURVES, CHORD_NUM_VEL_CURVES), 0, OFF_P(vel_curve), false),
    PD(254, PKEY("part.humanize"), PNAME("Humanize"), "Humanize", O, PART, 0, NUM(0, 100, 10, SFX_PCT), 0, OFF_P(humanize), false),
    PD(270, PKEY("part.swing"), PNAME("Swing"), "Swing", O, PART, 0, NUM(50, 75, 5, SFX_PCT), 0, OFF_P(swing), false),
    PD(286, PKEY("part.strum_dir"), PNAME("Strum direction"), "StrumDir", O, PART, 0, LIST(LBL_STRUM_DIRS, CHORD_NUM_STRUM_DIRS), 0, OFF_P(strum_dir), false),
    PD(302, PKEY("part.balance"), PNAME("Balance"), "Balance", O, PART, 0, LIST(LBL_BALANCES, NUM_BALANCES), 0, CUSTOM(PARAM_CUSTOM_BALANCE), false),
    PD(318, PKEY("latch"), PNAME("Hold"), "Hold", G, LIVE, PARAM_FLAG_TOGGLE, TOGGLE, 0, OFF_C(latch), false),
    PD(319, PKEY("ens.swing"), PNAME("Ensemble swing"), "Swing", G, ENS, 0, NUM(50, 75, 5, SFX_PCT), 0, OFF_E(swing), false),
    PD(320, PKEY("detect.reach"), PNAME("Reach"), "Reach", G, LIVE, 0, LIST(LBL_REACHES, CHORD_NUM_REACHES), 0, OFF_C(reach), false),
    PD(321, PKEY("part.reach"), PNAME("Reach"), "Reach", O, PART, 0, LIST(LBL_INV_FOLLOWS, CHORD_NUM_INV_FOLLOWS), 0, OFF_P(inv_follow), false),
    /* Chance (M14) */
    PD(337, PKEY("part.chance"), PNAME("Chance"), "Chance", O, PART, 0, NUM(0, 100, 5, SFX_PCT), 0, OFF_P(chance), false),
    PD(353, PKEY("part.cond"), PNAME("Condition"), "Cond", O, PART, PARAM_FLAG_COND, COND_LIST, 0, OFF_P(cond), false),
    PD(369, PKEY("part.neighbor"), PNAME("Neighbour"), "Nei", O, PART, 0, LIST(LBL_PARTS, PARAM_PARTS), 0, CUSTOM(PARAM_CUSTOM_NEIGHBOR), false),
    PD(385, PKEY("part.rand_oct"), PNAME("Random octave"), "Rnd oct", O, PART, 0, NUM(0, 100, 5, SFX_PCT), 0, OFF_P(rand_oct), false),
    PD(401, PKEY("part.rand_note"), PNAME("Random note"), "Rnd note", O, PART, 0, NUM(0, 100, 5, SFX_PCT), 0, OFF_P(rand_note), false),
    PD(417, PKEY("part.ratchet"), PNAME("Ratchet"), "Ratchet", O, PART, 0, NUM(0, 100, 5, SFX_PCT), 0, OFF_P(ratchet), false),
    PD(433, PKEY("part.ratchet_max"), PNAME("Ratchet max"), "Rat max", O, PART, 0, NUM(2, 4, 1, SFX_X), 0, OFF_P(ratchet_max), false),
    PD(449, PKEY("part.lock"), PNAME("Lock"), "Lock", O, PART, 0, LIST(LBL_LOCKS, CHORD_LOCK_OPTIONS), 0, OFF_P(lock), false),
    PD(465, PKEY("part.seed"), PNAME("Seed"), "Seed", O, PART, 0, NUM(0, 99, 1, SFX_NONE), 0, OFF_P(seed), false),
    PLUGIN_ROW(PD(481, PKEY("fill"), PNAME("Fill"), "Fill", G, PLAT, PARAM_FLAG_TOGGLE | PARAM_FLAG_MOMENTARY, TOGGLE, 0, NOWHERE, false))
    /* Vintage (M15) */
    PD(482, PKEY("part.vintage"), PNAME("Vintage"), "Vintage", O, PART, 0, NUM(0, 100, 5, SFX_PCT), 0, OFF_P(vintage), false),
    PD(498, PKEY("part.drift"), PNAME("Drift speed"), "Drift", O, PART, 0, LIST(LBL_DRIFTS, CHORD_NUM_DRIFTS), 0, OFF_P(drift), false),
    PD(514, PKEY("part.bend_range"), PNAME("Bend range"), "BendRng", O, PART, 0, NUM(1, CHORD_BEND_RANGE_MAX, 1, SFX_ST), 0, OFF_P(bend_range), false),
    /* Patterns (M13) */
    PAT_ROW(PD(530, PKEY("part.clock"), PNAME("Clock"), "Clock", O, PART, 0, LIST(LBL_CLOCKS, CHORD_NUM_CLOCKS), 0, OFF_P(clock), false))
    PAT_ROW(PD(546, PKEY("part.pat_length"), PNAME("Pattern length"), "Length", O, PART, 0, NUM(1, CHORD_PAT_MAX_STEPS, 1, SFX_NONE), 0, OFF_P(pat_length), false))
    REC_ROW(PD(562, PKEY("part.quantize"), PNAME("Rec quantize"), "Quantize", O, PART, 0, NUM(0, 100, 10, SFX_PCT), 0, OFF_P(quantize), false))
    /* The out the panel / editor shows and Rec records (was "Rec arm" before 8 outs). */
    PD(578, PKEY("edit.part"), PNAME("Edit part"), "Part", G, PLAT, PARAM_FLAG_PANEL, LIST(LBL_PARTS, PARAM_PARTS), 0, NOWHERE, false),
    PLUGIN_ROW(PD(579, PKEY("rec"), PNAME("Record"), "Rec", G, PLAT, PARAM_FLAG_TOGGLE | PARAM_FLAG_MOMENTARY, TOGGLE, 0, NOWHERE, false))
    PLUGIN_ROW(PD(580, PKEY("rec.undo"), PNAME("Undo"), "Undo", G, PLAT, PARAM_FLAG_TOGGLE | PARAM_FLAG_MOMENTARY, TOGGLE, 0, NOWHERE, false))
    PLUGIN_ROW(PD(581, PKEY("rec.clear"), PNAME("Clear"), "Clear", G, PLAT, PARAM_FLAG_TOGGLE | PARAM_FLAG_MOMENTARY, TOGGLE, 0, NOWHERE, false))
    PAT_ROW(PD(582, PKEY("part.seq_mode"), PNAME("Transpose"), "Transpos", O, PART, 0, LIST(LBL_SEQ_MODES, CHORD_NUM_SEQ_MODES), 0, OFF_P(seq_mode), false))
    PAT_ROW(PD(598, PKEY("part.seq_gate"), PNAME("Seq gating"), "Gating", O, PART, 0, LIST(LBL_SEQ_GATES, CHORD_NUM_SEQ_GATES), 0, OFF_P(seq_gate), false))
    /* M13d: every pattern restarts from step 1 every N bars */
    PAT_ROW(PD(614, PKEY("pat.reset"), PNAME("Pattern reset"), "PatReset", G, LIVE, 0, LIST(LBL_PAT_RESETS, CHORD_NUM_PAT_RESETS), 0, OFF_C(pat_reset), false))
    /* M13e: recording */
    REC_ROW(PD(615, PKEY("rec.source"), PNAME("Rec source"), "Source", G, LIVE, 0, LIST(LBL_REC_SOURCES, APP_REC_NUM_SOURCES), 0, OFF_A(rec_source), false))
    REC_ROW(PD(616, PKEY("rec.split"), PNAME("Split"), "Split", G, LIVE, PARAM_FLAG_NOTE, NUM(0, 127, 1, SFX_NONE), 0, OFF_A(rec_split), false))
    REC_ROW(PD(617, PKEY("rec.auto"), PNAME("Rec length"), "RecLen", G, LIVE, 0, LIST(LBL_REC_LENGTHS, 2), 0, OFF_A(rec_auto), false))
    PAT_ROW(PD(618, PKEY("part.seq_shift"), PNAME("Seq shift"), "SeqShift", O, PART, 0, NUM(-24, 24, 1, SFX_NONE), 0, OFF_P(seq_shift), true))
    /* Mix: the part mixer (app.c, output only: the engine plays on, so it's LIVE) */
    PD(634, PKEY("part.mute"), PNAME("Mute"), "Mute", O, LIVE, PARAM_FLAG_TOGGLE, TOGGLE, 0, OFF_P(mute), false),
    PD(650, PKEY("part.solo"), PNAME("Solo"), "Solo", O, LIVE, PARAM_FLAG_TOGGLE, TOGGLE, 0, OFF_P(solo), false),
    PD(666, PKEY("part.gain"), PNAME("Gain"), "Gain", O, LIVE, 0, NUM(0, 150, 5, SFX_PCT), 0, OFF_P(gain), false),
    /* Nudge: the part's notes go out up to 50 ms late (a flam across synths; chord.c out_note) */
    PD(682, PKEY("part.nudge"), PNAME("Nudge"), "Nudge", O, LIVE, 0, NUM(0, CHORD_NUDGE_MAX_MS, 1, SFX_MS), 0, OFF_P(nudge_ms), false),
    /* Multi-note arp (Harmony): concurrent voices per arp step, and Retrigger vs Tie/Leapfrog */
    PD(698, PKEY("part.harmony"), PNAME("Harmony"), "Harmony", O, PART, 0, NUM(1, CHORD_MAX_VOICES, 1, SFX_NONE), 0, OFF_P(harmony), false),
    PD(714, PKEY("part.harmony_mode"), PNAME("Harmony mode"), "HarmMode", O, PART, 0, LIST(LBL_HARMONY_MODES, CHORD_NUM_HARMONY_MODES), 0, OFF_P(harmony_mode), false),
    /* Scenes (16 slots + A/B crossfader; not on FM-1) */
    PLUGIN_ROW(PD(730, PKEY("scene.xfade"), PNAME("Scene crossfade"), "XFade", G, PLAT, 0, NUM(0, 100, 1, SFX_PCT), 0, NOWHERE, false))
    PLUGIN_ROW(PD(731, PKEY("scene.a"), PNAME("Scene A"), "Scene A", G, PLAT, 0, LIST(LBL_SCENE_SLOTS, 16), 0, NOWHERE, false))
    PLUGIN_ROW(PD(732, PKEY("scene.b"), PNAME("Scene B"), "Scene B", G, PLAT, 0, LIST(LBL_SCENE_SLOTS, 16), 1, NOWHERE, false))
    PLUGIN_ROW(PD(733, PKEY("scene.edit"), PNAME("Scene edit"), "Edit", G, PLAT, PARAM_FLAG_PANEL, LIST(LBL_SCENE_SIDES, 2), 0, NOWHERE, false))
};
#define NUM_PARAMS (sizeof k_params / sizeof k_params[0])

/* ---- lookup ------------------------------------------------------------- */

size_t param_count(void) { return NUM_PARAMS; }

const param_desc_t *param_at(size_t i) { return i < NUM_PARAMS ? &k_params[i] : NULL; }

uint8_t param_instances(const param_desc_t *d)
{
    return d->scope == PARAM_SCOPE_PART ? PARAM_PARTS : d->scope == PARAM_SCOPE_STEP ? CHORD_MAX_STEPS : 1;
}

uint16_t param_edit_id(const param_desc_t *d, uint8_t edit_part)
{
    if (d->scope != PARAM_SCOPE_PART) return d->id;
    return (uint16_t)(d->id + (edit_part < PARAM_PARTS ? edit_part : 0));
}

const param_desc_t *param_find(uint16_t id, uint8_t *inst)
{
    for (size_t i = 0; i < NUM_PARAMS; i++) {
        const param_desc_t *d = &k_params[i];
        if (id >= d->id && id < d->id + param_instances(d)) {
            if (inst) *inst = (uint8_t)(id - d->id);
            return d;
        }
    }
    return NULL;
}

const param_desc_t *param_by_key(const char *key)
{
#ifdef MR_PARAM_NO_KEYS
    (void)key;
    return NULL;
#else
    if (!key) return NULL;
    for (size_t i = 0; i < NUM_PARAMS; i++) {
        if (k_params[i].key && strcmp(k_params[i].key, key) == 0) return &k_params[i];
    }
    return NULL;
#endif
}

/* ---- values ------------------------------------------------------------- */

static uint8_t *field(const param_desc_t *d, app_config_t *c, uint8_t inst)
{
    uint8_t *base;
    switch (d->base) {
    case PARAM_BASE_CHORD: base = (uint8_t *)&c->chord; break;
    case PARAM_BASE_PART: base = (uint8_t *)part_of(c, inst); break;
    case PARAM_BASE_ENS: base = (uint8_t *)&c->chord.ensemble; break;
    case PARAM_BASE_STEP: base = (uint8_t *)&c->chord.ensemble.steps[inst]; break;
    case PARAM_BASE_APP: base = (uint8_t *)c; break;
    default: return NULL;
    }
    return base + d->offset;
}

uint8_t param_get(const param_desc_t *d, const app_config_t *cfg, uint8_t inst)
{
    if (inst >= param_instances(d)) return 0;
    switch (d->base) {
    case PARAM_CUSTOM_CHORDS: return cfg->route[0].chord_enabled ? 1u : 0u;
    case PARAM_CUSTOM_ROLE: return get_role(cfg, inst);
    case PARAM_CUSTOM_BALANCE: return get_balance(cfg, inst);
    case PARAM_CUSTOM_FOLLOW: {
        uint8_t part = cpart_of(cfg, inst)->follow;
        return part < PARAM_PARTS ? part : 0;
    }
    case PARAM_CUSTOM_NEIGHBOR: {
        uint8_t part = cpart_of(cfg, inst)->neighbor;
        return part < PARAM_PARTS ? part : 0;
    }
#ifndef MR_PARAMS_PANEL_ONLY
    case PARAM_CUSTOM_STEP_PART: {
        uint8_t part = cfg->chord.ensemble.steps[inst].port;
        return part == CHORD_STEP_ALL ? STEP_PART_ALL : part < PARAM_PARTS ? (uint8_t)(part + 1u) : 0;
    }
#endif
    default: break;
    }
    const uint8_t *f = field(d, (app_config_t *)cfg, inst); /* read only */
    if (!f) return 0;
    int v = (d->flags & PARAM_FLAG_SIGNED) ? (int)(int8_t)*f : (int)*f;
    int idx = (v - d->lo) / d->step;
    return (uint8_t)(idx < 0 ? 0 : idx >= d->count ? d->count - 1 : idx);
}

void param_set(const param_desc_t *d, app_config_t *cfg, uint8_t inst, uint8_t index)
{
    if (inst >= param_instances(d) || d->apply == PARAM_APPLY_PLATFORM) return;
    if (index >= d->count) index = (uint8_t)(d->count - 1);
    switch (d->base) {
    case PARAM_CUSTOM_CHORDS: cfg->route[0].chord_enabled = index != 0; return;
    case PARAM_CUSTOM_ROLE: set_role(cfg, inst, index); return;
    case PARAM_CUSTOM_BALANCE: set_balance(cfg, inst, index); return;
    case PARAM_CUSTOM_FOLLOW: part_of(cfg, inst)->follow = index; return;
    case PARAM_CUSTOM_NEIGHBOR: part_of(cfg, inst)->neighbor = index; return;
#ifndef MR_PARAMS_PANEL_ONLY
    case PARAM_CUSTOM_STEP_PART:
        cfg->chord.ensemble.steps[inst].port = index == 0              ? CHORD_STEP_REST
                                             : index >= STEP_PART_ALL ? CHORD_STEP_ALL
                                                                      : (uint8_t)(index - 1u);
        return;
#endif
    default: break;
    }
    uint8_t *f = field(d, cfg, inst);
    if (f) *f = (uint8_t)(d->lo + index * d->step); /* int8_t fields: two's complement */
}

void param_default_config(app_config_t *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    chord_default_config(&cfg->chord);
    cfg->route[0].chord_enabled = true;
    cfg->tempo_us_per_quarter = 500000u;
    cfg->rec_split = APP_REC_SPLIT_DEFAULT;
}

uint8_t param_default(const param_desc_t *d, uint8_t inst)
{
    if (d->flags & PARAM_FLAG_DEF_INST) return inst < d->count ? inst : 0;
    if (d->apply == PARAM_APPLY_PLATFORM) return d->def;
    app_config_t defaults; /* rebuilt per call: no shared state between plug-in instances */
    param_default_config(&defaults);
    return param_get(d, &defaults, inst);
}

static void format_cond(strbuf_t *s, uint8_t index)
{
    if (index < CHORD_COND_AB) {
        sb_str(s, param_nth_str(k_conds, index));
        return;
    }
    uint8_t idx = (uint8_t)(index - CHORD_COND_AB);
    for (uint8_t b = 2; b <= 8; b++) {
        if (idx < b) {
            sb_char(s, (char)('1' + idx));
            sb_char(s, ':');
            sb_char(s, (char)('0' + b));
            return;
        }
        idx = (uint8_t)(idx - b);
    }
}

size_t param_format(const param_desc_t *d, uint8_t index, char *buf, size_t cap)
{
    if (cap == 0) return 0;
    if (index >= d->count) index = (uint8_t)(d->count - 1);
    strbuf_t s = sb_init(buf, cap);
    if (d->flags & PARAM_FLAG_COND) {
        format_cond(&s, index);
    } else if (d->labels == LBL_PARTS) {
        sb_str(&s, "Part ");
        sb_int(&s, index + 1, false);
#ifndef MR_PARAMS_PANEL_ONLY
    } else if (d->labels == LBL_STEP_PARTS) {
        if (index == 0) {
            sb_char(&s, '-');
        } else if (index >= STEP_PART_ALL) {
            sb_str(&s, "All");
        } else {
            sb_str(&s, "Part ");
            sb_int(&s, index, false);
        }
    } else if (d->labels == LBL_SCENE_SLOTS) {
        sb_int(&s, index + 1, false);
#endif
    } else if (d->labels >= LBL_FIRST_POOL) {
        sb_str(&s, param_nth_str(k_label_pools[d->labels - LBL_FIRST_POOL], index));
    } else if (d->flags & PARAM_FLAG_NOTE) {
        int v = d->lo + index * d->step; /* C4 = 60 */
        sb_str(&s, param_nth_str(k_keys, (uint8_t)(v % 12)));
        sb_int(&s, v / 12 - 1, false);
    } else {
        int v = d->lo + index * d->step;
        /* signed ranges (octave, shift) show "+7": up and down read unambiguously */
        sb_int(&s, v, d->lo < 0);
        sb_str(&s, param_nth_str(k_suffixes, d->suffix));
    }
    return s.len;
}

size_t param_title(const param_desc_t *d, uint8_t inst, char *buf, size_t cap)
{
    if (cap == 0) return 0;
#ifdef MR_PARAM_NO_LONG_NAMES
    const char *name = d->short_name;
#else
    const char *name = d->name ? d->name : d->short_name;
#endif
    strbuf_t s = sb_init(buf, cap);
    if (d->scope == PARAM_SCOPE_PART || d->scope == PARAM_SCOPE_STEP) {
        sb_str(&s, d->scope == PARAM_SCOPE_PART ? "Part " : "Step "); /* "Part 2 inversion" */
        sb_int(&s, inst + 1, false);
        sb_char(&s, ' ');
        sb_char(&s, (char)(name[0] | 0x20));
        sb_str(&s, name + 1);
    } else {
        sb_str(&s, name);
    }
    return s.len;
}

/* ---- live changes on a running app ------------------------------------------ */

bool app_set_param(app_t *app, uint16_t id, uint8_t index)
{
    uint8_t inst = 0;
    const param_desc_t *d = param_find(id, &inst);
    if (!d || d->apply == PARAM_APPLY_PLATFORM) return false;
    switch (d->apply) {
    case PARAM_APPLY_LIVE:
        param_set(d, &app->cfg, inst, index); /* the engines read it through a pointer */
        break;
    case PARAM_APPLY_PART: {
        app_config_t next = app->cfg;
        param_set(d, &next, inst, index);
        app_set_part(app, inst, &next.chord.parts[inst]);
        break;
    }
    case PARAM_APPLY_ENSEMBLE: {
        app_config_t next = app->cfg;
        param_set(d, &next, inst, index);
        app_set_ensemble(app, &next.chord.ensemble);
        break;
    }
    default: { /* routing */
        app_config_t next = app->cfg;
        param_set(d, &next, inst, index);
        if (memcmp(&next, &app->cfg, sizeof next) != 0) app_apply_settings(app, &next);
        break;
    }
    }
    return true;
}

uint8_t app_get_param(const app_t *app, uint16_t id)
{
    uint8_t inst = 0;
    const param_desc_t *d = param_find(id, &inst);
    return d ? param_get(d, &app->cfg, inst) : 0;
}

/* ---- step fields (M13f) ------------------------------------------------------ */
#ifndef MR_NO_PART_PATTERNS

#define STEP_LEN_MAX 64 /* quarter steps: 16 steps */

static const char k_step_fields[] =
    "Trig\0" "Accent\0" "Length\0" "Micro\0" "Cond\0" "Tie\0" "Note 1\0" "Note 2\0" "Note 3\0" "Note 4";

const char *step_field_name(uint8_t f) { return f < STEP_NUM_FIELDS ? param_nth_str(k_step_fields, f) : ""; }

uint8_t step_field_count(uint8_t f)
{
    switch (f) {
    case STEP_F_ACCENT: return 127;
    case STEP_F_LENGTH: return STEP_LEN_MAX + 1;
    case STEP_F_MICRO: return CHORD_PAT_MICRO_MAX - CHORD_PAT_MICRO_MIN + 1;
    case STEP_F_COND: return CHORD_NUM_CONDS;
    case STEP_F_NOTE1: case STEP_F_NOTE2: case STEP_F_NOTE3: case STEP_F_NOTE4: return MIDI_NOTE_COUNT + 1;
    default: return 2; /* trig, tie */
    }
}

size_t step_field_format(uint8_t f, uint8_t index, char *buf, size_t cap)
{
    if (cap == 0) return 0;
    uint8_t count = step_field_count(f);
    if (index >= count) index = (uint8_t)(count - 1u);
    strbuf_t s = sb_init(buf, cap);
    switch (f) {
    case STEP_F_ACCENT: sb_int(&s, index + 1, false); break;
    case STEP_F_LENGTH:
        if (index == 0) {
            sb_str(&s, "Gate %");
        } else {
            static const char k_quarters[] = "\0" ".25\0" ".5\0" ".75";
            sb_int(&s, index / 4, false);
            sb_str(&s, param_nth_str(k_quarters, (uint8_t)(index % 4)));
            sb_str(&s, " st");
        }
        break;
    case STEP_F_MICRO:
        sb_int(&s, (CHORD_PAT_MICRO_MIN + index) * 100 / 128, true);
        sb_char(&s, '%');
        break;
    case STEP_F_COND: format_cond(&s, index); break;
    case STEP_F_NOTE1: case STEP_F_NOTE2: case STEP_F_NOTE3: case STEP_F_NOTE4:
        if (index == 0) {
            sb_char(&s, '-');
        } else {
            sb_str(&s, param_nth_str(k_keys, (uint8_t)((index - 1) % 12)));
            sb_int(&s, (index - 1) / 12 - 1, false);
        }
        break;
    default: sb_str(&s, param_nth_str(k_toggle, index)); break;
    }
    return s.len;
}

uint8_t step_field_get(const chord_pat_step_t *s, uint8_t f, uint32_t rate)
{
    bool trig = (s->flags & CHORD_PAT_TRIG) != 0;
    switch (f) {
    case STEP_F_TRIG: return trig;
    case STEP_F_ACCENT: return (uint8_t)((s->vel ? (s->vel > 127 ? 127 : s->vel) : CHORD_PAT_VEL_DEFAULT) - 1);
    case STEP_F_LENGTH: {
        if (s->len == 0 || rate == 0) return 0;
        uint32_t q = (s->len * 4u + rate / 2u) / rate;
        return (uint8_t)(q < 1 ? 1 : q > STEP_LEN_MAX ? STEP_LEN_MAX : q);
    }
    case STEP_F_MICRO: return (uint8_t)(s->micro - CHORD_PAT_MICRO_MIN);
    case STEP_F_COND: return s->cond < CHORD_NUM_CONDS ? s->cond : 0;
    case STEP_F_TIE: return (s->flags & CHORD_PAT_TIE) ? 1 : 0;
    case STEP_F_NOTE1: case STEP_F_NOTE2: case STEP_F_NOTE3: case STEP_F_NOTE4: {
        uint8_t k = (uint8_t)(f - STEP_F_NOTE1);
        return k < s->count ? (uint8_t)(s->notes[k].note + 1u) : 0;
    }
    default: return 0;
    }
}

void step_field_set(chord_pat_step_t *s, uint8_t f, uint8_t index, uint32_t rate)
{
    if (f >= STEP_NUM_FIELDS) return;
    uint8_t count = step_field_count(f);
    if (index >= count) index = (uint8_t)(count - 1u);
    if (f == STEP_F_TRIG) {
        if (!index) {
            memset(s, 0, sizeof *s);
        } else if (!(s->flags & CHORD_PAT_TRIG)) {
            s->flags |= CHORD_PAT_TRIG;
            if (!s->vel) s->vel = CHORD_PAT_VEL_DEFAULT;
        }
        return;
    }
    if (!(s->flags & CHORD_PAT_TRIG)) { /* editing an empty step makes it a trig */
        memset(s, 0, sizeof *s);
        s->flags = CHORD_PAT_TRIG;
        s->vel = CHORD_PAT_VEL_DEFAULT;
    }
    switch (f) {
    case STEP_F_ACCENT: s->vel = (uint8_t)(index + 1u); break;
    case STEP_F_LENGTH: {
        uint32_t len = index * rate / 4u;
        s->len = (uint16_t)(index == 0 ? 0 : len < 1 ? 1 : len > 0xFFFFu ? 0xFFFFu : len);
        break;
    }
    case STEP_F_MICRO: s->micro = (int8_t)(CHORD_PAT_MICRO_MIN + index); break;
    case STEP_F_COND: s->cond = index; break;
    case STEP_F_TIE: s->flags = (uint8_t)(index ? s->flags | CHORD_PAT_TIE : s->flags & ~CHORD_PAT_TIE); break;
    default: { /* a note */
        uint8_t k = (uint8_t)(f - STEP_F_NOTE1), n = s->count > CHORD_MAX_VOICES ? CHORD_MAX_VOICES : s->count;
        if (index == 0) { /* remove it: the ones after move up */
            if (k < n) {
                memmove(&s->notes[k], &s->notes[k + 1], (size_t)(n - k - 1u) * sizeof s->notes[0]);
                s->count = (uint8_t)(n - 1u);
            }
            break;
        }
        uint8_t note = (uint8_t)(index - 1u);
        for (uint8_t i = 0; i < n; i++) {
            if (i != k && s->notes[i].note == note) return; /* already on this step */
        }
        if (k < n) {
            s->notes[k].note = note;
        } else if (n < CHORD_MAX_VOICES) {
            s->notes[n] = (chord_pat_note_t){note, 100, 0}; /* a new note goes after the others */
            s->count = (uint8_t)(n + 1u);
        }
        break;
    }
    }
}

uint8_t app_step_field(const app_t *app, uint8_t port, uint8_t step, uint8_t f)
{
    if (port >= CHORD_MAX_PARTS || step >= CHORD_PAT_MAX_STEPS) return 0;
    const chord_part_t *part = &app->cfg.chord.parts[port];
    return step_field_get(&app_pattern(app, port)->steps[step], f,
                          chord_rate_ticks[part->rate < CHORD_NUM_RATES ? part->rate : CHORD_RATE_DEFAULT]);
}

void app_set_step_field(app_t *app, uint8_t port, uint8_t step, uint8_t f, uint8_t index)
{
    if (port >= CHORD_MAX_PARTS || step >= CHORD_PAT_MAX_STEPS || f >= STEP_NUM_FIELDS) return;
    const chord_part_t *part = &app->cfg.chord.parts[port];
    chord_pattern_t pat = *app_pattern(app, port);
    step_field_set(&pat.steps[step], f, index,
                   chord_rate_ticks[part->rate < CHORD_NUM_RATES ? part->rate : CHORD_RATE_DEFAULT]);
    if (f >= STEP_F_NOTE1 && index > 0 && !pat.has_ref) {
        /* a first note: sequences transpose against the key's tonic from C3 (as a click does) */
        pat.has_ref = 1;
        pat.ref_key = app->cfg.chord.key % 12u;
        pat.ref_scale = app->cfg.chord.scale;
        pat.ref_note = (uint8_t)(48u + pat.ref_key);
    }
    app_set_pattern(app, port, &pat);
}
#endif /* MR_NO_PART_PATTERNS */
