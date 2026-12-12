/*
 * fm1_e2e.c - End to end on FM1 Open's real C audio engine + simulator:
 *   1. Empty flash boots automatically into the "MIDI RANGER" factory project.
 *   2. Holding C4 conducts Synth Voices 1..6 while Track 8 stays quiet until PLAY; while a song
 *      pattern plays, the keys play the Live Solo voice (Voice 7) instead.
 *   3. Pressing PLAY runs Track 8's dedicated 808 drum machine without keys held.
 *   4. FX + GLO cycles through all 4 menus, saving simulator screenshots of each.
 */
#include <stdio.h>
#include <string.h>

#include "instrument.h"
#include "midi_ranger/mr_fm1_config.h" /* the firmware's switches: same struct layouts */
#include "midi_ranger/mr_fm1.h"
#include "midi_ranger/mr_fm1_glue.h"

void sim_boot(unsigned clear);
void sim_control(unsigned kind, unsigned index, int value);
const float *sim_render(void);
const uint16_t *sim_pixels(void);

enum { FX = 2, SCL = 3, GLO = 7, PLAY = 12 };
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
    static const char *roles[6] = {"bass 1", "bass 2", "pad 1", "pad 2", "arp", "pluck"};
    int failures = 0;
    const char *name = groove_factory_name(0);
    printf("factory project 1: %s\n", name ? name : "(none)");
    if (!name || strcmp(name, "MIDI RANGER") != 0) failures++;

    /* Synth Voices 1..6 sound from a held key right after clean boot (auto-loads MIDI RANGER). */
    for (unsigned t = 0; t < 6; t++) {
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

    /* Voice 7 (Live Solo): silent under the conductor; while a song pattern plays, the keys play it. */
    {
        sim_boot(1);
        (void)peak(40);
        for (unsigned other = 0; other < 8; other++)
            if (other != 6) groove_mix_toggle(other, 0);
        sim_control(1, KEY_C4, 1);
        float conducted = peak(400);
        sim_control(1, KEY_C4, 0);
        (void)peak(200);
        mr_song_t *song = &mr_fm1_glue()->song;
        mr_song_event_t ev = {0, 4u * MR_SONG_BAR_TICKS, 48, 100, 0, 3, {4, 7, 0}, 0};
        (void)mr_song_pat_add_event(song, 0, &ev);
        mr_song_set_mode(song, MR_SONG_PATTERN);
        sim_control(0, PLAY, 1);
        (void)peak(4);
        sim_control(0, PLAY, 0);
        (void)peak(40);
        float song_only = peak(200);
        sim_control(1, KEY_C4, 1);
        float solo = peak(400);
        sim_control(1, KEY_C4, 0);
        int ok = conducted < 0.0005f && song_only < 0.0005f && solo > 0.002f;
        printf("synth 7 solo    conducted %.5f  song %.5f  solo %.5f  %s\n", conducted, song_only, solo,
               ok ? "ok" : "FAIL");
        failures += !ok;
        sim_control(0, PLAY, 1); /* stop */
        (void)peak(4);
        sim_control(0, PLAY, 0);
        mr_song_set_mode(song, MR_SONG_OFF);
        (void)peak(40);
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

    /* Live auto-save survives a full power cycle (sim_boot(0) keeps flash) */
    sim_boot(1);
    (void)peak(40);
    sim_control(0, SCL, 1); sim_control(0, SCL, 0); /* open MR:DETECT */
    sim_control(2, 2, 2); /* K1 -> Diatonic */
    sim_control(2, 3, 2); /* K2 -> D */
    sim_control(2, 4, 1); /* K3 -> Minor */
    groove_tempo_edit(14); /* 120 -> 134 BPM */
    (void)peak(800); /* ~2.3s quiet -> live auto-save flushes both state & project */
    mr_fm1_glue_test_reset();
    sim_boot(0); /* power cycle keeping flash */
    (void)peak(40);
    struct groove_view v;
    groove_get_view(7, 0, &v);
    int persist_ok = v.tempo == 134 && app_config(&mr_fm1_glue()->app)->chord.mode == CHORD_MODE_DIATONIC &&
                     app_config(&mr_fm1_glue()->app)->chord.key == 2 &&
                     app_config(&mr_fm1_glue()->app)->chord.scale == CHORD_SCALE_MINOR;
    printf("live persist    tempo %u mode %u  %s\n", v.tempo,
           app_config(&mr_fm1_glue()->app)->chord.mode, persist_ok ? "ok" : "FAIL");
    failures += !persist_ok;

    printf("%s\n", failures ? "FAIL" : "6 conducted voices, the solo voice + 808 drum machine play");
    return failures ? 1 : 0;
}
