/*
 * mr_song.h - Song Patterns, Pattern Chaining, Live Recording & Live P-Locks (plan/05).
 *
 * Portable C11 (no malloc, no printf, integer-only). Sits above app_t so one
 * mr_song_t drives a single engine (FM-1) or dual scenes A & B in lockstep
 * (VST3, STM32H7).
 *
 * Timing: 48 PPQ (TRANSPORT_PPQ / 20: 1/16 = 12, 1/16T = 8, 1/4 = 48, 1 bar = 192).
 * Each chord event snapshots its exact resolved harmony (root, velocity, diatonic
 * reach inversion, tone count, and intervals[1..3]), so Casio, Fingered, Diatonic,
 * and Chord Memory voicings all replay identically.
 */
#ifndef MR_SONG_H
#define MR_SONG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app.h"
#include "chord.h"
#include "params.h"
#include "transport.h"

#ifndef MR_SONG_MAX_PATTERNS
#define MR_SONG_MAX_PATTERNS 16u /* FM-1 defines 8u */
#endif
#ifndef MR_SONG_PAT_EVENTS
#define MR_SONG_PAT_EVENTS 24u
#endif
#ifndef MR_SONG_PAT_LOCKS
#define MR_SONG_PAT_LOCKS 16u
#endif
#ifndef MR_SONG_CHAIN_MAX
#define MR_SONG_CHAIN_MAX 64u
#endif

#define MR_SONG_PPQ       48u
#define MR_SONG_TICK_DIV  (TRANSPORT_PPQ / MR_SONG_PPQ) /* 20 transport ticks per song tick */
#define MR_SONG_BAR_TICKS (4u * MR_SONG_PPQ)            /* 192 song ticks per 4/4 bar */
#define MR_SONG_MAX_BARS  16u
#define MR_SONG_BANK_VER  1u
#define MR_SONG_NO_PAT    0xFFu

/* SysEx commands (F0 7D 'M' 'R' <cmd> ... F7), chunked <= 595 B for FM-1's 1 KB cap. */
#define MR_SONG_SYSEX_PAT   0x05u
#define MR_SONG_SYSEX_CHAIN 0x06u
#define MR_SONG_SYSEX_CHUNK 512u
#define MR_SONG_PAT_BLOB_MAX (16u + MR_SONG_PAT_EVENTS * 11u + MR_SONG_PAT_LOCKS * 3u)
#define MR_SONG_CHAIN_BLOB_MAX (16u + MR_SONG_CHAIN_MAX * 2u)
#define MR_SONG_SYSEX_MSG_MAX (10u + (MR_SONG_SYSEX_CHUNK * 8u + 6u) / 7u)
#define MR_SONG_SYSEX_DUMP_MAX (MR_SONG_MAX_PATTERNS * MR_SONG_SYSEX_MSG_MAX + MR_SONG_SYSEX_MSG_MAX)

typedef enum {
    MR_SONG_OFF = 0,     /* live keyboard conducts midi-ranger */
    MR_SONG_PATTERN,     /* loops active_pat; queued_pat switches at pattern boundary */
    MR_SONG_CHAIN,       /* advances through bank.chain[]; deterministic with transport */
    MR_SONG_NUM_MODES
} mr_song_mode_t;

typedef enum {
    MR_SONG_REC_IDLE = 0,
    MR_SONG_REC_CUED,      /* waiting for next bar (playing) or first key (stopped) */
    MR_SONG_REC_RECORDING, /* capturing live chord changes */
} mr_song_rec_state_t;

typedef enum {
    MR_SONG_Q_OFF = 0,
    MR_SONG_Q_1_16,
    MR_SONG_Q_1_8,
    MR_SONG_Q_1_4,
    MR_SONG_Q_1_2,
    MR_SONG_Q_1_BAR,
    MR_SONG_NUM_QUANTS
} mr_song_quant_t;

/* Builder UI musical duration presets (song ticks at 48 PPQ). */
#define MR_SONG_NUM_DURS 10u
extern const uint16_t mr_song_dur_ticks[MR_SONG_NUM_DURS];
const char *mr_song_dur_name(uint8_t idx);
uint8_t mr_song_dur_nearest(uint16_t ticks);
const char *mr_song_quant_name(uint8_t q);

/* Preset bar lengths for Live Record / Pattern length (1, 2, 4, 8, 16 bars). */
#define MR_SONG_NUM_BAR_OPTS 5u
extern const uint8_t mr_song_bar_opts[MR_SONG_NUM_BAR_OPTS];

/* One snapshotted chord event inside a pattern (sorted by start, non-overlapping). */
typedef struct {
    uint16_t start; /* song ticks (48 PPQ) */
    uint16_t len;   /* song ticks (>= 1); gap before next event = rest */
    uint8_t root;   /* MIDI note 0..127 */
    uint8_t vel;    /* 1..127 */
    int8_t inv;     /* diatonic reach / inversion shift */
    uint8_t count;  /* 1..CHORD_MAX_VOICES */
    uint8_t iv[3];  /* intervals[1..3] above root (intervals[0] = 0) */
    uint8_t pad;
} mr_song_event_t;

/* One sparse core parameter lock on a pattern. */
typedef struct {
    uint16_t param_id; /* frozen ID from params.h */
    uint8_t value;     /* value index 0..d->count-1 */
    uint8_t pad;
} mr_song_lock_t;

typedef struct {
    uint16_t length;         /* pattern length in song ticks (default 4 bars = 768) */
    uint8_t event_count;     /* 0..MR_SONG_PAT_EVENTS */
    uint8_t lock_count;      /* 0..MR_SONG_PAT_LOCKS */
    uint16_t drum_mute_mask; /* FM-1: 11-bit 808 drum mute mask (when has_drum_mute) */
    uint8_t has_drum_mute;   /* 1: drum_mute_mask overrides FM-1 808 mutes while active */
    uint8_t pad;
    mr_song_event_t events[MR_SONG_PAT_EVENTS];
    mr_song_lock_t locks[MR_SONG_PAT_LOCKS];
} mr_song_pat_t;

typedef struct {
    uint8_t pat;     /* 0..MR_SONG_MAX_PATTERNS-1 */
    uint8_t repeats; /* 1..16 */
} mr_song_chain_step_t;

/* Serializable / persistent song bank (fits one 4 KB FM-1 sector when MAX_PATTERNS=8). */
typedef struct {
    uint8_t ver;
    uint8_t chain_len;    /* 0..MR_SONG_CHAIN_MAX */
    uint8_t chain_loop;   /* 1 = loop chain, 0 = one-shot */
    uint8_t solo_port;    /* 0 = Off, 1..APP_MAX_PORTS (default 1 = Out 1 / Internal) */
    uint8_t solo_ch;      /* 0..15 (default 6 = Ch 7 / Voice 7) */
    uint8_t rec_bars;     /* 1..MR_SONG_MAX_BARS (default 4) */
    uint8_t rec_quantize; /* mr_song_quant_t (default MR_SONG_Q_1_16) */
    uint8_t pad;
    mr_song_pat_t pats[MR_SONG_MAX_PATTERNS];
    mr_song_chain_step_t chain[MR_SONG_CHAIN_MAX];
} mr_song_bank_t;

/* Platform callbacks wired to 1 engine (FM-1) or 2 scenes (VST3, STM32).
 * The song only calls them from mr_song_tick (every other call just records what to do), so
 * a platform can bind its MIDI output around the tick and nothing the engine emits is lost. */
typedef struct {
    void *ctx;
    void (*set_harmony)(void *ctx, const chord_harmony_t *h); /* NULL/count 0 = rest */
    void (*release_harmony)(void *ctx);
    uint8_t (*get_param)(void *ctx, uint16_t id);       /* the Base Rig value */
    void (*set_param)(void *ctx, uint16_t id, uint8_t val); /* apply a lock's value */
    /* Optional (FM-1): apply/clear 808 drum mute override. May be NULL. */
    void (*set_drum_mute)(void *ctx, bool override_on, uint16_t mute_mask);
    /* Optional: put a lock's param back to the Base Rig (`base` = get_param's value when the
     * lock went on). NULL: set_param(id, base). Two scenes restore each their own base. */
    void (*restore_param)(void *ctx, uint16_t id, uint8_t base);
} mr_song_host_t;

typedef struct {
    mr_song_bank_t bank;
    mr_song_host_t host;

    /* Playback state */
    uint8_t mode;          /* mr_song_mode_t */
    uint8_t active_pat;    /* currently playing / selected pattern (0..MAX-1) */
    uint8_t queued_pat;    /* next pattern queued in Pattern mode, or MR_SONG_NO_PAT */
    uint8_t chain_pos;     /* current index into bank.chain[] */
    uint8_t chain_rep;     /* current repeat within chain_pos */
    bool playing_active;   /* true while song is actively outputting chords (keys -> Solo) */
    bool chain_done;       /* one-shot chain finished */
    bool dirty_eval;       /* bank edited: re-check the current chord on the next tick */
    bool was_tr_playing;
    /* Deferred work (host callbacks run only inside mr_song_tick): */
    bool release_pending;  /* release the song's harmony + locks (stop, mode Off, rec start) */
    bool locks_dirty;      /* a lock / pattern changed: diff the applied locks */
    bool relock;           /* the engine lost its locks (base edit, scene load): send them all again */
    bool reharm;           /* the engine lost its harmony (scene load): send the chord again */
    bool origin_pinned;    /* pat_origin_tr set by a take that just ended: keep it */
    bool rec_resync;       /* a take just began on the downbeat: record the chord already held */
    uint32_t pat_origin_tr; /* transport tick of current Pattern Loop cycle */
    uint32_t last_eval_tr;  /* last transport tick evaluated (detects host seeks) */
    uint16_t play_pos;      /* current song-tick offset inside active_pat (for UI playhead) */
    uint8_t applied_pat;    /* pattern whose P-locks are currently applied, or MR_SONG_NO_PAT */
    uint32_t applied_ev_uid;/* transport tick start of active event, or 0xFFFFFFFF = rest/none */
    mr_song_event_t applied_ev; /* the chord sent for it (count 0 = rest) */

    /* Shadow-restore P-Lock overlay (~64 bytes) */
    struct {
        uint16_t param_id;
        uint8_t base_val;
        uint8_t locked_val;
    } active_locks[MR_SONG_PAT_LOCKS];
    uint8_t active_lock_count;
    bool active_drum_override;
    uint16_t active_drum_mask;

    /* Live P-Lock arm state */
    bool plock_armed;
    uint8_t plock_pat;

    /* Live Recording state */
    uint8_t rec_state;       /* mr_song_rec_state_t */
    uint8_t rec_pat;         /* pattern being recorded */
    uint16_t rec_len_ticks;  /* target length in song ticks */
    uint32_t rec_origin_tr;  /* transport tick of bar 0 beat 0 of the take */
    uint32_t rec_seen_rev;   /* last app_harmony_rev() observed */
    int8_t rec_open_idx;     /* index into pat->events of currently held chord, or -1 */
    bool rec_wait_key;       /* cued while stopped: waiting for first chord */

    /* SysEx chunk assembly */
    struct {
        uint8_t buf[MR_SONG_PAT_BLOB_MAX > MR_SONG_CHAIN_BLOB_MAX ? MR_SONG_PAT_BLOB_MAX : MR_SONG_CHAIN_BLOB_MAX];
        uint16_t len;
        uint8_t cmd;
        uint8_t pat;
        uint8_t next;
    } rx;

    uint32_t rev;            /* bumped on every bank or playback-state change */
    uint8_t sysex_applied;   /* bumped on every completed Song SysEx message */
} mr_song_t;

/* ---- Lifecycle & Playback -------------------------------------------------- */

void mr_song_bank_defaults(mr_song_bank_t *b);
void mr_song_init(mr_song_t *s, const mr_song_host_t *host);
/* Replace the bank and stop (a project / preset load). */
void mr_song_load_bank(mr_song_t *s, const mr_song_bank_t *bank);
/* Replace the bank from an editor while playing on: the playing chord and locks follow the
 * new bank at the next tick. During a take the pattern being recorded keeps its own copy. */
void mr_song_update_bank(mr_song_t *s, const mr_song_bank_t *bank);

void mr_song_set_mode(mr_song_t *s, mr_song_mode_t mode);
void mr_song_select_pat(mr_song_t *s, uint8_t pat); /* immediate if stopped, queued if playing Pattern mode */
void mr_song_select_pat_now(mr_song_t *s, uint8_t pat);
/* Silence song & restore P-locks at the next tick (keeps mode: if the transport plays on, the
 * song picks up again right after, e.g. after a panic). */
void mr_song_stop(mr_song_t *s);

/* True when song/pattern is actively playing (and not recording) -> live keys route to Solo Voice/Thru. */
bool mr_song_is_solo_active(const mr_song_t *s);

/* Advance playback and live recording against `tr` at `now_us`. */
void mr_song_tick(mr_song_t *s, const transport_t *tr, uint32_t now_us);
/* Earliest µs deadline for the next chord event, rest, pattern switch, or rec end. */
bool mr_song_next_due(const mr_song_t *s, const transport_t *tr, uint32_t now_us, uint32_t *due_us);

/* ---- Live Recording -------------------------------------------------------- */

void mr_song_rec_start(mr_song_t *s, uint8_t pat, const transport_t *tr, uint32_t now_us, uint32_t harmony_rev);
void mr_song_rec_stop(mr_song_t *s, const transport_t *tr, uint32_t now_us, bool auto_play);
/* Feed live detector changes while recording; call right after app_tick(). */
void mr_song_rec_observe(mr_song_t *s, const chord_harmony_t *h, uint32_t harmony_rev,
                         uint32_t harmony_at_us, const transport_t *tr, uint32_t now_us);

/* ---- Builder API (Pattern & Chain Editing) --------------------------------- */

void mr_song_event_from_harmony(mr_song_event_t *ev, uint16_t start, uint16_t len, const chord_harmony_t *h);
void mr_song_event_to_harmony(const mr_song_event_t *ev, chord_harmony_t *h);
void mr_song_event_set_quality(mr_song_event_t *ev, uint8_t quality_idx);
uint8_t mr_song_event_quality(const mr_song_event_t *ev); /* 0..CHORD_QUALITY_COUNT-1 (best match) */

/* Insert/upsert an event into `pat` (sorted, clamps/trims overlaps). Returns index or -1 if full. */
int mr_song_pat_add_event(mr_song_t *s, uint8_t pat, const mr_song_event_t *ev);
/* Append right after the last event (auto-places start = prev end). Returns index or -1 if full/past end. */
int mr_song_pat_append_event(mr_song_t *s, uint8_t pat, uint16_t len, const chord_harmony_t *h);
bool mr_song_pat_update_event(mr_song_t *s, uint8_t pat, uint8_t idx, const mr_song_event_t *ev);
bool mr_song_pat_delete_event(mr_song_t *s, uint8_t pat, uint8_t idx);
void mr_song_pat_clear(mr_song_t *s, uint8_t pat);
void mr_song_pat_copy(mr_song_t *s, uint8_t src, uint8_t dst);
void mr_song_pat_set_length(mr_song_t *s, uint8_t pat, uint16_t length_ticks);

int mr_song_chain_add(mr_song_t *s, uint8_t pat, uint8_t repeats);
bool mr_song_chain_set(mr_song_t *s, uint8_t idx, uint8_t pat, uint8_t repeats);
bool mr_song_chain_delete(mr_song_t *s, uint8_t idx);
void mr_song_chain_clear(mr_song_t *s);
uint32_t mr_song_chain_total_ticks(const mr_song_bank_t *b);

/* ---- Live Parameter Locks -------------------------------------------------- */

/* True if `param_id` is a safe LIVE / PART / ENSEMBLE groove parameter. */
bool mr_song_is_lockable(uint16_t param_id);
void mr_song_plock_arm(mr_song_t *s, bool on, uint8_t pat);

/* Call before applying a user parameter edit.
 * - If plock_armed && lockable: records lock on plock_pat (and applies live if active), returns true.
 * - Otherwise: keeps active_locks[].base_val synced if currently overridden, returns false. */
bool mr_song_plock_intercept(mr_song_t *s, uint16_t param_id, uint8_t val);

/* Direct lock editing (Builder Lock Inspector). */
bool mr_song_lock_set(mr_song_t *s, uint8_t pat, uint16_t param_id, uint8_t val);
bool mr_song_lock_remove(mr_song_t *s, uint8_t pat, uint16_t param_id);
void mr_song_locks_clear(mr_song_t *s, uint8_t pat);
int mr_song_lock_find(const mr_song_pat_t *p, uint16_t param_id); /* -1 if absent */

/* FM-1 808 drum mute mask lock per pattern. */
void mr_song_lock_drum_mute(mr_song_t *s, uint8_t pat, bool enable, uint16_t mute_mask);

/* The Base Rig of a locked param was edited (the engine took the base value): send the
 * locks again at the next tick so they stay audible. */
void mr_song_relock(mr_song_t *s);
/* The engine was rebuilt (scene switch / load): its locks and harmony are gone. Forget them
 * without restoring and send them again at the next tick (bases re-read from the new rig). */
void mr_song_engine_reset(mr_song_t *s);
/* The lock value `param_id` has on the engine now, if a lock is applied. */
bool mr_song_locked_value(const mr_song_t *s, uint16_t param_id, uint8_t *val);

/* ---- Binary & Chunked SysEx Serialization ---------------------------------- */

size_t mr_song_write_pat(const mr_song_pat_t *p, uint8_t *buf, size_t cap);
bool mr_song_read_pat(mr_song_pat_t *p, const uint8_t *buf, size_t len);
size_t mr_song_write_chain(const mr_song_bank_t *b, uint8_t *buf, size_t cap);
bool mr_song_read_chain(mr_song_bank_t *b, const uint8_t *buf, size_t len);

/* Serialize full bank (non-empty patterns + chain) as chunked SysEx stream (<= 595 B/msg). */
size_t mr_song_to_sysex(const mr_song_bank_t *b, uint8_t *out, size_t cap);
/* Feed one complete SysEx frame (F0 ... F7). Returns true if it was a Song SysEx (cmd 05/06). */
bool mr_song_sysex_rx(mr_song_t *s, const uint8_t *msg, size_t len);

#endif /* MR_SONG_H */
