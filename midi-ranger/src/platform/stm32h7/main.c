/*
 * main.c - midi-ranger firmware (NUCLEO-H753ZI): dual-scene superloop.
 *
 * Ports (board.h):
 *   0  IN   DIN MIDI IN on PD6, or the ST-LINK VCP in the stm32-vcp build
 *   1  OUT  Out 1, PD5 (synth A)
 *   2  OUT  Out 2, PG14 (synth B)
 * Ports 1-2 are the plug-in's Out 1-2, so its "Export for board..." files
 * apply as they are. Everything sent to them is copied to the VCP, so the Mac
 * always sees what the engine plays (tools/midi_term.py).
 *
 * Scenes (16 slots in AXI SRAM, A/B crossfader via mr_scene_mix_t):
 *   CC 48  (0..127) : Scene Crossfader (0 = 100% A, 64 = 50/50, 127 = 100% B)
 *   CC 108 (0..15)  : Select Scene A slot (1..16)
 *   CC 109 (0..15)  : Select Scene B slot (1..16)
 *   CC 110 (>= 64)  : Copy Scene A -> Scene B
 *   SysEx F0 7D 'M' 'R' 04 <slot 0..15> F7 : target subsequent .syx to `slot`
 *
 * LEDs: LD1 green = MIDI activity. LD3 red = something went wrong: HSE didn't
 * start (on the HSI fallback), a UART error, or the core dropped output.
 * Details are in g_board, g_uart_stats and g_app[0..1].stats (gdb: `p g_board`).
 */
#include <stdint.h>
#include <string.h>

#include "app.h"
#include "board.h"
#include "clock.h"
#include "midi_parser.h"
#include "mr_scenes.h"
#include "uart.h"

#ifdef MR_STM32_VCP_IN
#define IN_UART UART_VCP
#else
#define IN_UART UART_MIDI_A
#endif

#define BOARD_PORT_IN 0u
#define BOARD_PORT_OUT_1 1u
#define BOARD_PORT_OUT_2 2u

#define ACTIVITY_LED_US 30000u
/* Bytes fed to the core per pass before it gets a tick (keeps its timing fine
 * while a big SysEx streams in). */
#define FEED_PER_PASS 64u
#define BOARD_SCENE_SYX_MAX 8192u

/* For gdb. */
typedef struct {
    bool hse_ok;
    uint32_t loops;
    uint32_t loop_max_us;   /* longest pass of the superloop */
    uint32_t mirror_dropped; /* VCP copies lost (VCP TX ring full); the real MIDI went out */
    uint8_t settings_applied;
    uint8_t scene_a;
    uint8_t scene_b;
    uint16_t xfade;
} board_state_t;

typedef struct {
    uint8_t syx[BOARD_SCENE_SYX_MAX];
    uint16_t len;
    chord_shape_t memory;
    uint8_t used;
} board_scene_slot_t;

volatile board_state_t g_board;
app_t g_app[2] __attribute__((section(".axi_bss")));
static board_scene_slot_t s_scenes[MR_SCENE_COUNT] __attribute__((section(".axi_bss")));
static mr_scene_t s_scratch __attribute__((section(".d2_bss")));
static mr_scene_mix_t s_mix;
static hal_t s_hal[2];
static uint8_t s_syx_target = 0; /* which scene slot receives incoming SysEx dumps (default Scene A) */
static uint8_t s_syx_buf[16];
static uint8_t s_syx_len = 0;
static bool s_syx_watch = false;
static midi_parser_t s_in_parser;

/* ---- hal_t ----------------------------------------------------------------- */

static uint8_t hal_caps(void *ctx, uint8_t port)
{
    (void)ctx;
    switch (port) {
    case BOARD_PORT_IN: return HAL_PORT_CAN_IN;
    case BOARD_PORT_OUT_1:
    case BOARD_PORT_OUT_2: return HAL_PORT_CAN_OUT;
    default: return 0;
    }
}

static uint32_t hal_now_us(void *ctx)
{
    (void)ctx;
    return clock_us();
}

static bool uart_emit_raw(uint8_t port, const uint8_t *data, uint8_t len)
{
    uart_id_t id;
    switch (port) {
    case BOARD_PORT_OUT_1: id = UART_MIDI_A; break;
    case BOARD_PORT_OUT_2: id = UART_MIDI_B; break;
    default: return false;
    }
    if (!uart_write(id, data, len)) {
        return false;
    }
    if (!uart_write(UART_VCP, data, len)) {
        g_board.mirror_dropped++;
    }
    return true;
}

static void flush_emit_cb(void *ctx, uint8_t port, const uint8_t *data, uint8_t len)
{
    (void)ctx;
    (void)uart_emit_raw(port, data, len);
}

static bool hal_write(void *ctx, uint8_t port, const uint8_t *data, uint8_t len)
{
    uint8_t side = (uint8_t)(uintptr_t)ctx;
    if (!mr_scene_mix_filter(&s_mix, side, port, data, len)) {
        return true; /* intentionally filtered by crossfader */
    }
    return uart_emit_raw(port, data, len);
}

/* ---- scenes ----------------------------------------------------------------- */

static void scene_save_slot(uint8_t slot, const app_t *app)
{
    if (slot >= MR_SCENE_COUNT) return;
    mr_scene_capture(app, &s_scratch);
    size_t n = mr_scene_to_sysex(&s_scratch, s_scenes[slot].syx, BOARD_SCENE_SYX_MAX);
    s_scenes[slot].len = (uint16_t)n;
    s_scenes[slot].memory = s_scratch.memory;
    s_scenes[slot].used = 1;
}

static void scene_load_side(uint8_t side, uint8_t slot)
{
    if (side > 1u || slot >= MR_SCENE_COUNT) return;
    mr_scene_mix_flush_side(&s_mix, side, flush_emit_cb, NULL);
    memset(&s_scratch, 0, sizeof s_scratch);
    app_default_config(&s_hal[side], &s_scratch.cfg);
    s_scratch.cfg.clock_mode = CLOCK_FOLLOW;
    s_scratch.cfg.clock_in_port = BOARD_PORT_IN;
    if (s_scenes[slot].used && s_scenes[slot].len > 0 &&
        mr_scene_from_sysex(&s_scratch, s_scenes[slot].syx, s_scenes[slot].len)) {
        s_scratch.memory = s_scenes[slot].memory;
        mr_scene_apply(&g_app[side], &s_scratch);
    } else {
        app_apply_settings(&g_app[side], &s_scratch.cfg);
        app_set_memory(&g_app[side], &s_scratch.memory);
        for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
            app_set_pattern(&g_app[side], p, &s_scratch.patterns[p]);
        }
    }
    /* Keep both scenes locked to one transport across scene loads. */
    g_app[side].transport = g_app[side ^ 1u].transport;
    if (g_app[side].cfg.clock_mode == g_app[side ^ 1u].cfg.clock_mode &&
        g_app[side].cfg.clock_in_port == g_app[side ^ 1u].cfg.clock_in_port) {
        g_app[side].clock = g_app[side ^ 1u].clock;
    }
}

static void scene_select(uint8_t side, uint8_t slot)
{
    if (side > 1u || slot >= MR_SCENE_COUNT) return;
    uint8_t cur = side == 0 ? g_board.scene_a : g_board.scene_b;
    if (cur == slot) return;
    scene_save_slot(cur, &g_app[side]);
    if (side == 0) {
        g_board.scene_a = slot;
        s_syx_target = slot;
    } else {
        g_board.scene_b = slot;
    }
    scene_load_side(side, slot);
}

static void scene_copy_a_to_b(void)
{
    scene_save_slot(g_board.scene_a, &g_app[0]);
    s_scenes[g_board.scene_b] = s_scenes[g_board.scene_a];
    scene_load_side(1, g_board.scene_b);
}

/* ---- setup ------------------------------------------------------------------ */

static void leds_init(void)
{
    RCC->AHB4ENR |= BOARD_LED_GPIO_EN;
    (void)RCC->AHB4ENR;
    const uint32_t pins[] = {BOARD_LED_ACTIVITY, BOARD_LED_ERROR};
    for (unsigned i = 0; i < sizeof pins / sizeof pins[0]; i++) {
        uint32_t shift = pins[i] * 2u;
        BOARD_LED_GPIO->MODER = (BOARD_LED_GPIO->MODER & ~(3u << shift)) | (1u << shift); /* output */
        board_led(pins[i], 0);
    }
}

/* The bring-up rig (user 2026-11-30): a mono synth on Out 1, a poly synth on Out 2. */
static void default_config(app_config_t *cfg)
{
    app_default_config(&s_hal[0], cfg); /* port 0 IN -> all 16 Parts, chords on, ports 1-2 OUT */
    cfg->clock_mode = CLOCK_FOLLOW;     /* follow external MIDI clock on port 0, pass it on */
    cfg->clock_in_port = BOARD_PORT_IN;
    cfg->dest_count = 2;
    cfg->dest[0] = (app_dest_t){0, BOARD_PORT_OUT_1, 0, 0};
    cfg->dest[1] = (app_dest_t){1, BOARD_PORT_OUT_2, 1, 0};

    chord_part_t *bass = &cfg->chord.parts[0];
    bass->tones = CHORD_TONE_ROOT;
    bass->max_voices = 1;
    bass->octave = -1;
    bass->rhythm = CHORD_RHYTHM_CHORD;
    bass->rate = CHORD_RATE_1_16;
    bass->chance = 95;
    bass->ratchet = 30;

    chord_part_t *poly = &cfg->chord.parts[1];
    poly->tones = CHORD_TONE_THIRD | CHORD_TONE_FIFTH | CHORD_TONE_SEVENTH;
    poly->inversion = 1;
    poly->rhythm = CHORD_RHYTHM_CHORD;
    poly->rate = CHORD_RATE_1_2;
}

static bool any_error(void)
{
    const app_stats_t *st0 = app_stats(&g_app[0]);
    const app_stats_t *st1 = app_stats(&g_app[1]);
    return !g_board.hse_ok || uart_any_error() || st0->tx_dropped || st0->note_offs_lost || st1->tx_dropped ||
           st1->note_offs_lost;
}

static void feed_byte(uint8_t b)
{
    /* Real-time messages (0xF8..0xFF: Clock, Start, Continue, Stop, ...) are legal anywhere,
     * even mid-SysEx, and must reach both scenes immediately without touching SysEx state. */
    if (midi_is_realtime(b)) {
        app_feed(&g_app[0], BOARD_PORT_IN, b);
        app_feed(&g_app[1], BOARD_PORT_IN, b);
        return;
    }

    /* Watch short 7-byte Scene slot selector SysEx: F0 7D 'M' 'R' 04 <slot> F7. */
    if (b == MIDI_SYSEX_START) {
        s_syx_watch = true;
        s_syx_len = 0;
    }
    bool was_slot_cmd = false;
    if (s_syx_watch) {
        if (s_syx_len < sizeof s_syx_buf) s_syx_buf[s_syx_len++] = b;
        if (b == MIDI_SYSEX_END) {
            uint8_t slot = 0;
            if (mr_scene_sysex_slot(s_syx_buf, s_syx_len, &slot)) {
                s_syx_target = slot;
                if (slot != g_board.scene_a && slot != g_board.scene_b) {
                    s_scenes[slot].len = 0;
                    s_scenes[slot].used = 0;
                }
                was_slot_cmd = true;
            }
            s_syx_watch = false;
        } else if (b >= 0x80u && b != MIDI_SYSEX_START && b < 0xF8u) {
            s_syx_watch = false;
        }
    }

    /* Intercept Scene CCs (48, 108, 109, 110) before feeding both engines. */
    midi_msg_t msg;
    if (midi_parser_feed(&s_in_parser, b, &msg) == MIDI_PARSE_MSG &&
        (msg.status & 0xF0u) == MIDI_CONTROL_CHANGE) {
        uint8_t cc = msg.data1;
        uint8_t val = msg.data2;
        if (cc == MR_SCENE_CC_XFADE) {
            uint16_t xf = (uint16_t)((val * MR_SCENE_XFADE_MAX + 63u) / 127u);
            g_board.xfade = xf;
            mr_scene_mix_set_xfade(&s_mix, xf);
        } else if (cc == MR_SCENE_CC_A && val < MR_SCENE_COUNT) {
            scene_select(0, val);
        } else if (cc == MR_SCENE_CC_B && val < MR_SCENE_COUNT) {
            scene_select(1, val);
        } else if (cc == MR_SCENE_CC_SAVE && val >= 64u) {
            scene_copy_a_to_b();
        }
    }

    /* Route SysEx payloads to whichever side holds s_syx_target, or record directly into an
     * inactive slot buffer without interrupting live playback. Normal MIDI feeds both scenes. */
    if (s_in_parser.in_sysex || b == MIDI_SYSEX_START || b == MIDI_SYSEX_END) {
        if (was_slot_cmd) return;
        if (s_syx_target == g_board.scene_a) {
            app_feed(&g_app[0], BOARD_PORT_IN, b);
        } else if (s_syx_target == g_board.scene_b) {
            app_feed(&g_app[1], BOARD_PORT_IN, b);
        } else if (s_syx_target < MR_SCENE_COUNT) {
            board_scene_slot_t *dst = &s_scenes[s_syx_target];
            if (dst->len < BOARD_SCENE_SYX_MAX) dst->syx[dst->len++] = b;
            if (b == MIDI_SYSEX_END) dst->used = 1;
        }
    } else {
        app_feed(&g_app[0], BOARD_PORT_IN, b);
        app_feed(&g_app[1], BOARD_PORT_IN, b);
    }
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

    /* NOLOAD RAM sections are uninitialized at boot: zero them explicitly. */
    memset(g_app, 0, sizeof g_app);
    memset(s_scenes, 0, sizeof s_scenes);
    memset(&s_scratch, 0, sizeof s_scratch);
    mr_scene_mix_init(&s_mix, false);
    midi_parser_init(&s_in_parser);

    for (uint8_t s = 0; s < 2; s++) {
        s_hal[s] = (hal_t){
            .ctx = (void *)(uintptr_t)s,
            .port_caps = hal_caps,
            .now_us = hal_now_us,
            .port_write = hal_write,
        };
    }

    static app_config_t cfg; /* 1.4 KB: not on the stack */
    default_config(&cfg);
    app_init(&g_app[0], &s_hal[0], &cfg);
    app_init(&g_app[1], &s_hal[1], &cfg);
    g_app[1].transport = g_app[0].transport; /* identical initial anchor_us */
    g_board.scene_a = 0;
    g_board.scene_b = 1;
    g_board.xfade = 0;
    s_syx_target = 0;
    scene_save_slot(0, &g_app[0]);
    s_scenes[1] = s_scenes[0];

    uint8_t applied_seen[2] = {0, 0};
    uint8_t pat_seen[2] = {0, 0};
    uint32_t seen = uart_activity();
    uint32_t lit_at = 0;
    bool lit = false;

    for (;;) {
        uint32_t t0 = clock_us();

        uint8_t b;
        for (unsigned n = 0; n < FEED_PER_PASS && uart_read(IN_UART, &b); n++) {
            feed_byte(b);
        }
        app_tick(&g_app[0]);
        app_tick(&g_app[1]);

        /* Keep scene bank synchronized when settings/patterns arrive by SysEx. */
        for (uint8_t s = 0; s < 2; s++) {
            if (g_app[s].settings_applied != applied_seen[s] || g_app[s].patterns_applied != pat_seen[s]) {
                applied_seen[s] = g_app[s].settings_applied;
                pat_seen[s] = g_app[s].patterns_applied;
                uint8_t dst = s == 0 ? g_board.scene_a : g_board.scene_b;
                scene_save_slot(dst, &g_app[s]);
                if (g_board.scene_a == g_board.scene_b) {
                    scene_load_side(s ^ 1u, dst);
                }
            }
        }
        g_board.settings_applied = (uint8_t)(g_app[0].settings_applied + g_app[1].settings_applied);

        uint32_t now = clock_us();
        uint32_t act = uart_activity();
        if (act != seen) {
            seen = act;
            lit_at = now;
            if (!lit) board_led(BOARD_LED_ACTIVITY, lit = true);
        } else if (lit && (uint32_t)(now - lit_at) >= ACTIVITY_LED_US) {
            board_led(BOARD_LED_ACTIVITY, lit = false);
        }
        board_led(BOARD_LED_ERROR, any_error());

        uint32_t dt = now - t0;
        if (dt > g_board.loop_max_us) g_board.loop_max_us = dt;
        g_board.loops++;
    }
}
