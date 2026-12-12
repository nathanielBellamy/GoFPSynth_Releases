/*
 * chord.h - "Casio-style" one-finger chord engine, rendered per part.
 *
 * Two stages (refactor R3, plan/00):
 *
 *   held keys --detector--> harmony --part 0 voicing--> notes on part 0
 *                                   --part 1 voicing--> notes on part 1 ...
 *
 * Detector (cfg.mode). Casio: the number of keys held selects the chord
 * quality; the lowest held key is the root; the other keys only count.
 * Fingered: the chord actually played is recognised (see chord.c). Diatonic:
 * the lowest key picks a degree of cfg.key/cfg.scale; with cfg.reach, the first
 * key is the root and a second key above (or below) it shifts the inversion of
 * every part, further for a wider reach. Casio is described here:
 *
 *   1 key  -> major         (R, 3, 5)
 *   2 keys -> minor         (R, b3, 5)
 *   3 keys -> dominant 7th  (R, 3, 5, b7)
 *   4+ keys-> minor 7th     (R, b3, 5, b7)   (as on Casio keyboards)
 *
 * The shape table lives in the config so it can be remapped at runtime.
 * Keys in a chord never land at exactly the same time, so changes are applied
 * after the held-key set has been stable for `settle_ms`. Releasing every key
 * silences the chord immediately.
 *
 * Parts. Every part (the app uses one per OUT port) voices the same harmony
 * its own way - which chord tones, inversion, octave, range, voice count,
 * channel - and keeps its own record of what it's sounding. Going between
 * chords, or changing a part's voicing, is voiced as a diff per part: common
 * tones keep sounding and are not retriggered, and every note that's turned
 * on is eventually turned off.
 */
#ifndef MR_CHORD_H
#define MR_CHORD_H

#include "midi.h"
#include "transport.h"

#ifdef MR_NO_PART_PATTERNS
#ifndef MR_NO_RECORDING
#define MR_NO_RECORDING 1
#endif
#endif

#define CHORD_MAX_VOICES 4
#define CHORD_NUM_SHAPES 4      /* indexed by (held key count - 1), clamped */
#define CHORD_MAX_PARTS 16      /* bit n of a part mask = part n */
#define CHORD_NUDGE_MAX_MS 50   /* chord_part_t.nudge_ms */
#ifndef CHORD_NUDGE_Q
#define CHORD_NUDGE_Q 32        /* nudged notes waiting to go out, per engine */
#endif
typedef uint16_t chord_mask_t; /* one bit per part (CHORD_MAX_PARTS) */
#define CHORD_CHANNEL_OMNI 0xFF /* in_channel: accept notes on any channel  */
#define CHORD_CHANNEL_SAME 0xFF /* out/part channel: reuse the input channel */

/* chord_part_t.tones: which chord tones a part plays, by position in the shape. */
#define CHORD_TONE_ROOT    0x01u
#define CHORD_TONE_THIRD   0x02u
#define CHORD_TONE_FIFTH   0x04u
#define CHORD_TONE_SEVENTH 0x08u
#define CHORD_TONES_ALL    0x0Fu

/* chord_part_t.color: the part rebuilds the harmony as another chord on its root
 * before picking tones ("Plays"). The harmony's third (major / minor) and 7th (if
 * any) carry over where the color has one; 0 = play the harmony as detected.
 * Intervals above the root, 4 voices at most (CHORD_MAX_VOICES). */
enum {
    CHORD_COLOR_AS_PLAYED = 0,
    CHORD_COLOR_SIXTH,     /* R 3 5 6        (6, m6)                  */
    CHORD_COLOR_SUS2,      /* R 2 5                                   */
    CHORD_COLOR_SUS4,      /* R 4 5                                   */
    CHORD_COLOR_7SUS4,     /* R 4 5 b7                                */
    CHORD_COLOR_ADD9,      /* R 3 5 9        (add9, m add9)           */
    CHORD_COLOR_SIX_NINE,  /* R 3 6 9        (6/9, m6/9)              */
    CHORD_COLOR_SEVENTH,   /* R 3 5 7        (the 7th: the harmony's, else maj7 / m7) */
    CHORD_COLOR_NINTH,     /* 3 5 7 9        (rootless: Bill Evans A) */
    CHORD_COLOR_ELEVENTH,  /* R b7 9 11      (11 / 9sus4)             */
    CHORD_COLOR_THIRTEENTH,/* R 3 7 13                                */
    CHORD_COLOR_MAJ7_SH11, /* R 3 7 #11      (lydian)                 */
    CHORD_COLOR_ALTERED,   /* 3 b7 #9 b13    (rootless altered dom)   */
    CHORD_COLOR_QUARTAL,   /* R 4 b7 b10     (stacked 4ths, "So What") */
    CHORD_COLOR_DIM7,      /* R b3 b5 bb7                             */
    CHORD_COLOR_AUG,       /* R 3 #5                                  */
    CHORD_NUM_COLORS
};

/* chord_part_t.rhythm: when a part plays its notes (M4). */
enum {
    CHORD_RHYTHM_HOLD = 0, /* sustain the voicing while keys are down          */
    CHORD_RHYTHM_UP,       /* arpeggio, low to high (over `span` octaves)       */
    CHORD_RHYTHM_DOWN,     /* arpeggio, high to low                             */
    CHORD_RHYTHM_UPDOWN,   /* arpeggio, up then down (ends not repeated)        */
    CHORD_RHYTHM_CHORD,    /* the whole voicing on every step, `strum` apart    */
    CHORD_RHYTHM_ENSEMBLE, /* a member of the shared ensemble arp (M5)          */
    CHORD_RHYTHM_ECHO,     /* replays part `follow`, `delay` later: canon (M5)   */
    CHORD_RHYTHM_PLAYED,   /* arpeggio in the order the keys were pressed       */
    CHORD_RHYTHM_RANDOM,   /* arpeggio, a random note of the voicing each step  */
    CHORD_RHYTHM_SEQ,      /* its pattern's recorded notes, transposed (M13b)   */
    CHORD_NUM_RHYTHMS
};

/* chord_part_t.harmony_mode: how concurrent arp voices transition between steps. */
enum {
    CHORD_HARMONY_RETRIGGER = 0, /* every step retriggers all sounding notes (gated by Gate %) */
    CHORD_HARMONY_TIE,           /* common tones stay sustained across steps (leapfrog legato) */
    CHORD_NUM_HARMONY_MODES
};

/* chord_part_t.delay (echo): index into chord_delay_ticks.
 * 1/16  1/8T  1/8  1/8.  1/4  1/4.  1/2  1/2.  1 bar  2 bars */
#define CHORD_NUM_DELAYS 10
#define CHORD_DELAY_DEFAULT 4 /* 1/4 */
extern const uint16_t chord_delay_ticks[CHORD_NUM_DELAYS];

/* chord_part_t.vel_curve: how a part shapes the velocity it plays (M7). */
enum {
    CHORD_VEL_AS_PLAYED = 0,
    CHORD_VEL_SOFT,      /* lifts quiet notes: easier to play evenly */
    CHORD_VEL_HARD,      /* exaggerates dynamics                     */
    CHORD_VEL_FIXED_64,
    CHORD_VEL_FIXED_96,
    CHORD_VEL_FIXED_127,
    CHORD_NUM_VEL_CURVES
};
/* chord_part_t.inv_follow: how a part follows the harmony's inversion shift
 * (diatonic reach, chord_harmony_t.inversion). */
enum {
    CHORD_INV_SHIFT = 0, /* add the shift to the part's own inversion (climbs past the octave) */
    CHORD_INV_OFF,       /* ignore it: the part keeps its voicing                            */
    CHORD_INV_BASS,      /* slash chord: the shifted chord's lowest tone goes in the bass       */
    CHORD_NUM_INV_FOLLOWS
};

/* chord_part_t.cond: Elektron-style trig conditions (M14), checked on each of a
 * part's events (arp/chord step, hold chord change, ensemble note, echoed note).
 * A "pass" is a bar, counted from transport Start (or, while stopped, from the
 * first key of a gesture). Pre/Nei look at the last conditional result of this
 * part / its `neighbor` part; they don't change it themselves. */
enum {
    CHORD_COND_ALWAYS = 0,
    CHORD_COND_FIRST,     /* only pass 0                              */
    CHORD_COND_NOT_FIRST,
    CHORD_COND_FILL,      /* while Fill is held (chord_set_fill)      */
    CHORD_COND_NOT_FILL,
    CHORD_COND_PRE,       /* this part's last conditional event played */
    CHORD_COND_NOT_PRE,
    CHORD_COND_NEI,       /* the neighbor part's last one played       */
    CHORD_COND_NOT_NEI,
    CHORD_COND_AB,        /* + k: A:B pairs 1:2 2:2 1:3 2:3 3:3 ... 8:8 (35 of them) */
    CHORD_NUM_CONDS = CHORD_COND_AB + 35
};
#define CHORD_LOCK_OPTIONS 5 /* chord_part_t.lock: off, 1, 2, 4, 8 bars */

/* Vintage (M15): random pitch drift, sent as pitch bend on the part's channel
 * (the app does it per OUT port, see app.h). chord_part_t.drift: how fast it wanders. */
enum { CHORD_DRIFT_SLOW = 0, CHORD_DRIFT_MEDIUM, CHORD_DRIFT_FAST, CHORD_NUM_DRIFTS };
#define CHORD_VINTAGE_MAX_CENTS 30 /* vintage 100 % = +-30 cents          */
#define CHORD_BEND_RANGE_MAX 24    /* bend_range: 1..24 semitones         */

/*
 * Patterns (M13): a loop of steps per part. M13a uses the trigs as a rhythm: with
 * chord_part_t.clock = CHORD_CLOCK_PATTERN an arp (or Chord rhythm) moves one note
 * on each trig instead of on every `rate` step. The pattern's steps are `rate` long
 * and it loops every `pat_length` steps, counted from the pass origin (transport
 * Start, or the first key of a gesture while stopped). The step data lives outside
 * the config (R9: app_t owns it, see chord_set_patterns).
 */
#define CHORD_PAT_MAX_STEPS 64
#define CHORD_PAT_DEFAULT_LENGTH 16 /* 1 bar of 1/16 */
#define CHORD_PAT_TRIG 0x01u        /* the step plays                     */
#define CHORD_PAT_TIE  0x02u        /* legato into the next trig (M13d)   */
#define CHORD_PAT_MICRO_MIN (-64)   /* micro: offset in 1/128 of a step   */
#define CHORD_PAT_MICRO_MAX 63
#define CHORD_PAT_VEL_DEFAULT 100   /* a trig's vel scales the note's: 100 = as played */
enum { CHORD_CLOCK_RATE = 0, CHORD_CLOCK_PATTERN, CHORD_NUM_CLOCKS };
/* chord_config_t.pat_reset: every pattern restarts from step 1 every N bars (Elektron's
 * master length); index into chord_pat_reset_bars (0 = never). */
#define CHORD_NUM_PAT_RESETS 6
extern const uint8_t chord_pat_reset_bars[CHORD_NUM_PAT_RESETS]; /* 0, 1, 2, 4, 8, 16 */

/* chord_part_t.seq_mode: how a sequence follows the harmony (M13b). The pattern's
 * reference (ref_note) is the root it was recorded over; playing that root plays
 * it as recorded. The octave follows the played root (KeyStep-style). */
enum {
    CHORD_SEQ_OFF = 0,   /* as recorded (a riff, a drum part)                              */
    CHORD_SEQ_CHROMATIC, /* shifted by the root's distance from the reference              */
    CHORD_SEQ_IN_KEY,    /* shifted by scale degrees in cfg key/scale (C E G on E: E G B)   */
    CHORD_SEQ_CHORD,     /* as recorded, each note snapped to the nearest current chord tone (M13e) */
    CHORD_NUM_SEQ_MODES
};
/* chord_part_t.seq_gate: when a sequence plays. */
enum {
    CHORD_SEQ_FREE = 0, /* with the transport rolling, keys or not (last transposition) */
    CHORD_SEQ_HELD,     /* while keys are down; each new chord restarts it            */
    CHORD_NUM_SEQ_GATES
};

typedef struct {
    uint8_t note, vel;
    uint16_t len; /* ticks */
} chord_pat_note_t; /* recorded sequences (M13b) */

typedef struct {
    uint8_t flags;  /* CHORD_PAT_*                                          */
    uint8_t vel;    /* accent, 1-127: scales the note velocity (100 = 1x)   */
    int8_t micro;   /* timing: CHORD_PAT_MICRO_MIN..MAX (1/128 of a step)    */
    uint8_t cond;   /* trig condition (CHORD_COND_*, A:B = pattern loops)    */
    uint16_t len;   /* gate in ticks; 0 = the part's Gate % of a step       */
    uint8_t count;  /* notes (M13b sequences)                               */
    chord_pat_note_t notes[CHORD_MAX_VOICES];
} chord_pat_step_t;

typedef struct {
    chord_pat_step_t steps[CHORD_PAT_MAX_STEPS];
    /* Sequences (M13b): what they were recorded against */
    uint8_t has_ref;
    uint8_t ref_note;  /* the harmony root when recorded (or the tonic below the first note) */
    uint8_t ref_key, ref_scale; /* cfg key/scale when recorded                               */
} chord_pattern_t;

/* chord_config_t.reach (diatonic mode) */
enum {
    CHORD_REACH_OFF = 0,   /* 1 key = triad, 2+ keys = 7th chord; lowest key = root          */
    CHORD_REACH_INVERSION, /* first key = root; the farthest other key shifts the inversion  */
    CHORD_NUM_REACHES
};

/* chord_part_t.strum_dir */
enum { CHORD_STRUM_UP = 0, CHORD_STRUM_DOWN, CHORD_STRUM_ALTERNATE, CHORD_NUM_STRUM_DIRS };

#define CHORD_HUMANIZE_MAX_US 20000u /* humanize 100%: up to 20 ms late */
#define CHORD_HUMANIZE_MAX_VEL 12    /* ... and +-12 velocity            */

/* Echo events waiting to be replayed, per engine (all echo parts share it). */
#define CHORD_ECHO_QUEUE 128

/*
 * Ensemble arp (M5): one pattern over the chord tones, its notes dealt out to
 * the parts whose rhythm is CHORD_RHYTHM_ENSEMBLE ("members"). Each member
 * plays the note in its own register (its octave + range) on its own channel.
 */
enum {
    CHORD_ENS_UP = 0, /* root, 3rd, 5th, (7th), then octaves up */
    CHORD_ENS_DOWN,
    CHORD_ENS_UPDOWN,
    CHORD_ENS_RANDOM,
    CHORD_NUM_ENS_PATTERNS
};
enum {
    CHORD_DEAL_ROUND_ROBIN = 0, /* members take turns: A B C A B C            */
    CHORD_DEAL_PING_PONG,       /* A B C B A B C ...                          */
    CHORD_DEAL_RANDOM,          /* a random member (or `density` of them)     */
    CHORD_DEAL_BY_PART,         /* each tone to the members whose `tones` has it */
    CHORD_DEAL_STEPS,           /* the explicit step list: (port, tone) per step  */
    CHORD_NUM_DEALS
};

/* One step of an explicit ensemble step list (CHORD_DEAL_STEPS). */
#define CHORD_MAX_STEPS 8
#define CHORD_STEP_REST 0xFE /* nobody plays this step (part 0 is a real part) */
#define CHORD_STEP_ALL  0xFF /* port: every ensemble member plays */
typedef struct {
    uint8_t port; /* the member part that plays it, or CHORD_STEP_REST / CHORD_STEP_ALL */
    uint8_t tone; /* chord tone 0-3 (R 3 5 7), +4 = an octave up (0-7) */
} chord_step_t;

typedef struct {
    uint8_t pattern; /* CHORD_ENS_*                                       */
    uint8_t deal;    /* CHORD_DEAL_*                                      */
    uint8_t rate;    /* index into chord_rate_ticks                       */
    uint8_t gate;    /* % of a step                                       */
    uint8_t span;    /* octaves the pattern climbs (1..CHORD_MAX_SPAN)    */
    uint8_t density; /* members sounding per step (not for BY_PART)       */
    uint8_t swing;   /* 50 = straight ... 75: every second step that much later */
    uint8_t length;  /* CHORD_DEAL_STEPS: steps in `steps` (1..CHORD_MAX_STEPS) */
    chord_step_t steps[CHORD_MAX_STEPS];
} chord_ensemble_t;

/* chord_part_t.rate: step length, index into chord_rate_ticks (TRANSPORT_PPQ ticks),
 * longest first. Saved projects store the index: insert = renumber (bump state). */
enum {
    CHORD_RATE_16_BARS = 0, CHORD_RATE_8_BARS, CHORD_RATE_4_BARS, CHORD_RATE_2_BARS, CHORD_RATE_1_BAR,
    CHORD_RATE_1_2, CHORD_RATE_1_4D, CHORD_RATE_1_4, CHORD_RATE_1_4T, CHORD_RATE_1_8D, CHORD_RATE_1_8,
    CHORD_RATE_1_8T, CHORD_RATE_1_16D, CHORD_RATE_1_16, CHORD_RATE_1_16T, CHORD_RATE_1_32, CHORD_RATE_1_32T,
    CHORD_NUM_RATES
};
#define CHORD_RATE_DEFAULT CHORD_RATE_1_16
extern const uint16_t chord_rate_ticks[CHORD_NUM_RATES];
#define CHORD_MAX_SPAN 4 /* octaves an arp can climb */

typedef struct {
    uint8_t count;                       /* voices in the shape (<= CHORD_MAX_VOICES) */
    uint8_t intervals[CHORD_MAX_VOICES]; /* semitones above the root, ascending       */
} chord_shape_t;

/*
 * How one part voices the harmony. Applied in this order:
 *   1. tones      keep the selected chord tones (0 = the part is silent)
 *   2. inversion  move the lowest kept tone up an octave, `inversion` times
 *                 (mod the tone count), plus the harmony's shift (`inv_follow`):
 *                 past the tone count it climbs whole octaves, negative goes down
 *   3. octave     shift everything by whole octaves
 *   4. range      fold each note by octaves into [low, high]; drop it if it
 *                 can't fit (range narrower than an octave). Notes that fall
 *                 outside 0-127 are dropped.
 *   5. max_voices keep the lowest N
 *
 * Then `rhythm` decides when they sound: held, or stepped at `rate` on the
 * transport (arpeggio / repeated chord). Steps lock to the beat grid while
 * the transport plays and run at tempo from the first step while stopped.
 */
typedef struct {
    uint8_t tones;      /* CHORD_TONE_* mask                         */
    uint8_t inversion;  /* 0..CHORD_MAX_VOICES-1                     */
    int8_t octave;      /* -4..+4                                    */
    uint8_t low, high;  /* MIDI note range, inclusive (0-127)        */
    uint8_t max_voices; /* 1..CHORD_MAX_VOICES                       */
    uint8_t channel;    /* 0-15, or CHORD_CHANNEL_SAME               */
    uint8_t rhythm;     /* CHORD_RHYTHM_*                            */
    uint8_t rate;       /* index into chord_rate_ticks               */
    uint8_t gate;       /* note length, % of a step (1-100)          */
    uint8_t span;       /* arp: octaves (1..CHORD_MAX_SPAN); chord: octaves it climbs */
    uint8_t strum_ms;   /* hold + chord rhythms: delay between notes, low to high */
    uint8_t follow;     /* echo: the part (port) it replays             */
    uint8_t delay;      /* echo: index into chord_delay_ticks           */
    int8_t transpose;   /* echo: semitones (on top of `octave`)         */
    uint8_t level;      /* echo: velocity, % of what it replays (decay) */
    uint8_t vel_curve;  /* CHORD_VEL_*                                  */
    uint8_t humanize;   /* 0-100 %: random lateness + velocity jitter   */
    uint8_t swing;      /* stepped rhythms: 50 = straight ... 75        */
    uint8_t strum_dir;  /* CHORD_STRUM_*                                */
    int8_t vel_bass;    /* velocity offset of the lowest voice          */
    int8_t vel_inner;   /* ... of the voices in between                 */
    int8_t vel_top;     /* ... of the highest voice                     */
    uint8_t inv_follow; /* CHORD_INV_*: follow the harmony's inversion shift */
    /* Chance (M14): which events play, and random variation of stepped ones */
    uint8_t chance;      /* 0-100 %: each event plays with this probability  */
    uint8_t cond;        /* CHORD_COND_*                                    */
    uint8_t neighbor;    /* port whose result Nei / Not nei look at          */
    uint8_t rand_oct;    /* % of stepped notes that jump an octave up or down */
    uint8_t rand_note;   /* % of single notes swapped for another chord tone */
    uint8_t ratchet;     /* % of steps repeated 2..ratchet_max times inside   */
    uint8_t ratchet_max; /* 2-4                                              */
    uint8_t lock;        /* 0 = off, 1-4 = re-seed every 1/2/4/8 bars (repeat) */
    uint8_t seed;        /* 0-99: which random sequence the part plays        */
    /* Vintage (M15): pitch drift by pitch bend (applied by the app, per OUT port) */
    uint8_t vintage;     /* 0-100 %: depth, 100 % = CHORD_VINTAGE_MAX_CENTS      */
    uint8_t drift;       /* CHORD_DRIFT_*: a new random target every 4 / 1 / 0.25 s */
    uint8_t bend_range;  /* the synth's bend range, 1-24 semitones (cents -> bend) */
    /* Patterns (M13) */
    uint8_t clock;       /* CHORD_CLOCK_*: stepped rhythms move on `rate` or the pattern's trigs */
    uint8_t pat_length;  /* pattern loop, 1..CHORD_PAT_MAX_STEPS steps of `rate`               */
    uint8_t quantize;    /* recording: 0-100 %, 100 = trigs snap to the step                  */
    uint8_t seq_mode;    /* CHORD_SEQ_*: Sequence rhythm transposition                        */
    uint8_t seq_gate;    /* CHORD_SEQ_FREE / HELD                                             */
    int8_t seq_shift;    /* sequences: -24..+24 semitones, scale steps when In key (M13e)     */
    /* Mix: the part mixer. Output only: app.c applies it to what the part sends, after the
     * engine, so patterns, chance, echoes and recording run as if it played. */
    uint8_t mute;        /* 1: silent                                                         */
    uint8_t solo;        /* 1: while any part is soloed, only soloed parts sound              */
    uint8_t gain;        /* 0-150 %: scales the part's note-on velocities (0 = silent)        */
    uint8_t color;       /* CHORD_COLOR_*: the chord the part builds on the harmony's root      */
    uint8_t nudge_ms;    /* 0-CHORD_NUDGE_MAX_MS: everything the part sends goes out this much
                          * later, note-ons and note-offs alike (a flam across synths)         */
    uint8_t harmony;     /* 1..CHORD_MAX_VOICES: concurrent notes per arp step (moving harmony) */
    uint8_t harmony_mode;/* CHORD_HARMONY_*: Retrigger vs Tie/Leapfrog across arp steps        */
} chord_part_t;

/* chord_config_t.mode: how held keys become a chord (M6). */
enum {
    CHORD_MODE_CASIO = 0, /* key count picks the quality, lowest key = root (shapes[])  */
    CHORD_MODE_FINGERED,  /* recognise the chord actually played (any inversion)       */
    CHORD_MODE_DIATONIC,  /* lowest key = scale degree in key/scale; 1 key triad, 2+ 7th */
    CHORD_MODE_MEMORY,    /* 2+ keys: capture + play that chord; 1 key: replay it there  */
    CHORD_NUM_MODES
};
enum {
    CHORD_SCALE_MAJOR = 0,
    CHORD_SCALE_MINOR, /* natural */
    CHORD_SCALE_DORIAN,
    CHORD_SCALE_MIXOLYDIAN,
    CHORD_SCALE_HARMONIC_MINOR,
    CHORD_NUM_SCALES
};

typedef struct {
    uint8_t mode;        /* CHORD_MODE_*                                 */
    uint8_t latch;       /* 1: releasing the keys keeps the chord; the next press replaces it */
    uint8_t key;         /* diatonic: tonic pitch class, 0 = C ... 11 = B */
    uint8_t scale;       /* diatonic: CHORD_SCALE_*                      */
    uint8_t in_channel;  /* 0-15 or CHORD_CHANNEL_OMNI */
    uint8_t out_channel; /* 0-15 or CHORD_CHANNEL_SAME: used by parts whose channel is SAME */
    uint8_t settle_ms;   /* gather window for multi-key presses, 0 = instant */
    uint8_t reach;       /* diatonic: CHORD_REACH_*                       */
    chord_shape_t shapes[CHORD_NUM_SHAPES];
    chord_part_t parts[CHORD_MAX_PARTS];
    chord_ensemble_t ensemble;
    uint8_t pat_reset;   /* patterns restart every chord_pat_reset_bars[pat_reset] bars (M13d) */
} chord_config_t;

/* What the player means, independent of how any part voices it. */
typedef struct {
    uint8_t count;                       /* chord tones; 0 = silence */
    uint8_t root;                        /* MIDI note of the root    */
    uint8_t intervals[CHORD_MAX_VOICES]; /* ascending, root first    */
    uint8_t velocity;
    uint8_t channel; /* input channel of the gesture */
    int8_t inversion; /* shift for every part (diatonic reach); 0 = none */
} chord_harmony_t;

/* Called for every message the engine produces, tagged with its part. */
typedef void (*chord_emit_fn)(void *ctx, uint8_t part, const midi_msg_t *msg);

/* When the next step of a stepped rhythm is due (an arp, or the ensemble). */
typedef struct {
    bool running;
    bool on_grid;       /* aligned to the transport grid (transport playing) */
    uint32_t next_tick; /* transport tick of the next step */
} chord_stepper_t;

typedef struct {
    uint8_t notes[CHORD_MAX_VOICES]; /* what this part has turned on */
    uint8_t count;
    uint8_t channel;
    uint8_t mode;        /* how it was last rendered: hold / own steps / ensemble member */
    uint8_t strum_flip;  /* alternate strum: the direction of the next strum */

    /* Stepped rhythms (arp / chord), and gates of ensemble notes */
    chord_stepper_t steps;
    bool off_pending;    /* gate end scheduled at off_tick */
    uint8_t step;        /* position in the pattern (wraps at the pattern's length) */
    uint32_t off_tick;   /* transport tick of the gate end */
    /* Note-ons scheduled a little later (strum, humanize). They count as playing
     * for diffs, but haven't sounded: cancelling one needs no note-off. */
    struct {
        uint32_t due_us;
        uint8_t note, vel, depth;
    } pend[CHORD_MAX_VOICES];
    uint8_t pend_count;

    /* Chance (M14) + its own random stream (R7) */
    uint32_t rng;        /* xorshift32, seeded from (part, seed)              */
    uint8_t seeded;      /* seed + 1 the stream was made from (0 = not yet)   */
    bool cond_last;      /* result of the last conditional event (Pre / Nei) */
    bool hold_skip;      /* hold: this chord was skipped by chance            */
    uint32_t lock_block; /* lock: which block of bars the stream was seeded for */
    /* Ratchet: repeats left in the current step */
    uint8_t rat_left, rat_n;
    uint8_t rat_notes[CHORD_MAX_VOICES];
    int8_t rat_offs[CHORD_MAX_VOICES];
    uint8_t rat_gate;
    uint8_t rat_vel;     /* the step's velocity (an accented trig's)           */
    bool rat_seq;        /* repeating a sequence step (rat_vels, seq note offs) */
    uint8_t rat_vels[CHORD_MAX_VOICES];
    uint32_t rat_tick, rat_len, rat_delay_us;
#ifndef MR_NO_PART_PATTERNS
    /* Pattern clock: steps.next_tick = the next trig's tick */
    uint32_t pat_last;   /* tick of the last trig played (none again before it) */
    uint32_t pat_origin; /* the pass origin next_tick was found from            */
    uint8_t pat_next;    /* the step of the trig at next_tick                   */
    uint32_t pat_loop;   /* ... and which loop of the pattern it's in (A:B)     */
    bool tied;           /* the last trig played was TIE: the next one is legato */
    bool pat_live;       /* sounding a live (recording) trig until its key is up */
    bool own_origin;     /* Held sequence: steps count from `origin` (its chord) */
    uint32_t origin;
    /* Sequence notes end on their own (each its recorded length), in start order */
    struct {
        uint8_t note;
        uint32_t off_tick;
    } seq_off[CHORD_MAX_VOICES];
    uint8_t seq_off_count;
#endif
    /* Random leapfrog (CHORD_RHYTHM_RANDOM with harmony > 1): previous step's notes */
    uint8_t rand_prev[CHORD_MAX_VOICES];
    uint8_t rand_prev_count;
} chord_part_state_t;

typedef struct {
    const chord_config_t *cfg; /* not copied (RAM): must outlive the engine */
    const transport_t *tr;     /* musical time for stepped rhythms          */
    chord_mask_t part_mask;    /* which parts to render                     */
    uint32_t now_us;           /* time of the last handle/tick/refresh      */
    chord_emit_fn emit;
    void *emit_ctx;

    uint8_t held[MIDI_NOTE_COUNT / 8]; /* keys of the current chord (= down, unless latched) */
    uint8_t held_count;
    uint8_t down[MIDI_NOTE_COUNT / 8]; /* keys physically down */
    uint8_t down_count;
    uint8_t velocity; /* velocity of the note that started the gesture */
    uint8_t in_ch;    /* channel the current gesture arrived on        */
    uint8_t order[16]; /* held keys in the order they were pressed (as-played arps) */
    uint8_t order_count;
    chord_shape_t memory; /* chord memory mode: the captured chord (count 0 = none yet) */
    uint8_t reach_root;   /* diatonic reach: the key that is the root (0xFF = none yet) */

    chord_harmony_t harmony; /* what's sounding (count 0 = nothing) */
    chord_harmony_t last;    /* the last harmony that wasn't silence      */
    uint32_t harmony_rev;    /* +1 each time live detect() updates harmony */
    uint32_t harmony_at_us;  /* gesture start timestamp of the last detect() */
    uint32_t gesture_us;     /* µs timestamp of the first key in the pending settle window */
    bool song_active;        /* true while Song Engine drives harmony directly */
    bool hold;               /* keys don't change the harmony (recording) */
    bool phase_lock;         /* a new gesture doesn't re-phase the passes (recording, M13e) */
#ifndef MR_NO_PART_PATTERNS
    const chord_pattern_t *patterns; /* [CHORD_MAX_PARTS], or NULL (no pattern clock) */
#endif
    chord_part_state_t parts[CHORD_MAX_PARTS];

    /* Echo: note-ons/offs of leaders, replayed by their followers when due */
    struct {
        uint32_t due_us;
        uint8_t part;  /* the follower that replays it */
        uint8_t note;  /* the leader's note, before the follower's shift */
        uint8_t vel;   /* 0 = note-off */
        uint8_t depth; /* echo of an echo of ...: cycles die out */
    } echo[CHORD_ECHO_QUEUE];
    uint8_t echo_count;

    /* Ensemble arp */
    chord_stepper_t ens;
    uint8_t ens_step; /* position in the pattern */
    uint8_t ens_deal; /* position in the deal order */
    uint32_t rng;     /* xorshift32 state: the ensemble's random pattern / deal */

    /* Chance (M14) */
    bool fill;            /* Fill held (performance state, not config)     */
    bool was_playing;     /* transport state at the last tick              */
    bool new_chord;       /* rendering a newly detected harmony (vs a refresh) */
    uint32_t pass_origin; /* transport tick where pass 0 starts            */

    bool pending;        /* held set changed; re-detect when settled */
    uint32_t changed_at; /* µs timestamp of the last change          */

    /* Nudge: notes of nudged parts on their way out (in the order they were made; a part's
     * stay in order even if its nudge changes). echo_record already saw them. */
    struct {
        uint32_t due_us;
        uint8_t part;
        midi_msg_t m;
    } nudge[CHORD_NUDGE_Q];
    uint8_t nudge_count;
    chord_mask_t nudge_wait; /* parts with notes in the queue */
} chord_engine_t;

/* Default config: omni in, same channel out, 15 ms settle, Casio shapes,
 * every part the full chord. */
void chord_default_config(chord_config_t *cfg);

/* The full chord, as-is: all tones, root position, full range, same channel. */
void chord_default_part(chord_part_t *part);

/* Up, round-robin, 1/16, 50% gate, 1 octave, one member per step. */
void chord_default_ensemble(chord_ensemble_t *ens);

void chord_init(chord_engine_t *e, const chord_config_t *cfg, const transport_t *tr,
                chord_mask_t part_mask, chord_emit_fn emit, void *ctx);

/*
 * Offer a message to the engine. Returns true if the engine consumed it
 * (the caller must NOT forward it), false if it should be passed through.
 */
bool chord_handle(chord_engine_t *e, const midi_msg_t *msg, uint32_t now_us);

/* Call regularly (every main-loop pass): applies settled changes, plays arp
 * steps, ends gates, strums. */
void chord_tick(chord_engine_t *e, uint32_t now_us);

/* The earliest µs time chord_tick has something to do, if any. */
bool chord_next_due(const chord_engine_t *e, uint32_t *due_us);

/* A part's config changed: re-voice the current harmony on every part. */
void chord_refresh(chord_engine_t *e, uint32_t now_us);

/* Silence everything we're sounding and forget held keys. */
void chord_panic(chord_engine_t *e);

/* Chord memory mode: the captured chord (count 0 = none), e.g. to save with a
 * project, and to restore it. */
const chord_shape_t *chord_memory(const chord_engine_t *e);
void chord_set_memory(chord_engine_t *e, const chord_shape_t *shape);

/* Fill (M14): while on, Fill / Not fill conditions change. Live. */
void chord_set_fill(chord_engine_t *e, bool on);

/* Direct Song Engine harmony injection (plan/05): 0 ms settle delay, smooth diff-voicing.
 * Passing NULL or count == 0 silences (a rest inside a playing song). */
void chord_set_song_harmony(chord_engine_t *e, const chord_harmony_t *h, uint32_t now_us);
/* Leave Song mode: clears song_active and restores silence (or physically held keys). */
void chord_release_song(chord_engine_t *e, uint32_t now_us);

/* Named chord quality templates (same 15 shapes as Fingered detection, shared with Song Builder). */
#define CHORD_QUALITY_COUNT 15u
const chord_shape_t *chord_quality_shape(uint8_t idx);
const char *chord_quality_name(uint8_t idx);
/* Snapshot the chord a single root key produces under `cfg` (+ optional `memory`). */
void chord_snapshot_root(const chord_config_t *cfg, const chord_shape_t *memory,
                         uint8_t root, uint8_t vel, chord_harmony_t *out);

#ifndef MR_NO_PART_PATTERNS
/* Swing on the pattern clock (M13d): how late step `k` of a part's pattern plays, in
 * ticks (odd steps, by the part's swing). Recording measures micro against it. */
uint32_t chord_pat_swing(const chord_part_t *part, int64_t k);

/* Patterns (M13). The engine reads them through this pointer (CHORD_MAX_PARTS of
 * them, owned by the caller); NULL = parts can't use the pattern clock. */
void chord_set_patterns(chord_engine_t *e, const chord_pattern_t *patterns);

/* Part p's pattern changed (edited, recorded, cleared): find its next trig again. */
void chord_pattern_changed(chord_engine_t *e, uint8_t p);

/* The step part p's pattern is on now; false if it isn't running on its pattern. */
bool chord_pattern_pos(const chord_engine_t *e, uint8_t p, uint8_t *step);

/* Where part p's pattern steps are counted from (the pass origin, or a Held
 * sequence's chord), in transport ticks. */
uint32_t chord_part_origin(chord_engine_t *e, uint8_t p);

/* The root a part's sequence transposes against now (the harmony's, else the last
 * one played); false if there's none yet. */
bool chord_seq_root(const chord_engine_t *e, uint8_t *root);

/* Seq shift (M13e): `shift` semitones, or scale steps of key/scale when `mode` is In key
 * (an off-scale note keeps its alteration). -1 = off the MIDI range. */
int16_t chord_seq_shift(uint8_t mode, int16_t note, int8_t shift, uint8_t key, uint8_t scale);
/* Fit to chord (M13e): the nearest tone of `h` (a tie goes down); `note` if no chord. */
int16_t chord_seq_fit(int16_t note, const chord_harmony_t *h);

/* Pure (M13b): recorded `note` played against harmony root `root`. ref/ref_key/
 * ref_scale: what it was recorded against; key/scale: now. -1 = off MIDI. */
int16_t chord_seq_transpose(uint8_t mode, uint8_t note, uint8_t ref, uint8_t ref_key, uint8_t ref_scale,
                            uint8_t root, uint8_t key, uint8_t scale);

/* Recording. Hold: keys stop changing the harmony (a silent one is brought back
 * from the last chord played), so the other parts keep playing. Resync: patterns
 * and passes start over at `tick` (recording that starts on its first note). */
void chord_set_hold(chord_engine_t *e, bool on);
/* While on, a new gesture (keys from silence, transport stopped) doesn't restart the
 * passes: a recording's grid stays put while the left hand plays chords (M13e). */
void chord_set_phase_lock(chord_engine_t *e, bool on);
void chord_resync(chord_engine_t *e, uint32_t tick);

/* A trig played live into a recording: part p plays its next arp note now, with
 * accent `vel`, until chord_live_release; its pattern won't replay anything up to
 * `skip_until` (the recorded trig itself) this pass. Only on the pattern clock. */
void chord_live_trig(chord_engine_t *e, uint8_t p, uint8_t vel, uint32_t skip_until);
void chord_live_release(chord_engine_t *e, uint8_t p);
/* The same for a sequence being recorded: part p sounds `note` (its octave and
 * range, not transposed) until chord_live_note_off. */
void chord_live_note(chord_engine_t *e, uint8_t p, uint8_t note, uint8_t vel, uint32_t skip_until);
void chord_live_note_off(chord_engine_t *e, uint8_t p, uint8_t note);
#endif /* MR_NO_PART_PATTERNS */

/* Trig condition `cond` as A:B (A of every B passes); false if it isn't one. */
bool chord_cond_ab(uint8_t cond, uint8_t *a, uint8_t *b);

/* Pure: `h` rebuilt as chord color `color` (CHORD_COLOR_*) on its root, into `out`. */
void chord_color(const chord_harmony_t *h, uint8_t color, chord_harmony_t *out);

/* Pure: voice `h` for `part` into `out` (ascending, unique). Returns the count. */
uint8_t chord_voice(const chord_harmony_t *h, const chord_part_t *part,
                    uint8_t out[CHORD_MAX_VOICES]);

#endif /* MR_CHORD_H */
