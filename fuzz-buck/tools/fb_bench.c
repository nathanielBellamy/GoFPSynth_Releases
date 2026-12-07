/*
 * fb_bench.c - How much CPU the engine takes (plan "Budget"): every chain busy, 10 s of audio.
 *
 *   fb_bench            all 16 chains: 16 mono voices, then 8 stereo voices, then lite (3 saws)
 *
 * Prints ns per sample and the share of real time at 48 kHz on this machine. The STM32 number
 * comes from the board (S6: cycle counter per block); this one tracks regressions.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fb_engine.h"

#define RATE 48000
#define SECS 10
#define BLOCK 64

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

static void set(void *st, const char *key, int part, float v)
{
    fb_engine.set_param(st, gf_param_edit_id(gf_param_by_key(&fb_params, key), (uint8_t)part), v);
}

/* `chains` chains busy (stereo: 2 a voice), spread over 16 parts so every note stays in 0..127. */
static void run(const char *what, int chains, int stereo, int saws_index, float fuzz)
{
    void *st = aligned_alloc(16, (fb_engine.state_size + 15u) & ~(size_t)15u);
    fb_engine.init(st, RATE);
    for (int p = 0; p < GF_PARTS; p++) {
        set(st, "voice.mode", p, (float)stereo);
        set(st, "osc.saws", p, (float)saws_index);
        set(st, "fuzz.mix", p, fuzz);
        set(st, "osc.sub", p, 0.3f);
        set(st, "part.on", p, 1);
    }
    int voices = stereo ? chains / 2 : chains;
    for (int i = 0; i < voices; i++)
        fb_engine.note_on(st, (uint8_t)(i % GF_PARTS), (uint8_t)(36 + (i / GF_PARTS) * 3 + i % 5), 100);
    float l[BLOCK], r[BLOCK];
    double t0 = now();
    for (int b = 0; b < RATE * SECS / BLOCK; b++) fb_engine.render(st, l, r, BLOCK);
    double dt = now() - t0;
    gf_engine_status_t s;
    fb_engine.status(st, &s);
    double ns = dt * 1e9 / (RATE * SECS);
    printf("%-36s %3u chains: %7.1f ns/sample, %6.2f %% of real time at 48 kHz (%.1f ns/chain/sample)\n", what,
           s.chains_used, ns, 100.0 * dt / SECS, ns / (s.chains_used ? s.chains_used : 1));
    free(st);
}

int main(void)
{
    printf("Fuzz Buck engine: %d chains, %d saws, state %zu bytes\n", FB_CHAINS, FB_SAWS, fb_engine.state_size);
    run("8 stereo voices, 7 saws (a board)", 16, 1, 3, 0.3f);
    run("8 stereo voices, 3 saws (lite)", 16, 1, 1, 0.3f);
    run("16 mono voices, 7 saws", 16, 0, 3, 0.3f);
    if (FB_CHAINS >= 128) run("64 stereo voices, 7 saws", 128, 1, 3, 0.3f);
    if (FB_CHAINS >= 256) run("128 stereo voices, 7 saws (desktop max)", 256, 1, 3, 0.3f);
    if (FB_CHAINS >= 256) run("128 stereo voices, 7 saws, no fuzz", 256, 1, 3, 0.0f);
    return 0;
}
