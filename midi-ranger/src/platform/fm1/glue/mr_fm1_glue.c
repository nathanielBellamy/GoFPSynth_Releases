/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 *
 * mr_fm1_glue.c - Connects the midi-ranger FM-1 adapter (mr_fm1.c) to FM1 Open.
 * Kept tiny on purpose: everything testable lives in mr_fm1.c.
 */
#include "fm1.h"
#include "instrument.h"
#include "mr_fm1.h"
#include "mr_fm1_glue.h"

static mr_fm1_t glue_mr; /* ~50 KB of internal SRAM */
static uint8_t started;

/* The core's clock: FM1 Open's millisecond clock (the audio timer), the same on the
 * FM-1, the host tests and the browser build. ms * 1000 stays continuous across the
 * uint32 wrap (each step adds 1000 mod 2^32). Not fm1_device_ticks() / fm1_device_clock():
 * nothing in FM1 Open uses that pair, and on the FM-1 it ran far slower than real time
 * (F1c, 2026-11-29: arps crawled, tempo and PLAY did nothing audible). */
static uint32_t glue_now_us(void *ctx)
{
    (void)ctx;
    return fm1_millis() * 1000u;
}

static bool glue_post(void *ctx, const uint8_t *msg, uint8_t len)
{
    (void)ctx;
    return groove_midi_local_direct(msg, len) == 0;
}

static int glue_send(void *ctx, uint8_t link, const uint8_t *msg, uint8_t len)
{
    (void)ctx;
    return fm1_midi_send_port(link, msg, len);
}

static unsigned glue_ready(void *ctx)
{
    (void)ctx;
    return fm1_midi_ready_ports();
}

static void start(void)
{
    if (started) return;
    const mr_fm1_board_t board = {0, glue_now_us, glue_post, glue_send, glue_ready, NULL}; /* fm1_ui sets drum_mute */
    mr_fm1_init(&glue_mr, &board, NULL);
    MR_FM1_BARRIER(); /* the routing task reads `started`, then uses `glue_mr` */
    started = 1;
}

int mr_fm1_glue_midi_in(unsigned source, const uint8_t *message, size_t bytes)
{
    if (!started) return 0; /* before the first control poll: FM-1 as usual */
    if (!mr_fm1_midi_in(&glue_mr, (uint8_t)source, message, bytes)) return 0;
    fm1_control_request(); /* play it now, not at the next scheduled control pass */
    return 1;
}

int mr_fm1_glue_local(const uint8_t *message, size_t bytes)
{
    if (!started) return 0;
    return mr_fm1_key(&glue_mr, message, bytes);
}

int mr_fm1_glue_sysex(const uint8_t *message, size_t bytes)
{
    if (!started) return 0;
    if (!mr_fm1_sysex(&glue_mr, message, bytes)) return 0;
    fm1_control_request();
    return 1;
}

mr_fm1_t *mr_fm1_glue(void)
{
    start();
    return &glue_mr;
}

void mr_fm1_glue_poll(void)
{
    static uint32_t tempo_at;
    start();
    /* One tempo: the FM-1's (its TEMPO control, tap, or MIDI clock lock). */
    uint32_t now = fm1_millis();
    if (now - tempo_at >= 50u) {
        struct groove_view view;
        tempo_at = now;
        groove_get_view(0, 0, &view);
        mr_fm1_set_bpm(&glue_mr, view.tempo);
    }
    mr_fm1_poll(&glue_mr);
}

#ifdef FM1_HOST_TEST
/* Host tests: start over (a fresh midi-ranger on the next use). */
void mr_fm1_glue_test_reset(void)
{
    started = 0;
}
#endif
