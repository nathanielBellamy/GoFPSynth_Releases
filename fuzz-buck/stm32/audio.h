/*
 * audio.h - Stereo audio out on the NUCLEO-H753ZI: SAI1 block A as an I2S master into a
 * PCM5102-class DAC (plan S6), 48 kHz, 32-bit slots, DMA double buffer of AUDIO_BLOCK frames.
 *
 * Wiring (Zio connector CN9, AF6; VERIFY against UM2407 before soldering):
 *   PE5  SAI1_SCK_A   -> DAC BCK
 *   PE4  SAI1_FS_A    -> DAC LRCK
 *   PE6  SAI1_SD_A    -> DAC DIN
 *   PE2  SAI1_MCLK_A  -> DAC SCK (12.288 MHz; a PCM5102 can also make its own: tie SCK to GND)
 *   3V3 / GND; PCM5102 FMT = GND (I2S), XSMT = 3V3 (unmuted), FLT / DEMP = GND.
 *
 * Clock: PLL3 (fractional) -> 49.152 MHz SAI kernel clock -> MCLK 12.288 MHz = 256 x 48 kHz.
 * The DMA half / full interrupt (top priority) calls the render function for the half that just
 * played, so audio is one block (1.33 ms) behind the events. Buffers sit in AXI SRAM (DMA1 can't
 * reach DTCM); the D-cache is cleaned after each render.
 */
#ifndef FB_AUDIO_H
#define FB_AUDIO_H

#include <stdbool.h>
#include <stdint.h>

#define AUDIO_RATE 48000u
#define AUDIO_BLOCK 64u

/* Fill l and r with AUDIO_BLOCK frames (-1..1). Runs in the DMA interrupt. */
typedef void (*audio_render_fn)(float *l, float *r, uint32_t frames);

typedef struct {
    uint32_t blocks, dma_errors;
    uint32_t cycles_last, cycles_max; /* render + conversion, CPU cycles */
} audio_stats_t;
extern volatile audio_stats_t g_audio;

/* Clocks, pins, SAI, DMA; starts playing (silence until the first render). `hse`: PLL3's
 * reference is the HSE (else the HSI), as clock_init() found it. */
void audio_init(audio_render_fn render, bool hse);

/* CPU cycles one block may take (480 MHz / 48 kHz * AUDIO_BLOCK). */
uint32_t audio_block_cycles(void);

#endif /* FB_AUDIO_H */
