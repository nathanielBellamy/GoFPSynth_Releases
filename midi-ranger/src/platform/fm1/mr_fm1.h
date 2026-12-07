/*
 * mr_fm1.h - Runs the midi-ranger core as the conductor of an M-VAVE FM-1.
 *
 * The FM-1 firmware we build on (M-VAVE's FM1 Open V14) is already an 8-track
 * multitimbral synth: each track has its own sound (DX7, 303, 808, PSG, pluck,
 * sampler) and, in the PLAY role, listens on its own MIDI channel. midi-ranger
 * sits in front of it: everything you play (the FM-1's own keys, TRS/DIN, USB
 * and BLE MIDI) goes into the core, and the core's 8 parts come out on 8 MIDI
 * channels, straight into the FM-1's engine (and/or out to USB / BLE synths).
 * By default part n plays the track that listens on its channel: FM1 Open's
 * own track channels, so nothing on the FM-1 needs changing: parts 1..7 ->
 * channels 1..7 -> tracks 1..7, part 8 -> channel 10 -> track 8.
 *
 * Plain C with no FM-1 SDK, like src/platform/plugin: the SDK glue
 * (glue/mr_fm1_glue.c) only forwards calls, and all of this is host-tested.
 *
 * Ports. Core port 0 is the one IN port: every source is merged into it, a
 * whole message at a time (the FM-1 delivers complete messages, so nothing
 * interleaves mid-message). The OUT ports (plan/04): 1 = Internal (the FM-1's
 * own engine: its tracks, picked by channel), 2 = USB MIDI out, 3 = BLE MIDI out
 * (outboard synths). Each part plays on its destinations (port, channel,
 * octave). The plug-in's Out 1..3 are these, so "Export for board..." files
 * apply as they are (destinations on Out 4..8 are dropped).
 *
 * Tasks. The FM-1 has a MIDI routing task and a control task:
 *   mr_fm1_midi_in()  routing task (lock-free SPSC queue into the control task)
 *   everything else   control task
 */
#ifndef MR_FM1_H
#define MR_FM1_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app.h"

#define MR_FM1_TRACKS 8       /* the FM-1's tracks: 7 synth voices + 1 drum machine */
#define MR_FM1_SYNTH_VOICES 7 /* tracks 0..6: dedicated synth voices (DX7, 303, PSG, Pluck) */
#define MR_FM1_DRUM_TRACK 7   /* track 7 (channel 10): dedicated 11-voice 808 drum machine */
#define MR_FM1_IN_PORT 0
#define MR_FM1_PORT_INTERNAL 1 /* the FM-1's own engine: its tracks, picked by channel */
#define MR_FM1_PORT_USB 2      /* USB MIDI out */
#define MR_FM1_PORT_BLE 3      /* Bluetooth MIDI out */
#define MR_FM1_OUT_PORTS 3     /* ports 1..3 */
#define MR_FM1_OMNI 16 /* conductor channel: every channel */

/* The default synth ensemble: parts 0..6 play synth voices 0..6 (tracks 1..7).
 * Track 8 (channel 10) is the dedicated 808 drum machine, sequenced on the FM-1. */
enum {
    MR_FM1_BASS_1 = 0, MR_FM1_BASS_2, MR_FM1_PAD_1, MR_FM1_PAD_2,
    MR_FM1_LEAD_1, MR_FM1_LEAD_2, MR_FM1_PLUCK_1
};

/* Where a message came from. 0..2 are the FM-1 SDK's FM1_MIDI_DIN/USB/BLE. */
enum { MR_FM1_SRC_DIN = 0, MR_FM1_SRC_USB = 1, MR_FM1_SRC_BLE = 2, MR_FM1_SRC_KEYS = 3 };

/* Messages queued from the routing task (power of two). */
#define MR_FM1_QUEUE 256u
/* Conductor-track notes queued from the audio interrupt (power of two). */
#define MR_FM1_SEQ_QUEUE 64u
#define MR_FM1_SEQ_RELEASE 0xFFu /* mr_fm1_seq_note "note": release everything it holds */
/* Code that runs in the FM-1's audio interrupt must sit in RAM (FM1_AUDIO_CODE); the
 * FM-1 build defines this before compiling mr_fm1.c (stage.sh's unity.inc). */
#ifndef MR_FM1_AUDIO_CODE
#define MR_FM1_AUDIO_CODE
#endif
/* FM1 Open hands over SysEx frames of at most 1024 bytes. */
#define MR_FM1_SYSEX_MAX 1024u

/* Memory barrier between the routing and control tasks (FM1 Open uses `csync`
 * on the PI32 CPU). */
#ifndef MR_FM1_BARRIER
#if defined(__GCC_PI32V2__) && !defined(FM1_HOST_TEST)
#define MR_FM1_BARRIER() __asm__ volatile("csync" ::: "memory")
#else
#define MR_FM1_BARRIER() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#endif
#endif

/* FM1 Open's default input channel of track t (0-based; its groove_channel). */
static inline uint8_t mr_fm1_track_channel(uint8_t track) { return track == 7 ? 9 : track; }

/* What the adapter needs from the FM-1 (the glue implements it on the SDK). */
typedef struct {
    void *ctx;
    /* Microseconds, wrapping at 2^32 (R2). */
    uint32_t (*now_us)(void *ctx);
    /* Play a complete short channel message on the FM-1's own engine (the
     * track(s) listening on its channel). Control task. False = queue full. */
    bool (*post)(void *ctx, const uint8_t *msg, uint8_t len);
    /* Send a complete short message out of a MIDI link (MR_FM1_SRC_USB / _BLE; the
     * SDK's fm1_midi_send_port). 0 = queued, -1 = offline, -2 = full. Control task.
     * NULL: no MIDI out (USB / BLE destinations stay silent). */
    int (*send)(void *ctx, uint8_t link, const uint8_t *msg, uint8_t len);
    /* The links that can send now: bit MR_FM1_SRC_* (fm1_midi_ready_ports). May be NULL. */
    unsigned (*ready)(void *ctx);
} mr_fm1_board_t;

typedef struct {
    uint32_t in_messages;  /* messages fed to the core */
    uint32_t passed;       /* not for the conductor: left to the FM-1 */
    uint32_t queue_full;   /* routing-task messages lost: the queue was full */
    uint32_t sysex_busy;   /* our SysEx dropped: the previous one wasn't applied yet */
    uint32_t post_failed;  /* engine queue full: message lost (the core counts it too) */
    uint32_t not_posted;   /* system / SysEx output: the engine has no use for it (yet) */
    uint32_t send_failed;  /* USB / BLE out offline or full (that channel gets an all-notes-off) */
    uint32_t seq_full;     /* conductor-track notes lost: the queue was full */
} mr_fm1_stats_t;

typedef struct {
    app_t app;
    mr_fm1_board_t board;
    hal_t hal;

    /* Channel the conductor listens to (0-15) or MR_FM1_OMNI. Messages on
     * other channels pass straight to the FM-1, so its tracks can still be
     * played directly. The FM-1's own keys always go to the conductor. */
    uint8_t conductor_channel;

    /* Routing task -> control task: one short message per slot. */
    struct {
        uint32_t data[MR_FM1_QUEUE]; /* status | d1 << 8 | d2 << 16 | len << 24 */
        volatile uint32_t write;     /* producer only */
        volatile uint32_t read;      /* consumer only */
    } queue;

    /* One SysEx frame waiting for the control task (ours only). */
    uint8_t sysex[MR_FM1_SYSEX_MAX];
    uint16_t sysex_len; /* 0 = slot free */

    uint16_t bpm; /* last tempo from the FM-1 (mr_fm1_set_bpm), 0 = none yet */

    /* Bypass (the ARP button held): midi-ranger lets everything through to the FM-1. */
    bool bypass;
    /* The part the panel edits ("edit.part", 0-based). */
    uint8_t edit_part;

    /* Conductor track (sequencing midi-ranger): notes FM1 Open's sequencer plays on one
     * track, audio interrupt -> control task. note | velocity << 8 (0 = off). */
    struct {
        uint16_t data[MR_FM1_SEQ_QUEUE];
        volatile uint32_t write; /* producer (audio) only */
        volatile uint32_t read;  /* consumer only */
    } seq;
    uint8_t seq_held[16]; /* conductor-track notes the core holds: bit n of [n / 8] */

    /* Notes we've turned on and not off, per OUT port (1..3): bit n of sounding[port - 1][ch][n/8]. */
    uint8_t sounding[MR_FM1_OUT_PORTS][16][16];
    /* USB / BLE: channels that lost a message (or the link) and get an all-notes-off
     * when the link can take it; the links ready at the last poll. */
    uint16_t recover[MR_FM1_OUT_PORTS];
    unsigned ready;

    mr_fm1_stats_t stats;
} mr_fm1_t;

/* Default config for the FM-1: port 0 IN -> all 16 parts, chords on, parts 1..7 ->
 * Internal on synth voices 1..7 (channels 1..7), 8..16 nowhere (available for USB/BLE),
 * the 7-voice synth ensemble (MR_FM1_BASS_1..MR_FM1_PLUCK_1), internal clock started
 * and stopped by the FM-1's PLAY. Track 8 (channel 10) is the 808 drum machine. */
void mr_fm1_default_config(app_config_t *cfg);

/* cfg NULL = the defaults. */
void mr_fm1_init(mr_fm1_t *f, const mr_fm1_board_t *board, const app_config_t *cfg);

/* The FM-1's tempo (control task; the glue polls it). */
void mr_fm1_set_bpm(mr_fm1_t *f, uint16_t bpm);

/*
 * Input. Each returns true when midi-ranger took the message, false when the
 * caller should hand it to the FM-1 as usual (another channel than the
 * conductor's, clock for the FM-1's sequencer, someone else's SysEx).
 * Real-time messages go to both: the core sees them (PLAY/STOP, Follow clock)
 * and the functions still return false so the FM-1's sequencer gets them too.
 */
bool mr_fm1_midi_in(mr_fm1_t *f, uint8_t source, const uint8_t *msg, size_t len); /* routing task */
bool mr_fm1_key(mr_fm1_t *f, const uint8_t *msg, size_t len);                    /* control task */
bool mr_fm1_sysex(mr_fm1_t *f, const uint8_t *msg, size_t len);                  /* control task */

/* Control task, as often as possible: drains the queue, runs the core. */
void mr_fm1_poll(mr_fm1_t *f);

/* Turn off every note we've played (e.g. before switching midi-ranger off). */
void mr_fm1_all_notes_off(mr_fm1_t *f);

/* Bypass on: the core restarts (nothing held, nothing sounding) and every input is left
 * to the FM-1 until bypass goes off. Patterns and settings stay. Control task. */
void mr_fm1_set_bypass(mr_fm1_t *f, bool on);

/* A note FM1 Open's sequencer plays on the conductor track (velocity 0 = off), or
 * MR_FM1_SEQ_RELEASE when that track resets (Stop). Audio interrupt: queues only. */
/* Everything off: the core restarts (keeps settings + patterns), our notes are released. */
void mr_fm1_panic(mr_fm1_t *f);

MR_FM1_AUDIO_CODE bool mr_fm1_seq_note(mr_fm1_t *f, uint8_t note, uint8_t velocity);

/* Release what the conductor track holds now (control task; e.g. it stops being the
 * conductor). */
void mr_fm1_seq_release(mr_fm1_t *f);

/* Parameters (R6) for the panel: the core's, plus the platform ones the FM-1 owns
 * ("edit.part", "bypass"). */
uint8_t mr_fm1_param_get(const mr_fm1_t *f, uint16_t id);
void mr_fm1_param_set(mr_fm1_t *f, uint16_t id, uint8_t index);

/* Destinations (the panel's Dest page): app_dest_toggle / app_dest_octave applied
 * with app_set_dests (sounding notes are released first). Control task. */
void mr_fm1_dest_toggle(mr_fm1_t *f, uint8_t part, uint8_t port, uint8_t channel);
void mr_fm1_dest_octave(mr_fm1_t *f, uint8_t part, uint8_t port, uint8_t channel, int delta);
/* "Internal", "USB", "BLE"; 0 for any other port. */
size_t mr_fm1_port_name(uint8_t port, char *buf, size_t cap);

#endif /* MR_FM1_H */
