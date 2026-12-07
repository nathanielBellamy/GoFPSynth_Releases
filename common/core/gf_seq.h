/*
 * gf_seq.h - The family's step sequencer (formula-drum/plan.md, "Sequencer"): Elektron-style
 * patterns with parameter locks, trig conditions, probability, retrigs and micro-timing, plus
 * Torso-style generative tracks (euclid, density, variation), generated fills and live pattern
 * chaining. Shared so that later members can sequence too; Formula Drum is the first user.
 *
 * Data (gf_seq_data_t) and play state (gf_seq_t) are separate. The data is edited only through
 * commands (gf_seq_cmd_*, GF_SEQ_CMD bytes each, pure: gf_seq_apply). An engine keeps one copy
 * on its audio thread and an editor another, and both apply the same commands, so they stay
 * the same. Edits the sequencer makes itself (live recording) are commands too.
 *
 * Time is in beats (quarter notes). A track's step is 1/16 note at scale 1x. Steps play at
 *   origin + k * len  (+ swing on odd steps, + micro)
 * where k counts the track's steps from the pattern's origin, and the step played is k mod the
 * track's length; loops (k / length) drive A:B conditions. gf_seq_run() emits every hit in a
 * window of beats, in time order per track. The caller (an engine) turns beats into samples.
 *
 * Locks: (track, step, target, value) in a per-pattern pool, sorted. `target` is the caller's:
 * Formula Drum uses its parameter row IDs (the instance is the track), and 0x8000 | cc for MIDI
 * CCs on external tracks. value = normalized 0..65535.
 *
 * C11, no heap, no hardware. Size knobs: GF_SEQ_TRACKS, GF_SEQ_PATTERNS, GF_SEQ_LOCKS.
 */
#ifndef GF_SEQ_H
#define GF_SEQ_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef GF_SEQ_TRACKS
#define GF_SEQ_TRACKS 32
#endif
#ifndef GF_SEQ_PATTERNS
#define GF_SEQ_PATTERNS 64 /* 4 banks (A..D) of 16 */
#endif
#ifndef GF_SEQ_LOCKS
#define GF_SEQ_LOCKS 2048 /* per pattern */
#endif
#define GF_SEQ_STEPS 64
#define GF_SEQ_CHAIN 16
#define GF_SEQ_MICRO 24      /* micro: -23..+23 in 1/48 of a step (up to almost half a step) */
#define GF_SEQ_LOCK_CC 0x8000u /* a lock's target: a MIDI CC (low 7 bits) */
#define GF_SEQ_CMD 16

/* gf_seq_step_t.flags */
#define GF_STEP_TRIG   0x01u /* a hit                                          */
#define GF_STEP_LOCK   0x02u /* a lock trig: its locks apply, nothing is hit   */
#define GF_STEP_SLIDE  0x04u /* glide into this note (tuned voices)            */
#define GF_STEP_ACCENT 0x08u

/* Trig conditions (step.cond), as midi-ranger's chord_part_t.cond (Elektron): */
enum {
    GF_COND_ALWAYS = 0,
    GF_COND_FIRST,     /* the track's first loop since the pattern started */
    GF_COND_NOT_FIRST,
    GF_COND_FILL,      /* while a fill plays */
    GF_COND_NOT_FILL,
    GF_COND_PRE,       /* the track's last conditional step played */
    GF_COND_NOT_PRE,
    GF_COND_NEI,       /* the previous track's last conditional step played */
    GF_COND_NOT_NEI,
    GF_COND_LAST,      /* the last loop before a pattern change / master length */
    GF_COND_AB,        /* + k: A:B pairs 1:2 2:2 1:3 2:3 3:3 ... 8:8 (35) */
    GF_NUM_CONDS = GF_COND_AB + 35
};
/* A:B for a condition (false if it isn't one). */
bool gf_seq_cond_ab(uint8_t cond, uint8_t *a, uint8_t *b);

/* Track scale (track.scale): step length multipliers, index 0..GF_NUM_SCALES-1. */
enum { GF_SCALE_2X = 0, GF_SCALE_3_2X, GF_SCALE_1X, GF_SCALE_3_4X, GF_SCALE_1_2X, GF_SCALE_1_4X, GF_SCALE_1_8X, GF_NUM_SCALES };
extern const float gf_seq_scale_mult[GF_NUM_SCALES]; /* steps per 1/16: 2, 1.5, 1, .75, .5, .25, .125 */
extern const char *const gf_seq_scale_names[GF_NUM_SCALES];
/* Retrig rates (step.rrate): hits per step. */
#define GF_NUM_RRATES 8
extern const float gf_seq_rrate[GF_NUM_RRATES]; /* 1, 2, 3, 4, 6, 8, 12, 16 */
extern const char *const gf_seq_rrate_names[GF_NUM_RRATES];
/* What a track is, for generated fills (track.role). */
enum { GF_ROLE_NONE = 0, GF_ROLE_KICK, GF_ROLE_SNARE, GF_ROLE_HAT, GF_ROLE_PERC, GF_ROLE_CYMBAL, GF_NUM_ROLES };

typedef struct {
    uint8_t flags;  /* GF_STEP_*                                            */
    uint8_t vel;    /* 1..127                                               */
    int8_t note;    /* semitones from the track's own note, -48..48         */
    int8_t micro;   /* -23..23, 1/48 of a step                              */
    uint8_t cond;   /* GF_COND_*                                            */
    uint8_t prob;   /* 0..100 %                                             */
    uint8_t retrig; /* 0 = off, 2..16 hits                                  */
    uint8_t rrate;  /* index into gf_seq_rrate                              */
    int8_t rcurve;  /* -100..100: the hits' velocity ramp (fade in / out)   */
    uint8_t len;    /* gate in 1/8 steps (external tracks), 0 = half a step */
    uint8_t pad[2];
} gf_seq_step_t;

typedef struct {
    uint8_t length;    /* 1..GF_SEQ_STEPS                                      */
    uint8_t scale;     /* GF_SCALE_*                                           */
    uint8_t pulses;    /* euclid: 0 = off, else hits spread over the length   */
    uint8_t rotate;    /* euclid: 0..63                                        */
    int8_t density;    /* -100..100: thin out / add ghost hits                 */
    uint8_t variation; /* 0..100: random velocity, micro and rolls, per loop   */
    uint8_t seed;      /* which random sequence                                */
    uint8_t role;      /* GF_ROLE_*: what a fill does with it                  */
} gf_seq_track_t;

typedef struct {
    uint8_t track, step;
    uint16_t target, value;
} gf_seq_lock_t;

typedef struct {
    gf_seq_track_t trk[GF_SEQ_TRACKS];
    gf_seq_step_t step[GF_SEQ_TRACKS][GF_SEQ_STEPS];
    uint16_t nlocks;
    uint8_t master;   /* master length in 1/16 steps: every track restarts (0 = off: the longest loop) */
    uint8_t pad;
    gf_seq_lock_t locks[GF_SEQ_LOCKS]; /* sorted by (track, step, target) */
} gf_seq_pattern_t;

typedef struct {
    gf_seq_pattern_t pat[GF_SEQ_PATTERNS];
    uint8_t chain[GF_SEQ_CHAIN]; /* patterns played in turn (chain_len 0: just the selected one) */
    uint8_t chain_len;
    uint8_t pad[3];
} gf_seq_data_t;

/* ---- data ---------------------------------------------------------------------------------- */
void gf_seq_data_init(gf_seq_data_t *d);
void gf_seq_pattern_clear(gf_seq_pattern_t *p);
gf_seq_step_t gf_seq_step_default(void); /* vel 100, prob 100, the rest 0 */
bool gf_seq_pattern_empty(const gf_seq_pattern_t *p);
/* The locks of (track, step): *first = index into p->locks; returns the count. */
uint16_t gf_seq_locks_at(const gf_seq_pattern_t *p, uint8_t track, uint8_t step, uint16_t *first);
/* A lock's value, if the step has one for target. */
bool gf_seq_lock_get(const gf_seq_pattern_t *p, uint8_t track, uint8_t step, uint16_t target, uint16_t *value);
/* Does the track hit on step (manual trig, or euclid)? */
bool gf_seq_euclid_hit(const gf_seq_track_t *t, uint8_t step);

/* Serialization (projects): only what isn't empty. 0 = didn't fit. */
size_t gf_seq_write(const gf_seq_data_t *d, uint8_t *buf, size_t cap);
bool gf_seq_read(gf_seq_data_t *d, const uint8_t *buf, size_t len);

/* ---- commands (GF_SEQ_CMD bytes; every edit is one) ---------------------------------------- */
enum {
    GF_SEQ_OP_NONE = 0,
    GF_SEQ_OP_STEP,        /* pat, track, step, gf_seq_step_t (12 bytes)            */
    GF_SEQ_OP_TRACK,       /* pat, track, gf_seq_track_t (8 bytes)                  */
    GF_SEQ_OP_LOCK,        /* pat, track, step, target, value                       */
    GF_SEQ_OP_UNLOCK,      /* pat, track, step (0xFF: all), target (0xFFFF: all)    */
    GF_SEQ_OP_CLEAR_TRACK, /* pat, track: steps and locks, settings kept            */
    GF_SEQ_OP_CLEAR_PAT,   /* pat                                                   */
    GF_SEQ_OP_COPY_PAT,    /* pat (from), dst                                       */
    GF_SEQ_OP_COPY_TRACK,  /* pat, track (from), dst pat, dst track                 */
    GF_SEQ_OP_CHAIN,       /* len, then up to 12 patterns; more: GF_SEQ_OP_CHAIN_AT */
    GF_SEQ_OP_CHAIN_AT,    /* index, pattern                                        */
    GF_SEQ_OP_MASTER,      /* pat, master length                                    */
    GF_SEQ_OP_SHIFT,       /* pat, track, by (+1 later / -1 earlier, wraps; locks move too) */
    GF_SEQ_OP_MUTATE,      /* pat, track, seed, amount 0..100: a variation written into the steps */
    GF_SEQ_NUM_OPS
};
void gf_seq_apply(gf_seq_data_t *d, const uint8_t *cmd);
/* Builders. */
void gf_seq_cmd_step(uint8_t *cmd, uint8_t pat, uint8_t track, uint8_t step, const gf_seq_step_t *s);
void gf_seq_cmd_track(uint8_t *cmd, uint8_t pat, uint8_t track, const gf_seq_track_t *t);
void gf_seq_cmd_lock(uint8_t *cmd, uint8_t pat, uint8_t track, uint8_t step, uint16_t target, uint16_t value);
void gf_seq_cmd_unlock(uint8_t *cmd, uint8_t pat, uint8_t track, uint8_t step, uint16_t target);
void gf_seq_cmd_simple(uint8_t *cmd, uint8_t op, uint8_t a, uint8_t b, uint8_t c, uint8_t d);

/* ---- playing --------------------------------------------------------------------------------- */
typedef struct {
    double time;      /* beat                                                     */
    double gate;      /* beats (external tracks' note length)                     */
    uint8_t track, step, pat;
    uint8_t vel;      /* 1..127, after accent, variation, retrig ramp              */
    int8_t note;      /* semitones from the track's note                          */
    uint8_t flags;    /* GF_STEP_* (TRIG: a hit; LOCK: locks only)                 */
    uint8_t hit;      /* 0 = the step itself, 1.. = its retrigs                    */
    bool fill;        /* added by a fill / density (no locks)                     */
} gf_seq_event_t;

typedef void (*gf_seq_emit_fn)(void *ctx, const gf_seq_event_t *e);

typedef struct {
    double origin;           /* beat where the current pattern's step 0 is            */
    uint8_t pat;             /* playing                                               */
    int16_t queued;          /* next pattern (-1: none)                               */
    uint8_t chain_pos;
    bool fill;               /* a fill is held (Fill button)                          */
    uint8_t fill_every;      /* bars: a fill on the last bar of every N (0 = never)   */
    uint8_t fill_style;      /* 0..100: how busy generated fills are                  */
    float swing;             /* 0.5 .. 0.75                                           */
    uint32_t mute;           /* tracks that emit nothing (bit t)                      */
    bool cond_last[GF_SEQ_TRACKS];
    uint8_t playhead[GF_SEQ_TRACKS]; /* the last step emitted, per track (UI)         */
    uint32_t loops[GF_SEQ_TRACKS];   /* the track's loop of that step                 */
} gf_seq_t;

void gf_seq_init(gf_seq_t *s);
/* Start playing pattern `pat` with step 0 at beat `origin`. */
void gf_seq_start(gf_seq_t *s, uint8_t pat, double origin);
/* Queue a pattern: it starts when the current one ends (its master length, or its longest
 * track's loop). now = true: at once, keeping the position in the bar. */
void gf_seq_queue(gf_seq_t *s, const gf_seq_data_t *d, uint8_t pat, bool now, double beat);
/* The current pattern's length in beats (master length, or its longest track's loop). */
double gf_seq_pattern_beats(const gf_seq_pattern_t *p);
/* Is a generated fill playing at this beat (held, or fill_every)? */
bool gf_seq_fill_at(const gf_seq_t *s, double beat);
/* Every hit in [b0, b1), in time order per track (tracks one after another). Retrigs come as
 * their own events (hit > 0), possibly past b1: the caller schedules them. */
void gf_seq_run(gf_seq_t *s, const gf_seq_data_t *d, double b0, double b1, gf_seq_emit_fn emit, void *ctx);
/* Where `beat` falls for a track of the current pattern (live recording): the nearest step and
 * the micro offset from it. */
void gf_seq_locate(const gf_seq_t *s, const gf_seq_data_t *d, uint8_t track, double beat, uint8_t *step,
                   int8_t *micro);
/* A track's step length in beats. */
double gf_seq_step_beats(const gf_seq_track_t *t);

#endif /* GF_SEQ_H */
