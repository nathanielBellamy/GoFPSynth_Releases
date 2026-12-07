/*
 * main.c - Fuzz Buck firmware (NUCLEO-H753ZI, plan S6 + Octatrack Scenes):
 * dual-engine Fuzz Buck + parallel midi-ranger with 16 Scene slots and A/B crossfader.
 *
 *   port 0  IN   DIN MIDI IN on PD6 (or the ST-LINK VCP in the vcp build)
 *   port 1  OUT  Out 1 on PD5, and the synth: like the plug-in, port 1 plays the synth
 *   port 2  OUT  Out 2 on PG14
 *   audio        SAI1 -> PCM5102 (audio.h)
 *
 * Scenes (16 slots in AXI SRAM, dual Fuzz Buck engines in AXI + SRAM_D2 sharing one governed
 * 16-chain hardware voice pool):
 *   CC 48  (0..127) : Scene Crossfader (0 = 100% A, 64 = 50/50, 127 = 100% B)
 *   CC 108 (0..15)  : Select Scene A slot (1..16)
 *   CC 109 (0..15)  : Select Scene B slot (1..16)
 *   CC 110 (>= 64)  : Copy Scene A -> Scene B
 *   SysEx F0 7D 'G' 'F' 04 <slot 0..15> F7 : target subsequent .syx preset dump to `slot`
 *
 * The audio DMA interrupt renders (top priority); the main loop runs midi-ranger A & B and reads
 * MIDI IN. A .syx from the plug-in's SAVE, sent to MIDI IN, loads into the targeted scene slot
 * (live if active on A or B, or in the background without interrupting audio).
 *
 * gdb: `p g_board`, `p g_synth` (load, voice limit, late blocks), `p g_audio` (cycles).
 */
#include <stdint.h>
#include <string.h>

#include "app.h"
#include "audio.h"
#include "board.h"
#include "clock.h"
#include "fb_board.h"
#include "gf_host_params.h"
#include "gf_midi.h"
#include "midi_parser.h"
#include "mr_scenes.h"
#include "params.h"
#include "settings.h"
#include "uart.h"

#ifdef MR_STM32_VCP_IN
#define IN_UART UART_VCP
#else
#define IN_UART UART_MIDI_A
#endif

#define PORT_IN 0u
#define PORT_OUT_1 1u /* + the synth */
#define PORT_OUT_2 2u
#define FEED_PER_PASS 64u
#define ACTIVITY_LED_US 30000u
#define FB_BOARD_SCENE_MAX 8192u

typedef struct {
    bool hse_ok;
    uint32_t loops, loop_max_us;
    uint8_t scene_a, scene_b;
    uint16_t xfade;
} board_state_t;

typedef struct {
    uint8_t blob[FB_BOARD_SCENE_MAX];
    uint16_t len;
    uint8_t used;
} fb_scene_slot_t;

volatile board_state_t g_board;
app_t g_app_a;                                                      /* DTCM */
app_t g_app_b __attribute__((section(".d2_bss"), aligned(4)));      /* SRAM_D2 */
static app_t *const s_app[2] = {&g_app_a, &g_app_b};
fb_board_t g_synth;                                                 /* DTCM */
static hal_t s_hal[2];
static mr_scene_mix_t s_mr_mix;                                     /* parallel arp -> synth A/B */
static mr_scene_mix_t s_uart_mix;                                   /* ref-counted DIN Out 1/2 */
static midi_parser_t s_in_parser;
static bool s_ranger_on[2] = {true, true};

/* Dual Fuzz Buck engine states (~184 KB each) + 16 Scene slots (128 KB) + SysEx scratch (18 KB). */
#define FB_STATE_BYTES 196608u /* 192 KB: the board build is ~184 KB */
static uint8_t s_engine_a[FB_STATE_BYTES] __attribute__((section(".axi_bss"), aligned(32)));
static uint8_t s_engine_b[FB_STATE_BYTES] __attribute__((section(".d2_bss"), aligned(32)));
static fb_scene_slot_t s_scenes[GF_SCENE_COUNT] __attribute__((section(".axi_bss"), aligned(4)));
static uint8_t s_blob[GF_PRESET_MAX] __attribute__((section(".d3_bss"), aligned(4)));
static app_config_t s_tmp_cfg __attribute__((section(".d3_bss"), aligned(4)));

/* ---- hal_t ----------------------------------------------------------------- */

static uint8_t hal_caps(void *ctx, uint8_t port)
{
    (void)ctx;
    switch (port) {
    case PORT_IN: return HAL_PORT_CAN_IN;
    case PORT_OUT_1:
    case PORT_OUT_2: return HAL_PORT_CAN_OUT;
    default: return 0;
    }
}

static uint32_t hal_now_us(void *ctx)
{
    (void)ctx;
    return clock_us();
}

static void mr_flush_synth_cb(void *ctx, uint8_t port, const uint8_t *data, uint8_t len)
{
    uint8_t side = (uint8_t)(uintptr_t)ctx;
    if (port == PORT_OUT_1 && len <= 3 && data[0] >= 0x80 && data[0] < 0xF0) {
        fb_board_midi_side(&g_synth, side, data, len);
    }
}

static void mr_flush_uart_cb(void *ctx, uint8_t port, const uint8_t *data, uint8_t len)
{
    (void)ctx;
    if (port == PORT_OUT_1) (void)uart_write(UART_MIDI_A, data, len);
    else if (port == PORT_OUT_2) (void)uart_write(UART_MIDI_B, data, len);
}

static bool hal_write(void *ctx, uint8_t port, const uint8_t *data, uint8_t len)
{
    uint8_t side = (uint8_t)(uintptr_t)ctx;
    if (port == PORT_OUT_1) {
        bool ok = true;
        if (mr_scene_mix_filter(&s_uart_mix, side, port, data, len)) {
            ok = uart_write(UART_MIDI_A, data, len);
        }
        /* When at least one Scene runs midi-ranger, route filtered PORT_OUT_1 into that Scene's
         * synth engine. When BOTH Scenes have ranger off, raw channel input goes directly via
         * fb_board_midi() for voice-stealing + active held-note migration across A & B. */
        if ((s_ranger_on[0] || s_ranger_on[1]) && len <= 3 && data[0] >= 0x80 && data[0] < 0xF0) {
            if (mr_scene_mix_filter(&s_mr_mix, side, port, data, len)) {
                fb_board_midi_side(&g_synth, side, data, len);
            }
        }
        return ok;
    }
    if (port == PORT_OUT_2) {
        if (mr_scene_mix_filter(&s_uart_mix, side, port, data, len)) {
            return uart_write(UART_MIDI_B, data, len);
        }
        return true;
    }
    return false;
}

static void render(float *l, float *r, uint32_t frames)
{
    uint32_t t0 = DWT->CYCCNT;
    fb_board_render(&g_synth, l, r, frames);
    fb_board_block_done(&g_synth, (float)(DWT->CYCCNT - t0) / (float)audio_block_cycles());
}

static void leds_init(void)
{
    RCC->AHB4ENR |= BOARD_LED_GPIO_EN;
    (void)RCC->AHB4ENR;
    const uint32_t pins[] = {BOARD_LED_ACTIVITY, BOARD_LED_ERROR};
    for (unsigned i = 0; i < 2; i++) {
        uint32_t shift = pins[i] * 2u;
        BOARD_LED_GPIO->MODER = (BOARD_LED_GPIO->MODER & ~(3u << shift)) | (1u << shift);
        board_led(pins[i], 0);
    }
}

/* The family default, as in the plug-in: midi-ranger Part 1 arpeggiates into the synth (port 1,
 * channel 1); Part 2 -> Out 2 channel 2 for an outboard synth. */
static void default_config(app_config_t *cfg, const hal_t *hal)
{
    app_default_config(hal, cfg);
    cfg->chord.parts[0].rhythm = CHORD_RHYTHM_UP;
    cfg->dest_count = 2;
    cfg->dest[0] = (app_dest_t){0, PORT_OUT_1, 0, 0};
    cfg->dest[1] = (app_dest_t){1, PORT_OUT_2, 1, 0};
}

/* ---- scenes ----------------------------------------------------------------- */

static void scene_capture_side(uint8_t slot, uint8_t side)
{
    if (slot >= GF_SCENE_COUNT || side > 1u) return;
    NVIC_DisableIRQ(DMA1_Stream0_IRQn);
    size_t n = fb_board_capture_blob(&g_synth, side, &s_app[side]->cfg, s_ranger_on[side], s_blob, sizeof s_blob);
    NVIC_EnableIRQ(DMA1_Stream0_IRQn);
    if (n > 0 && n <= FB_BOARD_SCENE_MAX) {
        memcpy(s_scenes[slot].blob, s_blob, n);
        s_scenes[slot].len = (uint16_t)n;
        s_scenes[slot].used = 1u;
    }
}

static void scene_load_side(uint8_t side, uint8_t slot)
{
    if (side > 1u || slot >= GF_SCENE_COUNT) return;
    mr_scene_mix_flush_side(&s_mr_mix, side, mr_flush_synth_cb, (void *)(uintptr_t)side);
    mr_scene_mix_flush_side(&s_uart_mix, side, mr_flush_uart_cb, NULL);

    if (s_scenes[slot].used && s_scenes[slot].len > 0) {
        s_tmp_cfg = s_app[side]->cfg;
        bool ron = s_ranger_on[side];
        NVIC_DisableIRQ(DMA1_Stream0_IRQn);
        int got = fb_board_apply_blob(&g_synth, side, s_scenes[slot].blob, s_scenes[slot].len, &s_tmp_cfg, &ron);
        NVIC_EnableIRQ(DMA1_Stream0_IRQn);
        if (got) {
            if (got == 2) app_apply_settings(s_app[side], &s_tmp_cfg);
            s_ranger_on[side] = ron;
            app_set_param(s_app[side], param_by_key("chords")->id, ron ? 1 : 0);
        }
    } else {
        /* Uninitialized slot: clean factory default for this side. */
        default_config(&s_tmp_cfg, &s_hal[side]);
        NVIC_DisableIRQ(DMA1_Stream0_IRQn);
        void *st = side ? g_synth.st_b : g_synth.st;
        fb_engine.init(st, (float)AUDIO_RATE);
        uint8_t *ch = side ? g_synth.channel_b : g_synth.channel;
        for (uint8_t p = 0; p < GF_PARTS; p++) ch[p] = p;
        g_synth.last_xfade_q16 = 0xFFFFFFFFu;
        g_synth.idle_frames[side] = 0;
        NVIC_EnableIRQ(DMA1_Stream0_IRQn);
        app_apply_settings(s_app[side], &s_tmp_cfg);
        s_ranger_on[side] = true;
        app_set_param(s_app[side], param_by_key("chords")->id, 1);
    }
}

static void scene_select(uint8_t side, uint8_t slot)
{
    if (side > 1u || slot >= GF_SCENE_COUNT) return;
    uint8_t cur = side == 0 ? g_board.scene_a : g_board.scene_b;
    if (cur == slot) return;
    scene_capture_side(cur, side);
    if (side == 0) {
        g_board.scene_a = slot;
        g_synth.syx_slot = slot;
        g_synth.syx_slot_set = false;
    } else {
        g_board.scene_b = slot;
    }
    scene_load_side(side, slot);
}

static void scene_copy_a_to_b(void)
{
    scene_capture_side(g_board.scene_a, 0);
    s_scenes[g_board.scene_b] = s_scenes[g_board.scene_a];
    scene_load_side(1, g_board.scene_b);
}

static void feed_byte(uint8_t b)
{
    /* Receive Fuzz Buck preset SysEx (03) and Scene slot selector SysEx (04 <slot>). */
    size_t blob_len = fb_board_rx_byte(&g_synth, b, s_blob, sizeof s_blob);
    if (blob_len > 0) {
        uint8_t dst = g_synth.syx_slot_set ? g_synth.syx_slot : g_board.scene_a;
        if (dst >= GF_SCENE_COUNT) dst = 0;
        if (blob_len <= FB_BOARD_SCENE_MAX) {
            memcpy(s_scenes[dst].blob, s_blob, blob_len);
            s_scenes[dst].len = (uint16_t)blob_len;
            s_scenes[dst].used = 1u;
            if (dst == g_board.scene_a) scene_load_side(0, dst);
            if (dst == g_board.scene_b) scene_load_side(1, dst);
        } else {
            /* Oversized preset: apply directly to active side without caching in compact slot. */
            uint8_t side = (dst == g_board.scene_b && dst != g_board.scene_a) ? 1u : 0u;
            s_tmp_cfg = s_app[side]->cfg;
            bool ron = s_ranger_on[side];
            NVIC_DisableIRQ(DMA1_Stream0_IRQn);
            int got = fb_board_apply_blob(&g_synth, side, s_blob, blob_len, &s_tmp_cfg, &ron);
            NVIC_EnableIRQ(DMA1_Stream0_IRQn);
            if (got) {
                if (got == 2) app_apply_settings(s_app[side], &s_tmp_cfg);
                s_ranger_on[side] = ron;
                app_set_param(s_app[side], param_by_key("chords")->id, ron ? 1 : 0);
            }
        }
    }

    /* Intercept Scene CCs (48, 108, 109, 110) and route direct channel MIDI when both arps are off. */
    midi_msg_t msg;
    if (midi_parser_feed(&s_in_parser, b, &msg) == MIDI_PARSE_MSG) {
        uint8_t st = msg.status & 0xF0u;
        if (st == MIDI_CONTROL_CHANGE) {
            uint8_t cc = msg.data1;
            uint8_t val = msg.data2;
            if (cc == GF_CC_SCENE_XFADE) {
                float xf = (float)val / 127.f;
                uint16_t q = (uint16_t)((val * MR_SCENE_XFADE_MAX + 63u) / 127u);
                g_board.xfade = q;
                fb_board_set_xfade(&g_synth, xf);
                mr_scene_mix_set_xfade(&s_mr_mix, q);
                mr_scene_mix_set_xfade(&s_uart_mix, q);
                return;
            }
            if (cc == GF_CC_SCENE_A && val < GF_SCENE_COUNT) {
                scene_select(0, val);
                return;
            }
            if (cc == GF_CC_SCENE_B && val < GF_SCENE_COUNT) {
                scene_select(1, val);
                return;
            }
            if (cc == GF_CC_SCENE_SAVE && val >= 64u) {
                scene_copy_a_to_b();
                return;
            }
        }
        if (!s_ranger_on[0] && !s_ranger_on[1] && msg.status >= 0x80u && msg.status < 0xF0u) {
            uint8_t raw[3] = {msg.status, msg.data1, msg.data2};
            uint8_t mlen = (st == 0xC0u || st == 0xD0u) ? 2u : 3u;
            fb_board_midi(&g_synth, raw, mlen);
        }
    }

    app_feed(&g_app_a, PORT_IN, b);
    app_feed(&g_app_b, PORT_IN, b);
}

int main(void)
{
    g_board.hse_ok = clock_init();
    leds_init();
    board_led(BOARD_LED_ERROR, !g_board.hse_ok);
    uint32_t clk = clock_uart_hz();
    uart_init(UART_VCP, BOARD_VCP_BAUD, IN_UART == UART_VCP, clk);
    uart_init(UART_MIDI_A, BOARD_MIDI_BAUD, IN_UART == UART_MIDI_A, clk);
    uart_init(UART_MIDI_B, BOARD_MIDI_BAUD, false, clk);

    if (fb_engine.state_size > FB_STATE_BYTES) {
        board_led(BOARD_LED_ERROR, 1); /* FB_STATE_BYTES is too small for this build's knobs */
        for (;;) {
        }
    }

    /* NOLOAD RAM sections are uninitialized at boot: zero them explicitly. */
    memset(&g_app_b, 0, sizeof g_app_b);
    memset(s_scenes, 0, sizeof s_scenes);
    memset(&s_tmp_cfg, 0, sizeof s_tmp_cfg);
    mr_scene_mix_init(&s_mr_mix, true);    /* separate synth engines A & B */
    mr_scene_mix_init(&s_uart_mix, false); /* merged external DIN MIDI bus */
    midi_parser_init(&s_in_parser);

    fb_board_init_dual(&g_synth, s_engine_a, s_engine_b, (float)AUDIO_RATE);

    for (uint8_t s = 0; s < 2; s++) {
        s_hal[s] = (hal_t){
            .ctx = (void *)(uintptr_t)s,
            .port_caps = hal_caps,
            .now_us = hal_now_us,
            .port_write = hal_write,
        };
    }
    default_config(&s_tmp_cfg, &s_hal[0]);
    app_init(&g_app_a, &s_hal[0], &s_tmp_cfg);
    default_config(&s_tmp_cfg, &s_hal[1]);
    app_init(&g_app_b, &s_hal[1], &s_tmp_cfg);
    s_ranger_on[0] = true;
    s_ranger_on[1] = true;

    g_board.scene_a = 0;
    g_board.scene_b = 1;
    g_board.xfade = 0;
    g_synth.syx_slot = 0;
    g_synth.syx_slot_set = false;

    /* Snapshot initial state into Scene 1 and mirror into Scene 2. */
    size_t init_n =
        fb_board_capture_blob(&g_synth, 0, &g_app_a.cfg, s_ranger_on[0], s_scenes[0].blob, FB_BOARD_SCENE_MAX);
    if (init_n > 0) {
        s_scenes[0].len = (uint16_t)init_n;
        s_scenes[0].used = 1u;
        s_scenes[1] = s_scenes[0];
    }

    audio_init(render, g_board.hse_ok);

    uint32_t seen = uart_activity(), lit_at = 0;
    bool lit = false;
    for (;;) {
        uint32_t t0 = clock_us();
        uint8_t b;
        for (unsigned n = 0; n < FEED_PER_PASS && uart_read(IN_UART, &b); n++) {
            feed_byte(b);
        }
        app_tick(&g_app_a);
        app_tick(&g_app_b);
        /* midi-ranger's song position and tempo -> both engines' beat-synced LFOs */
        fb_board_clock(&g_synth, transport_ticks(&g_app_a.transport, clock_us()), g_app_a.transport.us_per_quarter);

        uint32_t now = clock_us(), act = uart_activity();
        if (act != seen) {
            seen = act;
            lit_at = now;
            if (!lit) board_led(BOARD_LED_ACTIVITY, lit = true);
        } else if (lit && (uint32_t)(now - lit_at) >= ACTIVITY_LED_US) {
            board_led(BOARD_LED_ACTIVITY, lit = false);
        }
        board_led(BOARD_LED_ERROR, !g_board.hse_ok || uart_any_error() || g_synth.dropped || g_audio.dma_errors);
        uint32_t dt = now - t0;
        if (dt > g_board.loop_max_us) g_board.loop_max_us = dt;
        g_board.loops++;
    }
}
