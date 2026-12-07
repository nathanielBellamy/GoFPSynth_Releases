#include "params.h"

#include "strbuf.h"

#include <string.h>

enum { PARAM_BASE_NONE = 0, PARAM_BASE_CHORD, PARAM_BASE_PART, PARAM_BASE_ENS, PARAM_BASE_STEP, PARAM_BASE_APP };

/* ---- value names (saved projects store indexes into these: append only) ---- */

static const char *const k_toggle[] = {"Off", "On"};
static const char *const k_inversions[] = {"Root position", "1st inversion", "2nd inversion",
                                           "3rd inversion"};
static const char *const k_rhythms[CHORD_NUM_RHYTHMS] = {
    "Hold", "Arp up", "Arp down", "Arp up-down", "Chord", "Ensemble", "Echo", "Arp as played",
    "Arp random", "Sequence"};
static const char *const k_harmony_modes[CHORD_NUM_HARMONY_MODES] = {"Retrigger", "Leapfrog"};
static const char *const k_rates[CHORD_NUM_RATES] = {"16 bars", "8 bars", "4 bars", "2 bars", "1 bar", "1/2",
                                                     "1/4.",  "1/4",  "1/4T", "1/8.",  "1/8", "1/8T",
                                                     "1/16.", "1/16", "1/16T", "1/32", "1/32T"};
static const char *const k_delays[CHORD_NUM_DELAYS] = {"1/16", "1/8T", "1/8", "1/8.",  "1/4",
                                                       "1/4.", "1/2",  "1/2.", "1 bar", "2 bars"};
static const char *const k_parts[PARAM_PARTS] = {"Part 1",  "Part 2",  "Part 3",  "Part 4",  "Part 5",  "Part 6",
                                                 "Part 7",  "Part 8",  "Part 9",  "Part 10", "Part 11", "Part 12",
                                                 "Part 13", "Part 14", "Part 15", "Part 16"};
static const char *const k_ens_patterns[CHORD_NUM_ENS_PATTERNS] = {"Up", "Down", "Up-down", "Random"};
static const char *const k_deals[CHORD_NUM_DEALS] = {"Round-robin", "Ping-pong", "Random", "By part",
                                                     "Steps"};
/* Step list: who plays (0 = rest, 1-16 = Part n = part n - 1, 17 = every member) and which tone. */
#define STEP_PART_ALL (PARAM_PARTS + 1)
#ifndef MR_PARAMS_PANEL_ONLY
static const char *const k_step_parts[PARAM_PARTS + 2] = {
    "-",       "Part 1",  "Part 2",  "Part 3",  "Part 4",  "Part 5",  "Part 6",  "Part 7",  "Part 8",
    "Part 9",  "Part 10", "Part 11", "Part 12", "Part 13", "Part 14", "Part 15", "Part 16", "All"};
static const char *const k_step_tones[8] = {"R", "3", "5", "7", "R \xE2\x86\x91", "3 \xE2\x86\x91",
                                            "5 \xE2\x86\x91", "7 \xE2\x86\x91"}; /* ↑: octave up */
static const char *const k_scene_slots[16] = {"1", "2",  "3",  "4",  "5",  "6",  "7",  "8",
                                              "9", "10", "11", "12", "13", "14", "15", "16"};
static const char *const k_scene_sides[2] = {"A", "B"};
#endif
static const char *const k_modes[CHORD_NUM_MODES] = {"Casio", "Fingered", "Diatonic", "Memory"};
static const char *const k_keys[12] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
static const char *const k_scale_names[CHORD_NUM_SCALES] = {"Major", "Minor", "Dorian", "Mixolydian",
                                                       "Harmonic minor"};
static const char *const k_vel_curves[CHORD_NUM_VEL_CURVES] = {"As played", "Soft",     "Hard",
                                                               "Fixed 64",  "Fixed 96", "Fixed 127"};
static const char *const k_strum_dirs[CHORD_NUM_STRUM_DIRS] = {"Up", "Down", "Alternate"};
static const char *const k_reaches[CHORD_NUM_REACHES] = {"Off", "Inversion"};
static const char *const k_inv_follows[CHORD_NUM_INV_FOLLOWS] = {"Shift", "Off", "Bass"};
/* Trig conditions (M14): in CHORD_COND_* order, then the A:B pairs. */
static const char *const k_conds[CHORD_NUM_CONDS] = {
    "Always", "1st", "Not 1st", "Fill", "Not fill", "Pre", "Not pre", "Nei", "Not nei",
    "1:2", "2:2", "1:3", "2:3", "3:3", "1:4", "2:4", "3:4", "4:4", "1:5", "2:5", "3:5", "4:5",
    "5:5", "1:6", "2:6", "3:6", "4:6", "5:6", "6:6", "1:7", "2:7", "3:7", "4:7", "5:7", "6:7",
    "7:7", "1:8", "2:8", "3:8", "4:8", "5:8", "6:8", "7:8", "8:8",
};
static const char *const k_locks[CHORD_LOCK_OPTIONS] = {"Off", "1 bar", "2 bars", "4 bars", "8 bars"};
static const char *const k_drifts[CHORD_NUM_DRIFTS] = {"Slow", "Medium", "Fast"};
static const char *const k_clocks[CHORD_NUM_CLOCKS] = {"Rate", "Pattern"};
static const char *const k_seq_modes[CHORD_NUM_SEQ_MODES] = {"Off", "Chromatic", "In key", "Chord"};
#ifndef MR_NO_RECORDING
static const char *const k_rec_sources[APP_REC_NUM_SOURCES] = {"Keys", "Above split", "Part output"};
static const char *const k_rec_lengths[] = {"Fixed", "Auto"};
#endif
static const char *const k_seq_gates[CHORD_NUM_SEQ_GATES] = {"Free", "Held"};
static const char *const k_pat_resets[CHORD_NUM_PAT_RESETS] = {"Off", "1 bar", "2 bars", "4 bars", "8 bars", "16 bars"};

/* "Plays": which chord tones, as named roles, or the chord rebuilt as another one on its
 * root (chord_part_t.color: the harmony's third and 7th carry over, see chord.h). */
static const char *const k_roles[] = {"Full chord", "Bass (root)",  "Upper (no root)", "Shell (R 3 7)",
                                      "Guide tones (3 7)", "Power (R 5)",
                                      "6th",  "Sus2", "Sus4", "7sus4", "Add9", "6/9", "7th",
                                      "9th (no root)", "11th", "13th", "Maj7#11", "Altered",
                                      "Quartal", "Dim7", "Aug", "Off"};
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
#define NUM_ROLES ((uint8_t)(sizeof k_roles / sizeof k_roles[0]))
_Static_assert(NUM_ROLES == NUM_TONE_ROLES + (CHORD_NUM_COLORS - 1) + 1, "Plays: one entry per color");

/* "Balance": velocity offsets of the bass / inner / top voices, as presets. */
static const char *const k_balances[] = {"Even",    "Top +10",           "Bass +10",       "Inner -10",
                                         "Top +10 inner -10", "Bass & top +10", "Top -10"};
static const int8_t k_balance_vel[][3] = {{0, 0, 0},  {0, 0, 10},  {10, 0, 0}, {0, -10, 0},
                                          {0, -10, 10}, {10, 0, 10}, {0, 0, -10}};
#define NUM_BALANCES ((uint8_t)(sizeof k_balance_vel / sizeof k_balance_vel[0]))

/* ---- custom mappings ----------------------------------------------------- */

static chord_part_t *part_of(app_config_t *c, uint8_t inst) { return &c->chord.parts[inst]; }
static const chord_part_t *cpart_of(const app_config_t *c, uint8_t inst) { return &c->chord.parts[inst]; }

static uint8_t get_chords(const app_config_t *c, uint8_t inst)
{
    (void)inst;
    return c->route[0].chord_enabled ? 1u : 0u;
}
static void set_chords(app_config_t *c, uint8_t inst, uint8_t index)
{
    (void)inst;
    c->route[0].chord_enabled = index != 0;
}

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

/* "Follows": the part (index 0 = Part 1) an echo part replays. */
static uint8_t get_follow(const app_config_t *c, uint8_t inst)
{
    uint8_t part = cpart_of(c, inst)->follow;
    return part < PARAM_PARTS ? part : 0;
}
static void set_follow(app_config_t *c, uint8_t inst, uint8_t index) { part_of(c, inst)->follow = index; }

/* "Nei": the part whose last result Nei / Not nei look at. */
static uint8_t get_neighbor(const app_config_t *c, uint8_t inst)
{
    uint8_t part = cpart_of(c, inst)->neighbor;
    return part < PARAM_PARTS ? part : 0;
}
static void set_neighbor(app_config_t *c, uint8_t inst, uint8_t index) { part_of(c, inst)->neighbor = index; }

#ifndef MR_PARAMS_PANEL_ONLY
static uint8_t get_step_part(const app_config_t *c, uint8_t inst)
{
    uint8_t part = c->chord.ensemble.steps[inst].port;
    return part == CHORD_STEP_ALL ? STEP_PART_ALL : part < PARAM_PARTS ? (uint8_t)(part + 1u) : 0;
}
static void set_step_part(app_config_t *c, uint8_t inst, uint8_t index)
{
    c->chord.ensemble.steps[inst].port = index == 0              ? CHORD_STEP_REST
                                         : index >= STEP_PART_ALL ? CHORD_STEP_ALL
                                                                  : (uint8_t)(index - 1u);
}
#endif

/* ---- the table ------------------------------------------------------------- */

#define N(lbl) ((uint8_t)(sizeof(lbl) / sizeof((lbl)[0])))
#define OFF_C(f) PARAM_BASE_CHORD, (uint16_t)offsetof(chord_config_t, f)
#define OFF_P(f) PARAM_BASE_PART, (uint16_t)offsetof(chord_part_t, f)
#define OFF_E(f) PARAM_BASE_ENS, (uint16_t)offsetof(chord_ensemble_t, f)
#define OFF_S(f) PARAM_BASE_STEP, (uint16_t)offsetof(chord_step_t, f)
#define OFF_A(f) PARAM_BASE_APP, (uint16_t)offsetof(app_config_t, f)
#define NOWHERE PARAM_BASE_NONE, 0

/* Shorthands. LIST: a named list. NUM: lo..hi by step. */
#define LIST(lbl) N(lbl), 0, 1, "", lbl
#define NUM(lo, hi, step, sfx) (uint8_t)(((hi) - (lo)) / (step) + 1), lo, step, sfx, NULL
#define TOGGLE 2, 0, 1, "", k_toggle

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

/* Long names are the plug-in's (param_title). The FM-1 (its flash is full) only shows the
 * short ones: its build defines MR_PARAM_NO_LONG_NAMES (stage.sh). */
#ifdef MR_PARAM_NO_LONG_NAMES
#define PNAME(s) NULL
#else
#define PNAME(s) s
#endif
#ifdef MR_PARAM_NO_KEYS
#define PKEY(s) NULL
#else
#define PKEY(s) s
#endif

static const param_desc_t k_params[] = {
    /* id  key                name               short       scope apply flags                         values                       def base/offset */
    {0, PKEY("bypass"), PNAME("Bypass"), "Bypass", G, PLAT, PARAM_FLAG_TOGGLE | PARAM_FLAG_BYPASS, TOGGLE, 0, NOWHERE, false, NULL, NULL},
    {1, PKEY("chords"), PNAME("Chords"), "Chords", G, ROUTE, PARAM_FLAG_TOGGLE, TOGGLE, 0, NOWHERE, false, get_chords, set_chords},
    {2, PKEY("settle"), PNAME("Settle"), "Settle", G, LIVE, 0, NUM(0, 100, 1, " ms"), 0, OFF_C(settle_ms), false, NULL, NULL},
    PLUGIN_ROW({3, PKEY("panic"), PNAME("Panic"), "Panic", G, PLAT, PARAM_FLAG_TOGGLE | PARAM_FLAG_MOMENTARY, TOGGLE, 0, NOWHERE, false, NULL, NULL})
    {4, PKEY("part.plays"), PNAME("Plays"), "Plays", O, PART, 0, LIST(k_roles), 0, NOWHERE, false, get_role, set_role},
    {20, PKEY("part.inversion"), PNAME("Inversion"), "Invert", O, PART, 0, LIST(k_inversions), 0, OFF_P(inversion), false, NULL, NULL},
    {36, PKEY("part.octave"), PNAME("Octave"), "Octave", O, PART, 0, NUM(-3, 3, 1, ""), 0, OFF_P(octave), true, NULL, NULL},
    {52, PKEY("part.voices"), PNAME("Voices"), "Voices", O, PART, 0, NUM(1, CHORD_MAX_VOICES, 1, ""), 0, OFF_P(max_voices), false, NULL, NULL},
    {68, PKEY("part.rhythm"), PNAME("Rhythm"), "Rhythm", O, PART, 0, LIST(k_rhythms), 0, OFF_P(rhythm), false, NULL, NULL},
    {84, PKEY("part.rate"), PNAME("Rate"), "Rate", O, PART, 0, LIST(k_rates), 0, OFF_P(rate), false, NULL, NULL},
    {100, PKEY("part.gate"), PNAME("Gate"), "Gate", O, PART, 0, NUM(5, 100, 5, "%"), 0, OFF_P(gate), false, NULL, NULL},
    {116, PKEY("part.span"), PNAME("Span"), "Span", O, PART, 0, NUM(1, CHORD_MAX_SPAN, 1, " oct"), 0, OFF_P(span), false, NULL, NULL},
    {132, PKEY("part.strum"), PNAME("Strum"), "Strum", O, PART, 0, NUM(0, 100, 5, " ms"), 0, OFF_P(strum_ms), false, NULL, NULL},
    {148, PKEY("ens.pattern"), PNAME("Ensemble pattern"), "Pattern", G, ENS, 0, LIST(k_ens_patterns), 0, OFF_E(pattern), false, NULL, NULL},
    {149, PKEY("ens.deal"), PNAME("Ensemble deal"), "Deal", G, ENS, 0, LIST(k_deals), 0, OFF_E(deal), false, NULL, NULL},
    {150, PKEY("ens.rate"), PNAME("Ensemble rate"), "Rate", G, ENS, 0, LIST(k_rates), 0, OFF_E(rate), false, NULL, NULL},
    {151, PKEY("ens.gate"), PNAME("Ensemble gate"), "Gate", G, ENS, 0, NUM(5, 100, 5, "%"), 0, OFF_E(gate), false, NULL, NULL},
    {152, PKEY("ens.span"), PNAME("Ensemble span"), "Span", G, ENS, 0, NUM(1, CHORD_MAX_SPAN, 1, " oct"), 0, OFF_E(span), false, NULL, NULL},
    {153, PKEY("ens.density"), PNAME("Ensemble density"), "Density", G, ENS, 0, NUM(1, PARAM_PARTS, 1, ""), 0, OFF_E(density), false, NULL, NULL},
    {154, PKEY("part.follow"), PNAME("Follows"), "Follows", O, PART, 0, LIST(k_parts), 0, NOWHERE, false, get_follow, set_follow},
    {170, PKEY("part.delay"), PNAME("Echo delay"), "Delay", O, PART, 0, LIST(k_delays), 0, OFF_P(delay), false, NULL, NULL},
    {186, PKEY("part.shift"), PNAME("Echo shift"), "Shift", O, PART, 0, NUM(-12, 12, 1, " st"), 0, OFF_P(transpose), true, NULL, NULL},
    {202, PKEY("part.level"), PNAME("Echo level"), "Level", O, PART, 0, NUM(10, 100, 5, "%"), 0, OFF_P(level), false, NULL, NULL},
    {218, PKEY("steps.length"), PNAME("Steps length"), "Length", G, ENS, 0, NUM(1, CHORD_MAX_STEPS, 1, ""), 0, OFF_E(length), false, NULL, NULL},
    PLUGIN_ROW({219, PKEY("step.part"), PNAME("Part"), "Part", S, ENS, 0, LIST(k_step_parts), 0, NOWHERE, false, get_step_part, set_step_part})
    PLUGIN_ROW({227, PKEY("step.tone"), PNAME("Tone"), "Tone", S, ENS, 0, LIST(k_step_tones), 0, OFF_S(tone), false, NULL, NULL})
    {235, PKEY("detect.mode"), PNAME("Chord mode"), "Mode", G, LIVE, 0, LIST(k_modes), 0, OFF_C(mode), false, NULL, NULL},
    {236, PKEY("detect.key"), PNAME("Key"), "Key", G, LIVE, 0, LIST(k_keys), 0, OFF_C(key), false, NULL, NULL},
    {237, PKEY("detect.scale"), PNAME("Scale"), "Scale", G, LIVE, 0, LIST(k_scale_names), 0, OFF_C(scale), false, NULL, NULL},
    {238, PKEY("part.velocity"), PNAME("Velocity"), "Velocity", O, PART, 0, LIST(k_vel_curves), 0, OFF_P(vel_curve), false, NULL, NULL},
    {254, PKEY("part.humanize"), PNAME("Humanize"), "Humanize", O, PART, 0, NUM(0, 100, 10, "%"), 0, OFF_P(humanize), false, NULL, NULL},
    {270, PKEY("part.swing"), PNAME("Swing"), "Swing", O, PART, 0, NUM(50, 75, 5, "%"), 0, OFF_P(swing), false, NULL, NULL},
    {286, PKEY("part.strum_dir"), PNAME("Strum direction"), "StrumDir", O, PART, 0, LIST(k_strum_dirs), 0, OFF_P(strum_dir), false, NULL, NULL},
    {302, PKEY("part.balance"), PNAME("Balance"), "Balance", O, PART, 0, LIST(k_balances), 0, NOWHERE, false, get_balance, set_balance},
    {318, PKEY("latch"), PNAME("Hold"), "Hold", G, LIVE, PARAM_FLAG_TOGGLE, TOGGLE, 0, OFF_C(latch), false, NULL, NULL},
    {319, PKEY("ens.swing"), PNAME("Ensemble swing"), "Swing", G, ENS, 0, NUM(50, 75, 5, "%"), 0, OFF_E(swing), false, NULL, NULL},
    {320, PKEY("detect.reach"), PNAME("Reach"), "Reach", G, LIVE, 0, LIST(k_reaches), 0, OFF_C(reach), false, NULL, NULL},
    {321, PKEY("part.reach"), PNAME("Reach"), "Reach", O, PART, 0, LIST(k_inv_follows), 0, OFF_P(inv_follow), false, NULL, NULL},
    /* Chance (M14) */
    {337, PKEY("part.chance"), PNAME("Chance"), "Chance", O, PART, 0, NUM(0, 100, 5, "%"), 0, OFF_P(chance), false, NULL, NULL},
    {353, PKEY("part.cond"), PNAME("Condition"), "Cond", O, PART, 0, LIST(k_conds), 0, OFF_P(cond), false, NULL, NULL},
    {369, PKEY("part.neighbor"), PNAME("Neighbour"), "Nei", O, PART, 0, LIST(k_parts), 0, NOWHERE, false, get_neighbor, set_neighbor},
    {385, PKEY("part.rand_oct"), PNAME("Random octave"), "Rnd oct", O, PART, 0, NUM(0, 100, 5, "%"), 0, OFF_P(rand_oct), false, NULL, NULL},
    {401, PKEY("part.rand_note"), PNAME("Random note"), "Rnd note", O, PART, 0, NUM(0, 100, 5, "%"), 0, OFF_P(rand_note), false, NULL, NULL},
    {417, PKEY("part.ratchet"), PNAME("Ratchet"), "Ratchet", O, PART, 0, NUM(0, 100, 5, "%"), 0, OFF_P(ratchet), false, NULL, NULL},
    {433, PKEY("part.ratchet_max"), PNAME("Ratchet max"), "Rat max", O, PART, 0, NUM(2, 4, 1, "x"), 0, OFF_P(ratchet_max), false, NULL, NULL},
    {449, PKEY("part.lock"), PNAME("Lock"), "Lock", O, PART, 0, LIST(k_locks), 0, OFF_P(lock), false, NULL, NULL},
    {465, PKEY("part.seed"), PNAME("Seed"), "Seed", O, PART, 0, NUM(0, 99, 1, ""), 0, OFF_P(seed), false, NULL, NULL},
    PLUGIN_ROW({481, PKEY("fill"), PNAME("Fill"), "Fill", G, PLAT, PARAM_FLAG_TOGGLE | PARAM_FLAG_MOMENTARY, TOGGLE, 0, NOWHERE, false, NULL, NULL})
    /* Vintage (M15) */
    {482, PKEY("part.vintage"), PNAME("Vintage"), "Vintage", O, PART, 0, NUM(0, 100, 5, "%"), 0, OFF_P(vintage), false, NULL, NULL},
    {498, PKEY("part.drift"), PNAME("Drift speed"), "Drift", O, PART, 0, LIST(k_drifts), 0, OFF_P(drift), false, NULL, NULL},
    {514, PKEY("part.bend_range"), PNAME("Bend range"), "BendRng", O, PART, 0, NUM(1, CHORD_BEND_RANGE_MAX, 1, " st"), 0, OFF_P(bend_range), false, NULL, NULL},
    /* Patterns (M13) */
    {530, PKEY("part.clock"), PNAME("Clock"), "Clock", O, PART, 0, LIST(k_clocks), 0, OFF_P(clock), false, NULL, NULL},
    {546, PKEY("part.pat_length"), PNAME("Pattern length"), "Length", O, PART, 0, NUM(1, CHORD_PAT_MAX_STEPS, 1, ""), 0, OFF_P(pat_length), false, NULL, NULL},
    REC_ROW({562, PKEY("part.quantize"), PNAME("Rec quantize"), "Quantize", O, PART, 0, NUM(0, 100, 10, "%"), 0, OFF_P(quantize), false, NULL, NULL})
    /* The out the panel / editor shows and Rec records (was "Rec arm" before 8 outs). */
    {578, PKEY("edit.part"), PNAME("Edit part"), "Part", G, PLAT, PARAM_FLAG_PANEL, LIST(k_parts), 0, NOWHERE, false, NULL, NULL},
    PLUGIN_ROW({579, PKEY("rec"), PNAME("Record"), "Rec", G, PLAT, PARAM_FLAG_TOGGLE | PARAM_FLAG_MOMENTARY, TOGGLE, 0, NOWHERE, false, NULL, NULL})
    PLUGIN_ROW({580, PKEY("rec.undo"), PNAME("Undo"), "Undo", G, PLAT, PARAM_FLAG_TOGGLE | PARAM_FLAG_MOMENTARY, TOGGLE, 0, NOWHERE, false, NULL, NULL})
    PLUGIN_ROW({581, PKEY("rec.clear"), PNAME("Clear"), "Clear", G, PLAT, PARAM_FLAG_TOGGLE | PARAM_FLAG_MOMENTARY, TOGGLE, 0, NOWHERE, false, NULL, NULL})
    {582, PKEY("part.seq_mode"), PNAME("Transpose"), "Transpos", O, PART, 0, LIST(k_seq_modes), 0, OFF_P(seq_mode), false, NULL, NULL},
    {598, PKEY("part.seq_gate"), PNAME("Seq gating"), "Gating", O, PART, 0, LIST(k_seq_gates), 0, OFF_P(seq_gate), false, NULL, NULL},
    /* M13d: every pattern restarts from step 1 every N bars */
    {614, PKEY("pat.reset"), PNAME("Pattern reset"), "PatReset", G, LIVE, 0, LIST(k_pat_resets), 0, OFF_C(pat_reset), false, NULL, NULL},
    /* M13e: recording */
    REC_ROW({615, PKEY("rec.source"), PNAME("Rec source"), "Source", G, LIVE, 0, LIST(k_rec_sources), 0, OFF_A(rec_source), false, NULL, NULL})
    REC_ROW({616, PKEY("rec.split"), PNAME("Split"), "Split", G, LIVE, PARAM_FLAG_NOTE, NUM(0, 127, 1, ""), 0, OFF_A(rec_split), false, NULL, NULL})
    REC_ROW({617, PKEY("rec.auto"), PNAME("Rec length"), "RecLen", G, LIVE, 0, LIST(k_rec_lengths), 0, OFF_A(rec_auto), false, NULL, NULL})
    {618, PKEY("part.seq_shift"), PNAME("Seq shift"), "SeqShift", O, PART, 0, NUM(-24, 24, 1, ""), 0, OFF_P(seq_shift), true, NULL, NULL},
    /* Mix: the part mixer (app.c, output only: the engine plays on, so it's LIVE) */
    {634, PKEY("part.mute"), PNAME("Mute"), "Mute", O, LIVE, PARAM_FLAG_TOGGLE, TOGGLE, 0, OFF_P(mute), false, NULL, NULL},
    {650, PKEY("part.solo"), PNAME("Solo"), "Solo", O, LIVE, PARAM_FLAG_TOGGLE, TOGGLE, 0, OFF_P(solo), false, NULL, NULL},
    {666, PKEY("part.gain"), PNAME("Gain"), "Gain", O, LIVE, 0, NUM(0, 150, 5, "%"), 0, OFF_P(gain), false, NULL, NULL},
    /* Nudge: the part's notes go out up to 50 ms late (a flam across synths; chord.c out_note) */
    {682, PKEY("part.nudge"), PNAME("Nudge"), "Nudge", O, LIVE, 0, NUM(0, CHORD_NUDGE_MAX_MS, 1, " ms"), 0, OFF_P(nudge_ms), false, NULL, NULL},
    /* Multi-note arp (Harmony): concurrent voices per arp step, and Retrigger vs Tie/Leapfrog */
    {698, PKEY("part.harmony"), PNAME("Harmony"), "Harmony", O, PART, 0, NUM(1, CHORD_MAX_VOICES, 1, ""), 0, OFF_P(harmony), false, NULL, NULL},
    {714, PKEY("part.harmony_mode"), PNAME("Harmony mode"), "HarmMode", O, PART, 0, LIST(k_harmony_modes), 0, OFF_P(harmony_mode), false, NULL, NULL},
    /* Scenes (16 slots + A/B crossfader; not on FM-1) */
    PLUGIN_ROW({730, PKEY("scene.xfade"), PNAME("Scene crossfade"), "XFade", G, PLAT, 0, NUM(0, 100, 1, "%"), 0, NOWHERE, false, NULL, NULL})
    PLUGIN_ROW({731, PKEY("scene.a"), PNAME("Scene A"), "Scene A", G, PLAT, 0, LIST(k_scene_slots), 0, NOWHERE, false, NULL, NULL})
    PLUGIN_ROW({732, PKEY("scene.b"), PNAME("Scene B"), "Scene B", G, PLAT, 0, LIST(k_scene_slots), 1, NOWHERE, false, NULL, NULL})
    PLUGIN_ROW({733, PKEY("scene.edit"), PNAME("Scene edit"), "Edit", G, PLAT, PARAM_FLAG_PANEL, LIST(k_scene_sides), 0, NOWHERE, false, NULL, NULL})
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
    if (!key) return NULL;
    for (size_t i = 0; i < NUM_PARAMS; i++) {
        if (k_params[i].key && strcmp(k_params[i].key, key) == 0) return &k_params[i];
    }
    return NULL;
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
    if (d->get) return d->get(cfg, inst);
    const uint8_t *f = field(d, (app_config_t *)cfg, inst); /* read only */
    if (!f) return 0;
    int v = d->is_signed ? (int)(int8_t)*f : (int)*f;
    int idx = (v - d->lo) / d->step;
    return (uint8_t)(idx < 0 ? 0 : idx >= d->count ? d->count - 1 : idx);
}

void param_set(const param_desc_t *d, app_config_t *cfg, uint8_t inst, uint8_t index)
{
    if (inst >= param_instances(d) || d->apply == PARAM_APPLY_PLATFORM) return;
    if (index >= d->count) index = (uint8_t)(d->count - 1);
    if (d->set) {
        d->set(cfg, inst, index);
        return;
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

size_t param_format(const param_desc_t *d, uint8_t index, char *buf, size_t cap)
{
    if (cap == 0) return 0;
    if (index >= d->count) index = (uint8_t)(d->count - 1);
    strbuf_t s = sb_init(buf, cap);
    if (d->labels) {
        sb_str(&s, d->labels[index]);
    } else if (d->flags & PARAM_FLAG_NOTE) {
        int v = d->lo + index * d->step; /* C4 = 60 */
        sb_str(&s, k_keys[v % 12]);
        sb_int(&s, v / 12 - 1, false);
    } else {
        int v = d->lo + index * d->step;
        /* signed ranges (octave, shift) show "+7": up and down read unambiguously */
        sb_int(&s, v, d->lo < 0);
        sb_str(&s, d->suffix);
    }
    return s.len;
}

size_t param_title(const param_desc_t *d, uint8_t inst, char *buf, size_t cap)
{
    if (cap == 0) return 0;
    const char *name = d->name ? d->name : d->short_name;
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

#define STEP_LEN_MAX 64 /* quarter steps: 16 steps */

static const char *const k_step_fields[STEP_NUM_FIELDS] = {"Trig", "Accent", "Length", "Micro", "Cond",
                                                           "Tie",  "Note 1", "Note 2", "Note 3", "Note 4"};

const char *step_field_name(uint8_t f) { return f < STEP_NUM_FIELDS ? k_step_fields[f] : ""; }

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
            static const char *const k_quarters[4] = {"", ".25", ".5", ".75"};
            sb_int(&s, index / 4, false);
            sb_str(&s, k_quarters[index % 4]);
            sb_str(&s, " st");
        }
        break;
    case STEP_F_MICRO:
        sb_int(&s, (CHORD_PAT_MICRO_MIN + index) * 100 / 128, true);
        sb_char(&s, '%');
        break;
    case STEP_F_COND: sb_str(&s, k_conds[index]); break;
    case STEP_F_NOTE1: case STEP_F_NOTE2: case STEP_F_NOTE3: case STEP_F_NOTE4:
        if (index == 0) {
            sb_char(&s, '-');
        } else {
            sb_str(&s, k_keys[(index - 1) % 12]);
            sb_int(&s, (index - 1) / 12 - 1, false);
        }
        break;
    default: sb_str(&s, k_toggle[index]); break;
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
