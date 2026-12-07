/*
 * gf_nudge.h - Part nudge: a part's MIDI arrives "part.nudge" late (0..GF_NUDGE_MAX), to the
 * sample. Nudge one part a little and the others not: a flam, a strum across parts.
 *
 * Delay only. The synths can't see a host's recorded notes coming (no lookahead, no reported
 * latency: user 2026-11-28), so a part can't play early; nudge the others late instead. (Formula
 * Drum's voices can start early because its own sequencer runs ahead; this is not that.)
 *
 * An engine owns one gf_nudge_t. Its note_on / note_off / cc / bend / pressure first ask
 * gf_nudge_defer(): true = queued (return), false = do it now. Its render() runs the queue:
 *
 *     while (frames) {
 *         uint32_t n = gf_nudge_run(&s->nudge, &my_engine, s, frames); // due messages, replayed
 *         render_frames(s, l, r, n);                                     // up to the next one
 *         gf_nudge_advance(&s->nudge, n);
 *         l += n, r += n, frames -= n;
 *     }
 *
 * Replayed messages go back in through the engine's own entry points (gf_midi_to_part), which
 * gf_nudge_defer lets through while replaying. Everything a part receives is delayed alike, in
 * order (a pedal stays after its note-on, an all-notes-off after the notes), even across a
 * change of the part's nudge. A part at 0 with nothing queued costs one check. Portable C11,
 * no malloc, no float.
 */
#ifndef GF_NUDGE_H
#define GF_NUDGE_H

#include <stdbool.h>
#include <stdint.h>

#include "gf_engine.h"

#define GF_NUDGE_MAX 0.05f /* part.nudge: seconds */
#ifndef GF_NUDGE_Q
#define GF_NUDGE_Q 256 /* queued messages, all parts (full: the oldest plays at once) */
#endif

typedef struct {
    uint32_t due; /* sample clock */
    uint8_t part, status, d1, d2;
} gf_nudge_ev_t;

typedef struct {
    gf_nudge_ev_t q[GF_NUDGE_Q]; /* in arrival order */
    uint16_t n;
    uint16_t busy; /* parts with messages queued */
    bool replaying;
    uint32_t now;  /* samples rendered (wraps) */
    uint32_t delay[GF_PARTS];
} gf_nudge_t;

/* Empty queue, every part at 0. */
void gf_nudge_init(gf_nudge_t *q);
/* A part's nudge, samples. */
void gf_nudge_set(gf_nudge_t *q, uint8_t part, uint32_t samples);
/* Queue a channel message for `part` (status's channel ignored) if it's nudged or has messages
 * waiting; false: the caller handles it now. */
bool gf_nudge_defer(gf_nudge_t *q, const synth_engine_t *eng, void *st, uint8_t part, uint8_t status, uint8_t d1,
                    uint8_t d2);
/* Forget what's queued (everything off), or one part's (the part disabled). */
void gf_nudge_clear(gf_nudge_t *q);
void gf_nudge_drop(gf_nudge_t *q, uint8_t part);
/* Replays the messages due now; returns how many frames (1..frames) to render before the next
 * one is due (frames if none). */
uint32_t gf_nudge_run(gf_nudge_t *q, const synth_engine_t *eng, void *st, uint32_t frames);
static inline void gf_nudge_advance(gf_nudge_t *q, uint32_t frames) { q->now += frames; }

#endif /* GF_NUDGE_H */
