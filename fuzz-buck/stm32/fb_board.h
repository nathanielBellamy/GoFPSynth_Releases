/*
 * fb_board.h - Fuzz Buck on a board (plan S6): the portable part of the firmware, host-tested.
 *
 *   main loop                       audio interrupt (DMA half / full: 64 frames)
 *   ---------                       ----------------------------------------------
 *   midi-ranger (app_t) -> port 1 --> fb_board_midi() --queue--> fb_board_render(): drain the queue
 *   MIDI IN bytes ---------------> fb_board_rx_byte()            into engine A/B, render, then
 *                                  (a .syx from the plug-in's    fb_board_block_done(load): the
 *                                   SAVE -> a preset / scene)    governor splits the voice pool
 *
 * Single-engine mode (fb_board_init): one engine, backwards-compatible with all S6 callers.
 * Dual-engine Scenes mode (fb_board_init_dual): Scene A + Scene B run in parallel, sharing one
 * governed hardware voice pool (total <= FB_CHAINS), splitting new direct notes by xfade, actively
 * migrating held notes A <-> B as xfade moves, and accepting side-tagged arp notes from parallel
 * midi-ranger instances.
 *
 * The queue is single producer (main loop), single consumer (the interrupt), lock-free. The
 * governor drops voices, not audio: a block over 85 % of its time lowers the chain limit by 2;
 * a second of blocks under 60 % raises it by 1. Parts listen on MIDI channels like the plug-in's
 * "Channels" mode (Part n = channel n by default; a preset can change that), and only enabled
 * parts play (Parts 1, 2 by default). The mixer by MIDI: CC 102..107 (gf_midi.h, docs/midi.md).
 */
#ifndef FB_BOARD_H
#define FB_BOARD_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app.h"
#include "fb_engine.h"
#include "gf_midi.h"
#include "gf_preset.h"

#define FB_BOARD_QUEUE 256 /* messages: power of 2 */
#define FB_BOARD_MAX_HELD 32
#define FB_BOARD_XFADE_MAX 65535u

typedef enum {
    FB_BOARD_ROUTE_SHARED = 0, /* direct keys: voice-stealing split & active migration across A/B */
    FB_BOARD_ROUTE_A = 1,      /* routed directly to Scene A (e.g. parallel midi-ranger A) */
    FB_BOARD_ROUTE_B = 2,      /* routed directly to Scene B (e.g. parallel midi-ranger B) */
} fb_board_route_t;

typedef struct {
    uint8_t data[3];
    uint8_t len;
    uint8_t route;
} fb_board_msg_t;

typedef struct {
    uint8_t ch;
    uint8_t note;
    uint8_t vel;
    uint8_t side; /* 0 = A, 1 = B; bit 7 set = re-trigger on next block after scene swap */
} fb_board_held_t;

typedef struct {
    float load_hi, load_lo; /* thresholds: 0.85, 0.60 */
    uint32_t calm_blocks;   /* blocks under load_lo before raising: 1 s */
    uint32_t calm;
    uint8_t min;            /* never below (4 chains) */
} fb_governor_t;

typedef struct {
    void *st;                    /* Scene A engine state (fb_engine.state_size bytes) */
    void *st_b;                  /* Scene B engine state (NULL in single-engine mode) */
    uint8_t channel[GF_PARTS];   /* Scene A MIDI channel per part, 16 = off */
    uint8_t channel_b[GF_PARTS]; /* Scene B MIDI channel per part, 16 = off */
    fb_board_msg_t queue[FB_BOARD_QUEUE];
    atomic_uint head, tail;
    fb_governor_t gov;
    gf_preset_rx_t rx;
    gf_mix_memory_t mix;   /* Scene A CC 105 / 107 (UNSOLO / UNMUTE, recall) */
    gf_mix_memory_t mix_b; /* Scene B CC 105 / 107 */
    atomic_uint clock_ticks;
    atomic_uint clock_usq;
    /* Dual-engine Scenes state */
    atomic_uint xfade_q16; /* 0..65535 (0.0 = 100% A, 65535 = 100% B) */
    uint32_t last_xfade_q16;
    uint16_t pool_max;     /* hardware ceiling (default FB_CHAINS) */
    uint16_t total_limit;  /* governed total chains across A + B */
    float sample_rate;
    float mono_err;
    fb_board_held_t held[FB_BOARD_MAX_HELD];
    uint8_t n_held;
    uint32_t idle_frames[2];
    /* SysEx slot selector watcher: F0 7D 'G' 'F' 04 <slot> F7 */
    uint8_t slot_buf[8];
    uint8_t slot_len;
    bool slot_watch;
    uint8_t syx_slot;
    bool syx_slot_set;
    /* for gdb */
    uint32_t dropped, blocks, late_blocks, presets;
    float load, load_max;
} fb_board_t;

void fb_board_init(fb_board_t *b, void *st, float rate);
void fb_board_init_dual(fb_board_t *b, void *st_a, void *st_b, float rate);

/* Dual-engine Scenes: crossfader 0.0 (A) .. 1.0 (B). Safe from main loop (atomic). */
void fb_board_set_xfade(fb_board_t *b, float xfade);
float fb_board_xfade(const fb_board_t *b);
/* Override combined hardware voice pool ceiling (for host tests; default FB_CHAINS). */
void fb_board_set_pool(fb_board_t *b, uint16_t max_chains);

/* Main loop: shared/direct message (voice-split in dual mode; engine 0 in single mode). */
bool fb_board_midi(fb_board_t *b, const uint8_t *msg, uint8_t len);
/* Main loop: message addressed directly to Scene A (0) or Scene B (1) (e.g. parallel arp). */
bool fb_board_midi_side(fb_board_t *b, uint8_t side, const uint8_t *msg, uint8_t len);

/* Main loop: midi-ranger's transport (its position in TRANSPORT_PPQ ticks, its tempo), for the
 * engine's beat-synced LFOs. Call it every pass; the next block picks it up. */
void fb_board_clock(fb_board_t *b, uint32_t ticks, uint32_t us_per_quarter);

/* Audio interrupt: take the queued messages, render n frames. */
void fb_board_render(fb_board_t *b, float *l, float *r, uint32_t n);
/* Audio interrupt, after render: the block took `load` of its time (cycles used / available). */
void fb_board_block_done(fb_board_t *b, float load);

/* Main loop: feed one MIDI IN byte into the SysEx receiver.
 * Handles F0 7D 'G' 'F' 04 <slot> F7 (updates b->syx_slot / b->syx_slot_set) and
 * F0 7D 'G' 'F' 03 ... F7 (writes decoded preset blob into `blob` and returns byte length > 0). */
size_t fb_board_rx_byte(fb_board_t *b, uint8_t byte, uint8_t *blob, size_t blob_cap);

/* Main loop (with audio IRQ masked): apply a decoded preset blob to `side` (0 = A, 1 = B).
 * Returns 2 if the blob included midi-ranger settings, 1 if applied without, 0 on error. */
int fb_board_apply_blob(fb_board_t *b, uint8_t side, const uint8_t *blob, size_t n, app_config_t *ranger,
                        bool *ranger_on);

/* Main loop (with audio IRQ masked): snapshot `side` (0 = A, 1 = B) into a preset blob. */
size_t fb_board_capture_blob(const fb_board_t *b, uint8_t side, const app_config_t *ranger, bool ranger_on,
                             uint8_t *blob, size_t blob_cap);

/* Backwards-compatible S6 helper: receive one MIDI IN byte and apply completed presets to side 0. */
int fb_board_sysex(fb_board_t *b, uint8_t byte, uint8_t *blob, app_config_t *ranger, bool *ranger_on);

/* Inspect held direct note counts on A and B (host tests / gdb). */
void fb_board_held_counts(const fb_board_t *b, uint32_t *count_a, uint32_t *count_b);

#endif /* FB_BOARD_H */
