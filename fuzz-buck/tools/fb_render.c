/*
 * fb_render.c - Fuzz Buck offline: play notes through a patch into a WAV (plan S1).
 *
 *   fb_render out.wav                        a short multi-part demo
 *   fb_render out.wav --patch HOOVER_DREAM --notes 48,55,63 --hold 2 --tail 2
 *   fb_render out.wav --patch 7 --set filter.cutoff=900 --set fuzz.mix=0.8
 *   fb_render out.wav --ranger --notes 60 --hold 4     (midi-ranger arpeggiates)
 *   fb_render --list                         the factory patches
 *   fb_render --synth gnomerheim out.wav ...  the same with Gnomerheim (first option; --list too)
 *   fb_render --synth formula-drum out.wav [--kit N|NAME] [--pattern N] [--bars B] [--set key=value]...
 *                                            a Formula Drum kit plays its patterns (--list: kits, sounds)
 *
 * Settings are by key (fb_params.c, gn_params.c) and plain value; per-part ones go to --part
 * (default 1).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fb_engine.h"
#include "fb_patches.h"
#include "fd_engine.h"
#include "gn_engine.h"
#include "gf_host.h"
#include "gf_wav.h"

#define RATE 48000
#define BLOCK 256

static gf_host_t H;

/* The synth rendered: Fuzz Buck, or Gnomerheim with --synth gnomerheim. */
typedef struct {
    const synth_engine_t *engine;
    int patches;
    const char *const *names;
    void (*values)(uint8_t index, void (*set)(void *ctx, const struct gf_param *p, float plain), void *ctx);
    uint8_t demo[3]; /* the demo's pad, bass, lead */
} synth_t;
static const synth_t k_fuzz_buck = {&fb_engine, FB_PATCH_COUNT, fb_patch_names, fb_patch_values, {5, 3, 4}};
static const synth_t k_gnomerheim = {&gn_engine, GN_PATCH_COUNT, gn_patch_names, gn_patch_values, {21, 12, 19}};
static const synth_t *S = &k_fuzz_buck;

static void set_key(void *st, const char *key, int part, float v)
{
    const gf_param_t *p = gf_param_by_key(&fb_params, key);
    if (!p) {
        fprintf(stderr, "no such setting: %s\n", key);
        exit(2);
    }
    S->engine->set_param(st, gf_param_edit_id(p, (uint8_t)part), v);
}

typedef struct {
    void *st;
    int part;
} apply_ctx_t;

static void apply(void *ctx, const struct gf_param *p, float v)
{
    apply_ctx_t *a = ctx;
    S->engine->set_param(a->st, gf_param_edit_id(p, (uint8_t)a->part), v);
}

static int patch_index(const char *s)
{
    char *end;
    long i = strtol(s, &end, 10);
    if (*end == 0 && i >= 0 && i < S->patches) return (int)i;
    for (int k = 0; k < S->patches; k++) {
        if (strcmp(S->names[k], s) == 0) return k;
    }
    fprintf(stderr, "no such patch: %s (fb_render --list)\n", s);
    exit(2);
}

typedef struct {
    double at;
    uint8_t status, d1, d2;
} note_ev_t;

static int cmp_ev(const void *a, const void *b)
{
    double x = ((const note_ev_t *)a)->at, y = ((const note_ev_t *)b)->at;
    return x < y ? -1 : x > y;
}

/* Formula Drum: a kit and its sequencer, at the kit's tempo. */
typedef struct {
    void *st;
} kit_ctx_t;
static void kit_set(void *ctx, const struct gf_param *p, uint8_t inst, float plain)
{
    fd_engine.set_param(((kit_ctx_t *)ctx)->st, (uint16_t)(p->id + (p->scope == GF_SCOPE_PART ? inst : 0)), plain);
}

static int render_drum(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "--list") == 0) {
        printf("kits:\n");
        for (int i = 0; i < FD_KIT_COUNT; i++) printf("  %d %s\n", i, fd_kit_names[i]);
        printf("sounds (part.patch):\n");
        for (int i = 0; i < FD_SOUND_COUNT; i++) printf("  %2d %s\n", i, fd_sound_names[i]);
        return 0;
    }
    if (argc < 2) {
        fprintf(stderr, "usage: fb_render --synth formula-drum out.wav [--kit N|NAME] [--pattern N] [--bars B] [--set key=value]...\n");
        return 2;
    }
    void *st = aligned_alloc(64, (fd_engine.state_size + 63u) & ~(size_t)63u);
    fd_engine.init(st, RATE);
    int kit = 0, pattern = 0;
    double bars = 4;
    for (int i = 2; i + 1 < argc; i += 2) {
        const char *a = argv[i], *v = argv[i + 1];
        if (!strcmp(a, "--kit")) {
            char *end;
            long k = strtol(v, &end, 10);
            kit = *end == 0 ? (int)k : -1;
            for (int j = 0; j < FD_KIT_COUNT && kit < 0; j++)
                if (!strcmp(fd_kit_names[j], v)) kit = j;
            if (kit < 0 || kit >= FD_KIT_COUNT) {
                fprintf(stderr, "no such kit: %s (fb_render --synth formula-drum --list)\n", v);
                return 2;
            }
        } else if (!strcmp(a, "--pattern")) {
            pattern = atoi(v) - 1;
        } else if (!strcmp(a, "--bars")) {
            bars = atof(v);
        } else if (strcmp(a, "--set") != 0) {
            fprintf(stderr, "unknown option %s\n", a);
            return 2;
        }
    }
    kit_ctx_t c = {st};
    fd_kit_values((uint8_t)kit, kit_set, &c);
    static gf_seq_data_t d;
    fd_kit_data((uint8_t)kit, &d);
    fd_data_load(st, &d);
    for (int i = 2; i + 1 < argc; i += 2) { /* --set after the kit (track settings: track 1) */
        if (strcmp(argv[i], "--set") != 0) continue;
        char key[64];
        const char *eq = strchr(argv[i + 1], '=');
        if (!eq || eq - argv[i + 1] >= (long)sizeof key) return 2;
        memcpy(key, argv[i + 1], (size_t)(eq - argv[i + 1]));
        key[eq - argv[i + 1]] = 0;
        const gf_param_t *p = gf_param_by_key(&fd_params, key);
        if (!p) {
            fprintf(stderr, "no such setting: %s\n", key);
            return 2;
        }
        fd_engine.set_param(st, p->id, (float)atof(eq + 1));
    }
    const gf_param_t *pp = gf_param_by_key(&fd_params, "seq.pattern"), *play = gf_param_by_key(&fd_params, "seq.play");
    fd_engine.set_param(st, pp->id, (float)(pattern < 0 ? 0 : pattern));
    fd_engine.set_param(st, play->id, 1.f);
    float bpm = fd_engine.get_param(st, gf_param_by_key(&fd_params, "seq.bpm")->id);
    uint32_t frames = (uint32_t)((bars * 4 * 60.0 / bpm + 1.5) * RATE);
    float *l = malloc(frames * sizeof(float)), *r = malloc(frames * sizeof(float));
    uint32_t stop = (uint32_t)(bars * 4 * 60.0 / bpm * RATE);
    for (uint32_t pos = 0; pos < frames; pos += BLOCK) {
        if (pos >= stop) fd_engine.set_param(st, play->id, 0.f);
        fd_engine.render(st, l + pos, r + pos, frames - pos < BLOCK ? frames - pos : BLOCK);
    }
    double peak = 0, sum = 0;
    for (uint32_t i = 0; i < frames; i++) {
        double a = fabs(l[i]);
        peak = a > peak ? a : peak;
        sum += (double)l[i] * l[i];
    }
    if (!gf_wav_write(argv[1], l, r, frames, RATE)) {
        fprintf(stderr, "can't write %s\n", argv[1]);
        return 1;
    }
    printf("%s: %s pattern %d, %.0f BPM, %.2f s, peak %.3f, rms %.3f\n", argv[1], fd_kit_names[kit], pattern + 1, bpm,
           (double)frames / RATE, peak, sqrt(sum / frames));
    free(l), free(r), free(st);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 3 && strcmp(argv[1], "--synth") == 0 && strcmp(argv[2], "formula-drum") == 0)
        return render_drum(argc - 2, argv + 2);
    if (argc >= 3 && strcmp(argv[1], "--synth") == 0) {
        if (strcmp(argv[2], "gnomerheim") == 0) S = &k_gnomerheim;
        else if (strcmp(argv[2], "fuzz-buck") != 0) {
            fprintf(stderr, "no such synth: %s (fuzz-buck, gnomerheim, formula-drum)\n", argv[2]);
            return 2;
        }
        argc -= 2, argv += 2;
    }
    if (argc >= 2 && strcmp(argv[1], "--list") == 0) {
        for (int i = 0; i < S->patches; i++) printf("%2d %s\n", i, S->names[i]);
        return 0;
    }
    if (argc < 2) {
        fprintf(stderr, "usage: %s [--synth fuzz-buck|gnomerheim] out.wav [--patch N|NAME] [--part P] [--notes 48,55,64] [--hold S] [--tail S]\n"
                        "       [--set key=value]... [--ranger] [--bpm B] | --list\n",
                argv[0]);
        return 2;
    }
    void *st = aligned_alloc(16, (S->engine->state_size + 15u) & ~(size_t)15u);
    gf_host_init(&H, S->engine, st, RATE);
    /* parts listen on their channels (Part n = channel n): the demo's three parts, --part's */
    gf_host_set_param(&H, gf_param_by_key(&gf_host_params, "input.mode")->id, GF_INPUT_CHANNELS);
    const char *out = argv[1];
    int part = 0;
    double hold = 2.0, tail = 1.5, bpm = 120;
    const char *notes = NULL;
    bool demo = true;
    static note_ev_t ev[1024];
    int nev = 0;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--patch") && v) {
            apply_ctx_t c = {st, part};
            S->values((uint8_t)patch_index(v), apply, &c);
            i++;
        } else if (!strcmp(a, "--part") && v) {
            part = atoi(v) - 1;
            if (part < 0 || part >= GF_PARTS) part = 0;
            i++;
        } else if (!strcmp(a, "--notes") && v) {
            notes = v;
            demo = false;
            i++;
        } else if (!strcmp(a, "--hold") && v) {
            hold = atof(v);
            i++;
        } else if (!strcmp(a, "--tail") && v) {
            tail = atof(v);
            i++;
        } else if (!strcmp(a, "--bpm") && v) {
            bpm = atof(v);
            i++;
        } else if (!strcmp(a, "--set") && v) {
            char key[64];
            const char *eq = strchr(v, '=');
            if (!eq || eq - v >= (long)sizeof key) {
                fprintf(stderr, "--set key=value\n");
                return 2;
            }
            memcpy(key, v, (size_t)(eq - v));
            key[eq - v] = 0;
            set_key(st, key, part, (float)atof(eq + 1));
            i++;
        } else if (!strcmp(a, "--ranger")) {
            gf_host_set_param(&H, gf_param_by_key(&gf_host_params, "ranger.on")->id, 1);
        } else {
            fprintf(stderr, "unknown option %s\n", a);
            return 2;
        }
    }
    if (demo) {
        /* Part 1 pad (BINAURAL_PAD), Part 2 bass (BUZZ_BUCK), Part 3 lead (SUPERSAW_LEAD). */
        set_key(st, "part.on", 2, 1);
        apply_ctx_t c1 = {st, 0}, c2 = {st, 1}, c3 = {st, 2};
        S->values(S->demo[0], apply, &c1);
        S->values(S->demo[1], apply, &c2);
        S->values(S->demo[2], apply, &c3);
        static const uint8_t chords[4][3] = {{57, 60, 64}, {53, 57, 60}, {48, 55, 64}, {55, 59, 62}};
        double bar = 4 * 60.0 / bpm;
        for (int b = 0; b < 4; b++) {
            for (int k = 0; k < 3; k++) {
                ev[nev++] = (note_ev_t){b * bar, 0x90, chords[b][k], 90};
                ev[nev++] = (note_ev_t){(b + 1) * bar - 0.05, 0x80, chords[b][k], 0};
            }
            for (int e = 0; e < 8; e++) {
                double t = b * bar + e * bar / 8;
                uint8_t root = (uint8_t)(chords[b][0] - 24 + (e % 4 == 3 ? 12 : 0));
                ev[nev++] = (note_ev_t){t, 0x91, root, (uint8_t)(e % 2 ? 80 : 115)};
                ev[nev++] = (note_ev_t){t + bar / 8 * 0.6, 0x81, root, 0};
            }
            static const uint8_t lead[4][4] = {{76, 79, 81, 79}, {77, 76, 72, 74}, {76, 79, 84, 83}, {79, 78, 74, 71}};
            for (int q = 0; q < 4; q++) {
                ev[nev++] = (note_ev_t){b * bar + q * bar / 4, 0x92, lead[b][q], 100};
                ev[nev++] = (note_ev_t){b * bar + (q + 0.9) * bar / 4, 0x82, lead[b][q], 0};
            }
        }
        hold = 4 * bar;
    } else {
        set_key(st, "part.on", part, 1);
        for (const char *p = notes; p && *p;) {
            int n = atoi(p);
            uint8_t ch = (uint8_t)part;
            ev[nev++] = (note_ev_t){0, (uint8_t)(0x90 | ch), (uint8_t)n, 100};
            ev[nev++] = (note_ev_t){hold, (uint8_t)(0x80 | ch), (uint8_t)n, 0};
            p = strchr(p, ',');
            if (p) p++;
        }
    }
    qsort(ev, (size_t)nev, sizeof ev[0], cmp_ev);
    mr_plugin_set_transport(&H.mr, (uint32_t)(60e6 / bpm), false, 0, 0, false);
    uint32_t frames = (uint32_t)((hold + tail) * RATE);
    float *l = malloc(frames * sizeof(float)), *r = malloc(frames * sizeof(float));
    int next = 0;
    for (uint32_t pos = 0; pos < frames; pos += BLOCK) {
        uint32_t n = frames - pos < BLOCK ? frames - pos : BLOCK;
        mr_plugin_event_t in[64];
        uint32_t k = 0;
        while (next < nev && ev[next].at * RATE < pos + n && k < 64) {
            double at = ev[next].at * RATE - pos;
            in[k++] = (mr_plugin_event_t){(uint32_t)(at < 0 ? 0 : at), 3, {ev[next].status, ev[next].d1, ev[next].d2}, 0};
            next++;
        }
        gf_host_process(&H, in, k, l + pos, r + pos, n);
    }
    double peak = 0, sum = 0;
    for (uint32_t i = 0; i < frames; i++) {
        double a = l[i] < 0 ? -l[i] : l[i];
        peak = a > peak ? a : peak;
        sum += (double)l[i] * l[i];
    }
    if (!gf_wav_write(out, l, r, frames, RATE)) {
        fprintf(stderr, "can't write %s\n", out);
        return 1;
    }
    printf("%s: %.2f s, peak %.3f, rms %.3f\n", out, (double)frames / RATE, peak, sqrt(sum / frames));
    free(l);
    free(r);
    free(st);
    return 0;
}
