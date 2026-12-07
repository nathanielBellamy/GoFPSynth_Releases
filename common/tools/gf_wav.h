/*
 * gf_wav.h - Write a stereo float32 WAV (tools and tests only: uses stdio).
 */
#ifndef GF_WAV_H
#define GF_WAV_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

static inline void gf_wav_u32(FILE *f, uint32_t v)
{
    uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    fwrite(b, 1, 4, f);
}
static inline void gf_wav_u16(FILE *f, uint16_t v)
{
    uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    fwrite(b, 1, 2, f);
}

/* Interleaves l and r into a 32-bit float WAV. */
static inline bool gf_wav_write(const char *path, const float *l, const float *r, uint32_t frames, uint32_t rate)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    uint32_t data = frames * 8u;
    fwrite("RIFF", 1, 4, f);
    gf_wav_u32(f, 36u + data);
    fwrite("WAVEfmt ", 1, 8, f);
    gf_wav_u32(f, 16);
    gf_wav_u16(f, 3); /* IEEE float */
    gf_wav_u16(f, 2);
    gf_wav_u32(f, rate);
    gf_wav_u32(f, rate * 8u);
    gf_wav_u16(f, 8);
    gf_wav_u16(f, 32);
    fwrite("data", 1, 4, f);
    gf_wav_u32(f, data);
    for (uint32_t i = 0; i < frames; i++) {
        fwrite(&l[i], 4, 1, f);
        fwrite(&r[i], 4, 1, f);
    }
    return fclose(f) == 0;
}

#endif /* GF_WAV_H */
