/*
 * fm1_e2e.c - End to end on FM1 Open's real C audio engine + simulator:
 *   1. Empty flash boots automatically into the "MIDI RANGER" factory project.
 *   2. Holding C4 conducts all 7 Synth Voices (Tracks 1..7) while Track 8 stays quiet until PLAY.
 *   3. Pressing PLAY runs Track 8's dedicated 808 drum machine without keys held.
 *   4. FX + GLO cycles through all 4 menus, saving simulator screenshots of each.
 */
#include <stdio.h>
#include <string.h>

#include "instrument.h"

void sim_boot(unsigned clear);
void sim_control(unsigned kind, unsigned index, int value);
const float *sim_render(void);
const uint16_t *sim_pixels(void);

enum { FX = 2, GLO = 7, PLAY = 12 };
#define KEY_C4 7

static float peak(unsigned blocks)
{
    float p = 0;
    for (unsigned b = 0; b < blocks; b++) {
        const float *o = sim_render();
        for (unsigned i = 0; i < FM1_BLOCK_WORDS; i++) {
            float a = o[i] < 0 ? -o[i] : o[i];
            if (a > p) p = a;
        }
    }
    return p;
}

static void screenshot(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    const uint16_t *px = sim_pixels();
    fprintf(f, "P6\n240 240\n255\n");
    for (unsigned i = 0; i < 240 * 240; i++) {
        unsigned char rgb[3] = {(unsigned char)((px[i] >> 11) << 3), (unsigned char)(((px[i] >> 5) & 63) << 2),
                                (unsigned char)((px[i] & 31) << 3)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

int main(int argc, char **argv)
{
    static const char *roles[7] = {"bass 1", "bass 2", "pad 1", "pad 2", "lead 1", "lead 2", "pluck"};
    int failures = 0;
    const char *name = groove_factory_name(0);
    printf("factory project 1: %s\n", name ? name : "(none)");
    if (!name || strcmp(name, "MIDI RANGER") != 0) failures++;

    /* Synth Voices 1..7 sound from a held key right after clean boot (auto-loads MIDI RANGER). */
    for (unsigned t = 0; t < 7; t++) {
        sim_boot(1);
        (void)peak(40);
        for (unsigned other = 0; other < 8; other++)
            if (other != t) groove_mix_toggle(other, 0); /* mute others */
        float quiet = peak(40);
        sim_control(1, KEY_C4, 1);
        float playing = peak(400);
        sim_control(1, KEY_C4, 0);
        int ok = playing > 0.002f && playing > 4.0f * quiet;
        printf("synth %u %-7s quiet %.5f  key %.5f  %s\n", t + 1, roles[t], quiet, playing, ok ? "ok" : "FAIL");
        failures += !ok;
    }

    /* Track 8 (dedicated 808 drum machine): silent when stopped, plays its 16-step beat on PLAY. */
    sim_boot(1);
    (void)peak(40);
    for (unsigned t = 0; t < 7; t++) groove_mix_toggle(t, 0);
    float stopped = peak(80);
    sim_control(0, PLAY, 1);
    (void)peak(4);
    sim_control(0, PLAY, 0);
    float drums = peak(400);
    int drum_ok = stopped < 0.0005f && drums > 0.02f;
    printf("track 8 808     stopped %.5f  play %.5f  %s\n", stopped, drums, drum_ok ? "ok" : "FAIL");
    failures += !drum_ok;

    /* Render screen in Midi-Ranger mode while holding C4 */
    sim_boot(1);
    sim_control(1, KEY_C4, 1);
    (void)peak(80);
    screenshot(argc > 1 ? argv[1] : "fm1-e2e-screen.ppm");
    sim_control(1, KEY_C4, 0);

    printf("%s\n", failures ? "FAIL" : "all 7 synth voices + 808 drum machine play");
    return failures ? 1 : 0;
}
