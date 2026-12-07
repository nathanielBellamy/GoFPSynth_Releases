/* test_fb_params.c - Fuzz Buck's IDs are frozen (projects and presets store them).
 *
 * Adding a setting: append a row in fb_params.c with the next free ID, then append it here.
 * Never change a line below: if this fails, a stored ID or value would change meaning. */
#include <string.h>

#include "fb_engine.h"
#include "fb_patches.h"
#include "test.h"

typedef struct {
    const char *key;
    uint16_t id;
    uint8_t kind, count;
} frozen_t;

static const frozen_t k_frozen[] = {
    {"master.volume", 0, GF_KIND_FLOAT, 0},  {"chorus.rate", 1, GF_KIND_FLOAT, 0},
    {"chorus.depth", 2, GF_KIND_FLOAT, 0},   {"chorus.level", 3, GF_KIND_FLOAT, 0},
    {"reverb.size", 4, GF_KIND_FLOAT, 0},    {"reverb.damp", 5, GF_KIND_FLOAT, 0},
    {"reverb.level", 6, GF_KIND_FLOAT, 0},   {"voices", 7, GF_KIND_LIST, FB_NUM_VOICE_CAPS},
    {"osc.saws", 32, GF_KIND_LIST, 4},
    {"osc.detune", 48, GF_KIND_FLOAT, 0},    {"osc.mix", 64, GF_KIND_FLOAT, 0},
    {"osc.sub", 80, GF_KIND_FLOAT, 0},       {"osc.noise", 96, GF_KIND_FLOAT, 0},
    {"osc.phase", 112, GF_KIND_LIST, 3},     {"osc.octave", 128, GF_KIND_INT, 0},
    {"osc.tune", 144, GF_KIND_INT, 0},       {"osc.fine", 160, GF_KIND_FLOAT, 0},
    {"voice.drive", 176, GF_KIND_FLOAT, 0},  {"voice.fold", 192, GF_KIND_FLOAT, 0},
    {"filter.mode", 208, GF_KIND_LIST, 4},   {"filter.cutoff", 224, GF_KIND_FLOAT, 0},
    {"filter.reso", 240, GF_KIND_FLOAT, 0},  {"filter.env", 256, GF_KIND_FLOAT, 0},
    {"filter.key", 272, GF_KIND_FLOAT, 0},   {"filter.vel", 288, GF_KIND_FLOAT, 0},
    {"fenv.attack", 304, GF_KIND_FLOAT, 0},  {"fenv.decay", 320, GF_KIND_FLOAT, 0},
    {"fenv.sustain", 336, GF_KIND_FLOAT, 0}, {"fenv.release", 352, GF_KIND_FLOAT, 0},
    {"amp.attack", 368, GF_KIND_FLOAT, 0},   {"amp.decay", 384, GF_KIND_FLOAT, 0},
    {"amp.sustain", 400, GF_KIND_FLOAT, 0},  {"amp.release", 416, GF_KIND_FLOAT, 0},
    {"amp.vel", 432, GF_KIND_FLOAT, 0},      {"lfo.shape", 448, GF_KIND_LIST, 6},
    {"lfo.rate", 464, GF_KIND_FLOAT, 0},     {"lfo.delay", 480, GF_KIND_FLOAT, 0},
    {"lfo.sync", 496, GF_KIND_LIST, 3},      {"lfo.pitch", 512, GF_KIND_FLOAT, 0},
    {"lfo.cutoff", 528, GF_KIND_FLOAT, 0},   {"lfo.amp", 544, GF_KIND_FLOAT, 0},
    {"lfo.detune", 560, GF_KIND_FLOAT, 0},   {"mod.wheel", 576, GF_KIND_FLOAT, 0},
    {"mod.pressure", 592, GF_KIND_FLOAT, 0}, {"mod.bend", 608, GF_KIND_INT, 0},
    {"play.mode", 624, GF_KIND_LIST, 3},     {"play.glide", 640, GF_KIND_FLOAT, 0},
    {"voice.mode", 656, GF_KIND_LIST, 2},    {"stereo.width", 672, GF_KIND_FLOAT, 0},
    {"stereo.motion", 688, GF_KIND_FLOAT, 0}, {"stereo.rate", 704, GF_KIND_FLOAT, 0},
    {"drift", 720, GF_KIND_FLOAT, 0},        {"fuzz.drive", 736, GF_KIND_FLOAT, 0},
    {"fuzz.crush", 752, GF_KIND_FLOAT, 0},   {"fuzz.tone", 768, GF_KIND_FLOAT, 0},
    {"fuzz.mix", 784, GF_KIND_FLOAT, 0},     {"fuzz.glitch", 800, GF_KIND_FLOAT, 0},
    {"part.level", 816, GF_KIND_FLOAT, 0},   {"part.pan", 832, GF_KIND_FLOAT, 0},
    {"part.mute", 848, GF_KIND_TOGGLE, 0},   {"part.chorus", 864, GF_KIND_FLOAT, 0},
    {"part.reverb", 880, GF_KIND_FLOAT, 0},  {"part.patch", 896, GF_KIND_LIST, FB_PATCH_COUNT},
    {"part.solo", 912, GF_KIND_TOGGLE, 0},    {"part.on", 928, GF_KIND_TOGGLE, 0},
    {"part.safe", 944, GF_KIND_TOGGLE, 0},    {"lfo.division", 960, GF_KIND_LIST, FB_NUM_LDIVS},
    {"vintage", 976, GF_KIND_FLOAT, 0},      {"part.nudge", 992, GF_KIND_FLOAT, 0},
    /* audio-reactive modulation (gf_mod.h) */
    {"mod1.source", 1008, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"mod1.band", 1024, GF_KIND_LIST, GF_MOD_NBANDS},
    {"mod1.dest", 1040, GF_KIND_LIST, FB_MOD_NDEST},
    {"mod1.amount", 1056, GF_KIND_FLOAT, 0},
    {"mod1.attack", 1072, GF_KIND_FLOAT, 0},
    {"mod1.release", 1088, GF_KIND_FLOAT, 0},
    {"mod1.thresh", 1104, GF_KIND_FLOAT, 0},
    {"mod2.source", 1120, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"mod2.band", 1136, GF_KIND_LIST, GF_MOD_NBANDS},
    {"mod2.dest", 1152, GF_KIND_LIST, FB_MOD_NDEST},
    {"mod2.amount", 1168, GF_KIND_FLOAT, 0},
    {"mod2.attack", 1184, GF_KIND_FLOAT, 0},
    {"mod2.release", 1200, GF_KIND_FLOAT, 0},
    {"mod2.thresh", 1216, GF_KIND_FLOAT, 0},
    {"mod3.source", 1232, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"mod3.band", 1248, GF_KIND_LIST, GF_MOD_NBANDS},
    {"mod3.dest", 1264, GF_KIND_LIST, FB_MOD_NDEST},
    {"mod3.amount", 1280, GF_KIND_FLOAT, 0},
    {"mod3.attack", 1296, GF_KIND_FLOAT, 0},
    {"mod3.release", 1312, GF_KIND_FLOAT, 0},
    {"mod3.thresh", 1328, GF_KIND_FLOAT, 0},
    {"mod4.source", 1344, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"mod4.band", 1360, GF_KIND_LIST, GF_MOD_NBANDS},
    {"mod4.dest", 1376, GF_KIND_LIST, FB_MOD_NDEST},
    {"mod4.amount", 1392, GF_KIND_FLOAT, 0},
    {"mod4.attack", 1408, GF_KIND_FLOAT, 0},
    {"mod4.release", 1424, GF_KIND_FLOAT, 0},
    {"mod4.thresh", 1440, GF_KIND_FLOAT, 0},
    {"master.mod1.source", 1456, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"master.mod1.band", 1457, GF_KIND_LIST, GF_MOD_NBANDS},
    {"master.mod1.dest", 1458, GF_KIND_LIST, FB_MOD_NMDEST},
    {"master.mod1.amount", 1459, GF_KIND_FLOAT, 0},
    {"master.mod1.attack", 1460, GF_KIND_FLOAT, 0},
    {"master.mod1.release", 1461, GF_KIND_FLOAT, 0},
    {"master.mod1.thresh", 1462, GF_KIND_FLOAT, 0},
    {"master.mod2.source", 1463, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"master.mod2.band", 1464, GF_KIND_LIST, GF_MOD_NBANDS},
    {"master.mod2.dest", 1465, GF_KIND_LIST, FB_MOD_NMDEST},
    {"master.mod2.amount", 1466, GF_KIND_FLOAT, 0},
    {"master.mod2.attack", 1467, GF_KIND_FLOAT, 0},
    {"master.mod2.release", 1468, GF_KIND_FLOAT, 0},
    {"master.mod2.thresh", 1469, GF_KIND_FLOAT, 0},
    {"master.mod3.source", 1470, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"master.mod3.band", 1471, GF_KIND_LIST, GF_MOD_NBANDS},
    {"master.mod3.dest", 1472, GF_KIND_LIST, FB_MOD_NMDEST},
    {"master.mod3.amount", 1473, GF_KIND_FLOAT, 0},
    {"master.mod3.attack", 1474, GF_KIND_FLOAT, 0},
    {"master.mod3.release", 1475, GF_KIND_FLOAT, 0},
    {"master.mod3.thresh", 1476, GF_KIND_FLOAT, 0},
    {"master.mod4.source", 1477, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"master.mod4.band", 1478, GF_KIND_LIST, GF_MOD_NBANDS},
    {"master.mod4.dest", 1479, GF_KIND_LIST, FB_MOD_NMDEST},
    {"master.mod4.amount", 1480, GF_KIND_FLOAT, 0},
    {"master.mod4.attack", 1481, GF_KIND_FLOAT, 0},
    {"master.mod4.release", 1482, GF_KIND_FLOAT, 0},
    {"master.mod4.thresh", 1483, GF_KIND_FLOAT, 0},
    {"part.output", 1484, GF_KIND_LIST, GF_OUT_NAMES_COUNT},
};

static void test_frozen(void)
{
    size_t n = sizeof k_frozen / sizeof k_frozen[0];
    CHECK_EQ(fb_params.count, n);
    for (size_t i = 0; i < n && i < fb_params.count; i++) {
        const gf_param_t *p = &fb_params.params[i];
        const frozen_t *f = &k_frozen[i];
        if (strcmp(p->key, f->key) != 0 || p->id != f->id || p->kind != f->kind ||
            (f->count && p->count != f->count)) {
            printf("        changed: %s (id %u)\n", f->key, f->id);
            CHECK(0);
        }
    }
}

/* Every slot is used by exactly one row, so the engine stores every setting somewhere. */
static void test_slots(void)
{
    int part_slots[FB_NP] = {0}, global_slots[FB_NG] = {0};
    for (size_t i = 0; i < fb_params.count; i++) {
        const gf_param_t *p = &fb_params.params[i];
        if (p->scope == GF_SCOPE_PART) part_slots[p->slot]++;
        else global_slots[p->slot]++;
    }
    for (int i = 0; i < FB_NP; i++) CHECK_EQ(part_slots[i], 1);
    for (int i = 0; i < FB_NG; i++) CHECK_EQ(global_slots[i], 1);
}

/* Patches name only real settings of the sound, with values in range. */
static void test_patch_keys(void)
{
    for (int i = 0; i < FB_PATCH_COUNT; i++) {
        const fb_patch_t *pt = &fb_patches[i];
        CHECK(strlen(pt->name) <= 16);
        CHECK(strcmp(pt->name, fb_patch_names[i]) == 0);
        for (int k = 0; k < pt->count; k++) {
            const gf_param_t *p = gf_param_by_key(&fb_params, pt->values[k].key);
            if (!p || !fb_param_in_patch(p) || pt->values[k].value < p->min || pt->values[k].value > p->max) {
                printf("        %s: bad %s\n", pt->name, pt->values[k].key);
                CHECK(0);
            }
        }
    }
}

void run_fb_params_tests(void)
{
    RUN_TEST(test_frozen);
    RUN_TEST(test_slots);
    RUN_TEST(test_patch_keys);
}
