/*
 * transport.h - Musical time: tempo, playing/stopped, and position in ticks.
 *
 * The core's clock for anything rhythmic (arps, M4; ensemble patterns, M5;
 * MIDI clock out, M3). Position is in ticks of 1/TRANSPORT_PPQ quarter note
 * and advances with real time at the current tempo, playing or not: held
 * keys keep an arp going at tempo while the transport is stopped.
 *
 * The platform feeds it:
 *   - plug-ins: tempo + position from the host every block (transport_locate);
 *   - hardware: internal tempo now; later incoming MIDI clock (24 ppq).
 *
 * All times are core microseconds (hal_t.now_us), compared wrap-safely.
 * Integer only; 64-bit arithmetic keeps tempo math exact over long runs.
 */
#ifndef MR_TRANSPORT_H
#define MR_TRANSPORT_H

#include <stdbool.h>
#include <stdint.h>

#define TRANSPORT_PPQ 960u /* ticks per quarter: 1/64 triplets and 24-ppq MIDI clock divide it */

#define TRANSPORT_US_PER_QUARTER_MIN 60000u   /* 1000 BPM */
#define TRANSPORT_US_PER_QUARTER_MAX 6000000u /* 10 BPM   */
#define TRANSPORT_DEFAULT_US_PER_QUARTER 500000u /* 120 BPM */

typedef struct {
    uint32_t us_per_quarter; /* tempo, as in MIDI files: 500000 = 120 BPM */
    bool playing;            /* host/transport running (else free-running at tempo) */

    /* Position = anchor_ticks + (now - anchor_us) at this tempo, plus the
     * remainder `frac` (in 1/us_per_quarter of a tick) carried from the last
     * re-anchor so nothing drifts. */
    uint32_t anchor_us;
    uint32_t anchor_ticks;
    uint32_t frac;
} transport_t;

void transport_init(transport_t *t, uint32_t now_us);

/* Position in ticks at `now_us` (now_us must not be before the last anchor). */
uint32_t transport_ticks(const transport_t *t, uint32_t now_us);

/* Change tempo at `now_us`; the position stays continuous. Clamped to range. */
void transport_set_tempo(transport_t *t, uint32_t now_us, uint32_t us_per_quarter);

/* The position at `now_us` is `ticks` + frac16/65536 of a tick (e.g. the host's
 * timeline, which is rarely on a whole tick); playing or not. */
void transport_locate(transport_t *t, uint32_t now_us, uint32_t ticks, uint16_t frac16, bool playing);

/* Start/stop without moving: the position keeps advancing at tempo either way. */
void transport_set_playing(transport_t *t, bool playing);

/* When (µs) the position reaches `ticks`, at the current tempo. `ticks` at or
 * before the current position give a time at or before now. */
uint32_t transport_time_of(const transport_t *t, uint32_t ticks);

/* How long `ticks` last at the current tempo, in µs (rounded). */
uint32_t transport_duration_us(const transport_t *t, uint32_t ticks);

/* Call regularly: re-anchors so elapsed times stay short (and the µs clock's
 * wrap every ~71 min is harmless). */
void transport_tick(transport_t *t, uint32_t now_us);

#endif /* MR_TRANSPORT_H */
