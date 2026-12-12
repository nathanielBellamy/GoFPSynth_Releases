/*
 * app.h - Port assignment, routing and processing.
 *
 * A "port" is one physical 5-pin DIN socket. Every port is configured as
 * IN, OUT or OFF (subject to what the board can wire up - hal_t.port_caps),
 * so the box is an m-in x n-out router with m + n = number of ports.
 *
 * Each IN port has a route: a mask of OUT ports it feeds, plus whether its
 * notes go through the chord engine first. Several inputs may feed the same
 * output (merge); merging happens on whole-message boundaries.
 *
 * SysEx and merging: SysEx is streamed byte-by-byte, so while input A is
 * mid-SysEx on an output, other inputs' messages for that output wait in a
 * small per-output deferral queue and are replayed, in order, when the SysEx
 * ends. If the queue fills, note-offs win (see app.c). Real-time bytes are
 * legal inside SysEx and always pass immediately. A second SysEx that
 * collides with one in progress is dropped whole (SysEx is streamed, never
 * buffered). A SysEx that stalls for APP_SYSEX_TIMEOUT_MS is closed with
 * F7 so the output can't stay locked.
 *
 *   IN port --parser--> [chord engine] --+--> OUT port
 *                                        +--> OUT port ...
 */
#ifndef MR_APP_H
#define MR_APP_H

#include "chord.h"
#include "hal.h"
#include "midi_parser.h"
#include "transport.h"

/* Physical ports (R5). The plug-in uses 1 IN + 8 OUT, the STM32 box 4 IN x 8 OUT.
 * Masks are app_mask_t (16 bits); chord part n = port n. */
#ifndef APP_MAX_PORTS
#define APP_MAX_PORTS 16
#endif
typedef chord_mask_t app_mask_t; /* bit n = port n */
_Static_assert(APP_MAX_PORTS <= 8 * sizeof(app_mask_t), "a port mask must hold every port");

/* How many ports may be IN at once. Each input costs a parser and a chord
 * engine with per-output arp state. */
#ifndef APP_MAX_INPUTS
#define APP_MAX_INPUTS 4
#endif

/* Messages each output can hold back while another input is mid-SysEx. */
#ifndef APP_DEFER_DEPTH
#define APP_DEFER_DEPTH 16
#endif

#ifndef APP_SYSEX_TIMEOUT_MS
#define APP_SYSEX_TIMEOUT_MS 250
#endif

typedef enum {
    PORT_OFF = 0,
    PORT_IN = 1,
    PORT_OUT = 2,
} port_dir_t;

typedef struct {
    /* chord_enabled: bit n = the input drives Part n (its destinations decide where it
     * goes, plan/04). Otherwise (MIDI thru): bit n = send to port n (an OUT port). */
    app_mask_t out_mask;
    bool chord_enabled; /* run notes through the chord engine               */
} app_route_t;

/*
 * Destinations (plan/04): where each Part plays. A Part can have any number; two Parts may
 * share a (port, channel): each destination tracks the notes it holds, and a note-off goes
 * out only when no other destination on that (port, channel) still holds the note.
 */
#define APP_MAX_DESTS 128
#define APP_DEST_CH_PART 0xFFu /* channel: the Part's own (part.channel / out_channel / input's) */
#define APP_DEST_OCTAVE_MAX 3
#define APP_NO_PART 0xFFu
typedef struct {
    uint8_t part;    /* 0..CHORD_MAX_PARTS-1                            */
    uint8_t port;    /* an OUT port                                     */
    uint8_t channel; /* 0-15, or APP_DEST_CH_PART                      */
    int8_t octave;   /* -APP_DEST_OCTAVE_MAX..+APP_DEST_OCTAVE_MAX     */
} app_dest_t;

/* Incoming SysEx for us (settings, R4) is collected here, a message at a time; must hold
 * SETTINGS_SYSEX_MSG_MAX and the pattern chunks (settings.h checks). */
#define APP_SYSEX_IN_MAX 1200
/* Settings arrive in chunks (plan/04) and are assembled here: >= SETTINGS_MAX_BYTES. */
#define APP_SETTINGS_RX_MAX 2048
/* A pattern arriving by SysEx is assembled here (= SETTINGS_PATTERN_MAX_BYTES). */
#define APP_PATTERN_RX_MAX (3 + 5 + CHORD_PAT_MAX_STEPS * (2 + 7 + CHORD_MAX_VOICES * 4))

/* MIDI clock (M3): who is the master. */
typedef enum {
    CLOCK_THRU = 0, /* clock + transport pass through untouched (plug-ins: the host is master) */
    CLOCK_INTERNAL, /* we're the master: 24 ppq out at cfg.tempo; incoming Start/Stop drive us */
    CLOCK_FOLLOW,   /* slave to clock_in_port: tempo + position from its clock and SPP     */
} clock_mode_t;

#define CLOCK_TICKS_PER_CLOCK (TRANSPORT_PPQ / 24u) /* 40 */
#define CLOCK_TICKS_PER_SPP   (TRANSPORT_PPQ / 4u)  /* song position counts 16ths: 240 */

typedef struct {
    uint8_t dir[APP_MAX_PORTS];       /* port_dir_t for each physical port */
    app_route_t route[APP_MAX_PORTS]; /* used for ports whose dir is IN     */
    chord_config_t chord;             /* shared by every chord-enabled input; parts[n] = OUT port n */
    uint8_t clock_mode;               /* clock_mode_t                                      */
    uint8_t clock_in_port;            /* CLOCK_FOLLOW: the IN port with the master's clock  */
    app_mask_t clock_out_mask;        /* OUT ports that get clock/transport (any mode)       */
    uint32_t tempo_us_per_quarter;    /* CLOCK_INTERNAL tempo (500000 = 120 BPM)             */
    /* Recording (M13e) */
    uint8_t rec_source;               /* app_rec_source_t                                    */
    uint8_t rec_split;                /* Above split: keys at or above this note record       */
    uint8_t rec_auto;                 /* 1: a first recording runs until Rec, length to bars  */
    /* Destinations (plan/04): Part -> (port, channel, octave). */
    uint8_t dest_count;
    app_dest_t dest[APP_MAX_DESTS];
} app_config_t;

typedef struct {
    uint32_t rx_bytes;
    uint16_t tx_dropped;     /* messages never delivered (full TX queue, deferral overflow) */
    uint16_t deferred;       /* messages held back behind another input's SysEx, then sent */
    uint16_t sysex_dropped;  /* whole SysEx messages dropped because of a collision        */
    uint16_t sysex_timeouts; /* stalled SysEx streams closed with F7                        */
    uint16_t note_offs_lost; /* note-offs lost to deferral overflow: possible stuck notes   */
    uint8_t config_errors;   /* settings app_init had to correct (see app_init)            */
    uint16_t rec_notes_dropped; /* sequence notes recorded onto a full step (M13b)          */
    uint16_t patterns_dropped;  /* pattern SysEx transfers abandoned (chunk out of order, bad data) */
} app_stats_t;

/*
 * Pattern recording (M13a). One OUT port's part is armed; Rec runs it through
 *   idle --Rec--> cued --(next bar if the transport plays, else the first key)--> recording
 *   recording --(one pass of the part's pattern, or Rec)--> idle (the part plays it)
 *   idle --Rec, pattern not empty--> overdub --Rec--> idle
 * While cued / recording / overdubbing, the chord engines hold the harmony (the
 * other parts keep playing the last chord) and every key press is a trig: its
 * velocity is the accent, how long it's held the gate. The armed part plays it
 * live. Recording replaces the pattern; overdub merges into it (a trig on a step
 * replaces that step's). Undo swaps back the pattern from before the last
 * record / overdub / clear.
 */
/* What records (M13e). */
typedef enum {
    APP_REC_KEYS = 0,  /* every key records; the other parts hold the chord          */
    APP_REC_SPLIT,     /* keys >= rec_split record; keys below play chords live        */
    APP_REC_PART,      /* "freeze": what the armed part plays, one pass -> a Sequence  */
    APP_REC_NUM_SOURCES
} app_rec_source_t;
#define APP_REC_SPLIT_DEFAULT 60 /* C4 */

typedef enum {
    APP_REC_IDLE = 0,
    APP_REC_CUED,
    APP_REC_RECORDING,
    APP_REC_OVERDUB,
} app_rec_state_t;

#define APP_REC_OPEN_MAX 10 /* keys held at once while recording */

/* ---- instance state (fields are private to app.c) ----------------------- */

typedef struct app app_t;

typedef struct {
    app_t *app;   /* owning instance, for the chord engine's emit callback */
    uint8_t port; /* physical port this input reads */
    midi_parser_t parser;
    chord_engine_t chord;
} app_input_t;

/*
 * Per-output merge state.
 *
 * SysEx is forwarded byte-by-byte, so while one input streams SysEx to an
 * output (`sysex_owner`), nothing else may be written there or the SysEx is
 * corrupted. Other inputs' messages wait in `defer` (FIFO) and are flushed
 * by app_tick() once the SysEx ends. While anything is waiting, *all* new
 * non-real-time messages for the output queue behind it, preserving order.
 */
/*
 * Pitch bend per OUT port (M15). On a chord route the core owns the bend of each
 * port's part channel: what it sends is the player's bend + the vintage drift,
 * clamped. The drift is a smoothed random walk in Q15 of the part's depth: a new
 * random target every drift period, glided toward (one pole) every
 * APP_VINTAGE_UPDATE_US while the part has chord notes sounding, frozen while
 * it's silent; a note that starts from silence nudges it by up to +-1/4 depth.
 * Bend is only sent when the 14-bit value changes. One drift per Part (plan/04),
 * sent to each of its destinations, however many inputs feed it. Its random stream
 * is its own, from the part's seed (never the part's chance stream: drift timing
 * mustn't change note choices).
 */
#define APP_VINTAGE_UPDATE_US 20000u
#define APP_BEND_CENTRE 8192u
#define APP_BEND_NO_CHANNEL 0xFFu
typedef struct {
    uint16_t player;   /* the player's bend (APP_BEND_CENTRE if none)       */
    uint8_t ch;        /* the part's own channel now (for APP_DEST_CH_PART destinations) */
    uint8_t notes;     /* chord notes the part is sounding                  */
    bool armed;        /* drift updates scheduled (next_us is valid)        */
    uint8_t seeded;    /* part seed + 1 the stream was made from (0 = not yet) */
    int32_t pos, target; /* drift, Q15 of the depth (+-32767)               */
    uint32_t next_us;  /* next glide update                                 */
    uint32_t target_us; /* next new random target                           */
    uint32_t rng;      /* xorshift32                                        */
} app_bend_t;

typedef struct {
    uint8_t sysex_owner;  /* input port streaming SysEx here, or none          */
    app_mask_t sysex_reject; /* bit n: SysEx from IN port n is being dropped here */
    uint32_t sysex_last_us;
    uint8_t defer_count;
    midi_msg_t defer[APP_DEFER_DEPTH];
} app_output_t;

typedef struct {
    bool was_playing;     /* internal: last tick's transport state (to send Start/Stop) */
    uint32_t next_tick;   /* internal: transport tick of the next 0xF8 we send        */
    uint32_t last_us;     /* follow: time of the previous incoming clock              */
    uint32_t interval_us; /* follow: smoothed time between clocks                     */
    uint32_t pos;         /* follow: transport tick the next incoming clock stands for */
    uint8_t count;        /* follow: clocks seen (saturates)                          */
    uint32_t taps[4];     /* tap tempo: the last few taps                             */
    uint8_t tap_count;
} app_clock_state_t;

/*
 * One complete router/chord machine. Allocate it anywhere (statically on
 * firmware, one per plugin instance), then app_init() it. Don't move or copy
 * it after app_init(): the chord engines point into it.
 */
struct app {
    hal_t hal;
    app_config_t cfg;
    app_input_t in[APP_MAX_INPUTS];
    uint8_t in_count;
    int8_t port_input[APP_MAX_PORTS]; /* port -> index into in[], or -1 */
    app_output_t out[APP_MAX_PORTS];
    app_bend_t part_bend[CHORD_MAX_PARTS]; /* bend + drift per Part */
    /* Per destination (cfg.dest[d]): the notes it holds, the channel they're on, the bend sent. */
    uint8_t dest_held[APP_MAX_DESTS][MIDI_NOTE_COUNT / 8];
    uint8_t dest_ch[APP_MAX_DESTS];
    uint16_t dest_bend[APP_MAX_DESTS];
    uint8_t dest_bend_ch[APP_MAX_DESTS]; /* channel dest_bend is on, or APP_BEND_NO_CHANNEL */
    /* The part mixer (mute / solo / gain): parts that sounded at the last tick, and each part's
     * last note-on velocity before gain (to bring a held chord back on unmute). */
    uint16_t audible;
    uint8_t part_vel[CHORD_MAX_PARTS];
    transport_t transport;
    app_clock_state_t clock;
    struct {
        uint8_t buf[APP_SYSEX_IN_MAX];
        uint16_t len;
        uint8_t port;   /* the input it's arriving on               */
        bool active;    /* collecting (looks like ours so far)      */
    } sysex_in;
    uint8_t settings_applied; /* +1 each time settings arrive by SysEx: the board saves them */
    uint8_t patterns_applied; /* +1 each time a pattern arrives by SysEx (M13c)          */
    uint8_t cfg_rev;          /* +1 when the core changes its own config (auto length,
                               * freeze -> Sequence): platforms copy it back (M13e)    */
    struct {
        uint8_t buf[APP_SETTINGS_RX_MAX];
        uint16_t len;
        uint8_t next;  /* the chunk expected next (0 = none in progress) */
    } settings_rx;
#ifndef MR_NO_PART_PATTERNS
    struct {
        uint8_t buf[APP_PATTERN_RX_MAX];
        uint16_t len;
        uint8_t port;  /* the transfer in progress: its OUT port, */
        uint8_t next;  /* the chunk expected next (0 = none in progress) */
    } pattern_rx;
    /* Patterns (R9): not in the config, so settings changes don't copy or wipe them. */
    chord_pattern_t patterns[CHORD_MAX_PARTS]; /* per Part */
    chord_pattern_t undo;
    uint8_t undo_port;          /* the Part it belongs to; APP_NO_PART = nothing to undo */
    uint32_t pattern_rev;       /* +1 on every pattern change: platforms publish */
    struct {
        uint8_t state;          /* app_rec_state_t                         */
        uint8_t port;           /* armed Part, APP_NO_PART = none          */
        uint32_t start_tick;    /* cued (playing): when it starts; recording: pass start */
        struct {
            uint8_t note, in;   /* the key, and the input it came from    */
            uint8_t stored;     /* the note as stored (another chord: transposed back) */
            uint8_t step;
            uint32_t tick;      /* when it went down                       */
        } open[APP_REC_OPEN_MAX];
        uint8_t open_count;
        uint8_t source;         /* app_rec_source_t of this take (cfg.rec_source at Rec) */
        uint8_t taken[MIDI_NOTE_COUNT / 8]; /* split: keys only the recorder heard (their key-up too) */
        bool autolen;           /* cfg.rec_auto at Rec                                    */
        bool scratch;           /* recording into `buf` (auto length / freeze), copied in at the end */
        int32_t first_k;        /* auto length: the pattern step where the recording started */
        chord_pattern_t buf;
    } rec;
#endif /* MR_NO_PART_PATTERNS */
    app_stats_t stats;
};

/*
 * Default: port 0 is IN, every other port is OUT, port 0 drives all 16 Parts
 * through the chord engine. Ports the board doesn't have are dropped by
 * app_init(). Destinations: Part n plays OUT port n on its own channel
 * (app_default_dests).
 */
void app_default_config(const hal_t *hal, app_config_t *cfg);

/*
 * Apply a configuration. Invalid parts are corrected rather than rejected,
 * and each correction bumps stats.config_errors:
 *   - a direction the board can't do on that port -> PORT_OFF
 *   - more than APP_MAX_INPUTS inputs             -> extras become PORT_OFF
 *   - out_mask bits that aren't OUT ports         -> cleared
 */
void app_init(app_t *app, const hal_t *hal, const app_config_t *cfg);

/* The configuration in effect (after app_init's corrections). */
const app_config_t *app_config(const app_t *app);

/* The part mixer: bit p = Part p+1 sounds (not muted, and soloed if any part is). Gain 0 %
 * still counts as audible. The UIs use it to show parts silenced by someone's solo. */
uint16_t app_audible_parts(const app_config_t *cfg);

/*
 * Change how OUT port `port` voices chords (its chord part). Takes effect
 * immediately: notes the new voicing doesn't use are turned off, new ones on,
 * common tones keep sounding.
 */
void app_set_part(app_t *app, uint8_t part_index, const chord_part_t *part);
/* One destination per OUT port in cfg->dir: Part n -> port n, the Part's own channel. */
void app_default_dests(app_config_t *cfg);
/* New destinations (releases notes first, like app_apply_settings). */
void app_set_dests(app_t *app, const app_dest_t *dests, uint8_t count);

/* Editing a destination list (the plug-in's grid, the panel's Dest page). Pure list
 * operations: apply the result with app_set_dests. */
int app_dest_find(const app_dest_t *dests, uint8_t count, uint8_t part, uint8_t port, uint8_t channel); /* -1 */
/* Adds (part, port, channel, octave 0) or removes it. Returns true if it's there now; a
 * full list (APP_MAX_DESTS) can't add (returns false, unchanged). */
bool app_dest_toggle(app_dest_t *dests, uint8_t *count, uint8_t part, uint8_t port, uint8_t channel);
/* Moves an existing destination's octave by delta, clamped. False if it isn't there. */
bool app_dest_octave(app_dest_t *dests, uint8_t count, uint8_t part, uint8_t port, uint8_t channel, int delta);

/* Change the ensemble arp (pattern, deal, rate, ...). Running ensembles pick
 * it up at their next step. Ports join it with rhythm CHORD_RHYTHM_ENSEMBLE. */
void app_set_ensemble(app_t *app, const chord_ensemble_t *ens);

/*
 * Switch to new settings while running (e.g. received by SysEx, or a preset):
 * every chord note sounding is released first, then the new config applies.
 * The transport position and chord memory carry over.
 */
void app_apply_settings(app_t *app, const app_config_t *cfg);

/* Feed one received byte from a physical port. Ignored unless it's an IN port. */
void app_feed(app_t *app, uint8_t port, uint8_t byte);

/* Call every main-loop pass (or, in a plug-in, at least at every app_next_due). */
void app_tick(app_t *app);

/*
 * The earliest µs time at which app_tick() has something to do (a chord
 * settling, a SysEx timing out, deferred messages to flush). Returns false if
 * nothing is scheduled. Lets block-based hosts tick at exactly the right
 * sample instead of polling.
 */
bool app_next_due(const app_t *app, uint32_t *due_us);

/* Musical time (see transport.h). The platform feeds tempo and, when it knows
 * it (a host's timeline, MIDI clock), the position; the core free-runs between. */
void app_set_tempo(app_t *app, uint32_t us_per_quarter);
void app_locate(app_t *app, uint32_t ticks, uint16_t frac16, bool playing);
void app_set_playing(app_t *app, bool playing); /* start/stop without moving */
const transport_t *app_transport(const app_t *app);

/* Tap tempo: call on each tap (a button, a pad). From the second tap the tempo is
 * the average of the last up to 3 intervals; a gap over 2 s starts over. Sets the
 * internal tempo (cfg.tempo_us_per_quarter) and the transport. Returns it. */
uint32_t app_tap_tempo(app_t *app);

/* Fill (M14): held = Fill / Not fill trig conditions flip. Performance state, not
 * config (never saved). Every input's engine. */
void app_set_fill(app_t *app, bool on);

/* Chord memory (input 0's engine), e.g. to save and restore with a preset. */
/* The harmony the first chord input plays now (count 0 = silence): for displays. */
const chord_harmony_t *app_harmony(const app_t *app);
uint32_t app_harmony_rev(const app_t *app);
uint32_t app_harmony_at_us(const app_t *app);
const chord_shape_t *app_memory(const app_t *app);
void app_set_memory(app_t *app, const chord_shape_t *shape); /* every input */

/* Song Engine direct harmony injection (plan/05): drives every chord-enabled input. */
void app_set_song_harmony(app_t *app, const chord_harmony_t *h);
void app_release_song(app_t *app);

const app_stats_t *app_stats(const app_t *app);

/* Like app_init, but the patterns (and the transport) carry over: a platform's
 * panic or routing change. app_init starts with empty patterns. */
void app_restart(app_t *app, const hal_t *hal, const app_config_t *cfg);

#ifndef MR_NO_PART_PATTERNS
/* ---- patterns (M13, R9) ---- */

const chord_pattern_t *app_pattern(const app_t *app, uint8_t port);
void app_set_pattern(app_t *app, uint8_t port, const chord_pattern_t *pat); /* e.g. from a project */
/* Click a step (VST3 grid, panel button): a trig there goes, an empty step gets one
 * (accent 100, the part's gate, on the step). */
void app_toggle_step(app_t *app, uint8_t port, uint8_t step);
/* The step port's pattern is playing now (false: not on the pattern clock / silent). */
bool app_pattern_pos(const app_t *app, uint8_t port, uint8_t *step);
uint32_t app_pattern_rev(const app_t *app);

/* Recording: arm one OUT port (0 = none), press Rec, undo, clear the armed one. */
void app_rec_arm(app_t *app, uint8_t port);
void app_rec_press(app_t *app);
void app_rec_undo(app_t *app);
void app_rec_clear(app_t *app);
app_rec_state_t app_rec_state(const app_t *app, uint8_t *armed_port);
#endif /* MR_NO_PART_PATTERNS */

#endif /* MR_APP_H */
