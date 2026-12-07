/* test_gn_params.c - Gnomerheim's IDs are frozen (projects and presets store them).
 *
 * Adding a setting: append a row in gn_params.c with the next free ID, then append it here.
 * Never change a line below: if this fails, a stored ID or value would change meaning. */
#include <string.h>

#include "gn_engine.h"
#include "test.h"

typedef struct {
    const char *key;
    uint16_t id;
    uint8_t kind, count;
} frozen_t;

static const frozen_t k_frozen[] = {
    {"master.volume", 0, GF_KIND_FLOAT, 0},
    {"voices", 1, GF_KIND_LIST, GN_NUM_VOICE_CAPS},
    {"osc1.wave", 32, GF_KIND_LIST, 3},
    {"osc1.pw", 48, GF_KIND_FLOAT, 0},
    {"osc2.wave", 64, GF_KIND_LIST, 3},
    {"osc2.pw", 80, GF_KIND_FLOAT, 0},
    {"osc2.semi", 96, GF_KIND_INT, 0},
    {"osc2.detune", 112, GF_KIND_FLOAT, 0},
    {"osc2.sync", 128, GF_KIND_TOGGLE, 0},
    {"osc.mix", 144, GF_KIND_FLOAT, 0},
    {"osc.noise", 160, GF_KIND_FLOAT, 0},
    {"filter.cutoff", 176, GF_KIND_FLOAT, 0},
    {"filter.reso", 192, GF_KIND_FLOAT, 0},
    {"filter.mode", 208, GF_KIND_FLOAT, 0},
    {"filter.bp", 224, GF_KIND_TOGGLE, 0},
    {"filter.env", 240, GF_KIND_FLOAT, 0},
    {"filter.key", 256, GF_KIND_FLOAT, 0},
    {"fenv.attack", 272, GF_KIND_FLOAT, 0},
    {"fenv.decay", 288, GF_KIND_FLOAT, 0},
    {"fenv.sustain", 304, GF_KIND_FLOAT, 0},
    {"fenv.release", 320, GF_KIND_FLOAT, 0},
    {"amp.attack", 336, GF_KIND_FLOAT, 0},
    {"amp.decay", 352, GF_KIND_FLOAT, 0},
    {"amp.sustain", 368, GF_KIND_FLOAT, 0},
    {"amp.release", 384, GF_KIND_FLOAT, 0},
    {"amp.vel", 400, GF_KIND_FLOAT, 0},
    {"lfo.shape", 416, GF_KIND_LIST, 6},
    {"lfo.rate", 432, GF_KIND_FLOAT, 0},
    {"lfo.pitch", 448, GF_KIND_FLOAT, 0},
    {"lfo.pwm", 464, GF_KIND_FLOAT, 0},
    {"lfo.cutoff", 480, GF_KIND_FLOAT, 0},
    {"play.mode", 496, GF_KIND_LIST, 2},
    {"play.glide", 512, GF_KIND_FLOAT, 0},
    {"voice.slop", 528, GF_KIND_FLOAT, 0},
    {"voice.spread", 544, GF_KIND_FLOAT, 0},
    {"mod.bend", 560, GF_KIND_INT, 0},
    {"mod.wheel", 576, GF_KIND_FLOAT, 0},
    {"part.level", 592, GF_KIND_FLOAT, 0},
    {"part.pan", 608, GF_KIND_FLOAT, 0},
    {"part.mute", 624, GF_KIND_TOGGLE, 0},
    {"part.patch", 640, GF_KIND_LIST, GN_PATCH_COUNT},
    {"part.solo", 656, GF_KIND_TOGGLE, 0},
    {"part.on", 672, GF_KIND_TOGGLE, 0},
    {"part.safe", 688, GF_KIND_TOGGLE, 0},
    {"osc.xmod", 704, GF_KIND_FLOAT, 0},
    {"lfo.sync", 720, GF_KIND_LIST, 3},
    {"lfo.division", 736, GF_KIND_LIST, 15},
    {"lfo.delay", 752, GF_KIND_FLOAT, 0},
    {"lfo.dest.pitch", 768, GF_KIND_TOGGLE, 0},
    {"lfo.dest.cutoff", 784, GF_KIND_TOGGLE, 0},
    {"mod.pressure", 800, GF_KIND_FLOAT, 0},
    {"chorus.mode", 816, GF_KIND_LIST, 4},
    {"vintage", 832, GF_KIND_FLOAT, 0},
    {"filter.vel", 848, GF_KIND_FLOAT, 0},
    {"unison.detune", 864, GF_KIND_FLOAT, 0},
    {"voice.mode", 880, GF_KIND_LIST, 2},
    {"stereo.width", 896, GF_KIND_FLOAT, 0},
    {"stereo.motion", 912, GF_KIND_FLOAT, 0},
    {"stereo.rate", 928, GF_KIND_FLOAT, 0},
    {"part.nudge", 944, GF_KIND_FLOAT, 0},
    /* audio-reactive modulation (gf_mod.h) */
    {"mod1.source", 960, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"mod1.band", 976, GF_KIND_LIST, GF_MOD_NBANDS},
    {"mod1.dest", 992, GF_KIND_LIST, GN_MOD_NDEST},
    {"mod1.amount", 1008, GF_KIND_FLOAT, 0},
    {"mod1.attack", 1024, GF_KIND_FLOAT, 0},
    {"mod1.release", 1040, GF_KIND_FLOAT, 0},
    {"mod1.thresh", 1056, GF_KIND_FLOAT, 0},
    {"mod2.source", 1072, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"mod2.band", 1088, GF_KIND_LIST, GF_MOD_NBANDS},
    {"mod2.dest", 1104, GF_KIND_LIST, GN_MOD_NDEST},
    {"mod2.amount", 1120, GF_KIND_FLOAT, 0},
    {"mod2.attack", 1136, GF_KIND_FLOAT, 0},
    {"mod2.release", 1152, GF_KIND_FLOAT, 0},
    {"mod2.thresh", 1168, GF_KIND_FLOAT, 0},
    {"mod3.source", 1184, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"mod3.band", 1200, GF_KIND_LIST, GF_MOD_NBANDS},
    {"mod3.dest", 1216, GF_KIND_LIST, GN_MOD_NDEST},
    {"mod3.amount", 1232, GF_KIND_FLOAT, 0},
    {"mod3.attack", 1248, GF_KIND_FLOAT, 0},
    {"mod3.release", 1264, GF_KIND_FLOAT, 0},
    {"mod3.thresh", 1280, GF_KIND_FLOAT, 0},
    {"mod4.source", 1296, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"mod4.band", 1312, GF_KIND_LIST, GF_MOD_NBANDS},
    {"mod4.dest", 1328, GF_KIND_LIST, GN_MOD_NDEST},
    {"mod4.amount", 1344, GF_KIND_FLOAT, 0},
    {"mod4.attack", 1360, GF_KIND_FLOAT, 0},
    {"mod4.release", 1376, GF_KIND_FLOAT, 0},
    {"mod4.thresh", 1392, GF_KIND_FLOAT, 0},
    {"master.mod1.source", 1408, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"master.mod1.band", 1409, GF_KIND_LIST, GF_MOD_NBANDS},
    {"master.mod1.dest", 1410, GF_KIND_LIST, GN_MOD_NMDEST},
    {"master.mod1.amount", 1411, GF_KIND_FLOAT, 0},
    {"master.mod1.attack", 1412, GF_KIND_FLOAT, 0},
    {"master.mod1.release", 1413, GF_KIND_FLOAT, 0},
    {"master.mod1.thresh", 1414, GF_KIND_FLOAT, 0},
    {"master.mod2.source", 1415, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"master.mod2.band", 1416, GF_KIND_LIST, GF_MOD_NBANDS},
    {"master.mod2.dest", 1417, GF_KIND_LIST, GN_MOD_NMDEST},
    {"master.mod2.amount", 1418, GF_KIND_FLOAT, 0},
    {"master.mod2.attack", 1419, GF_KIND_FLOAT, 0},
    {"master.mod2.release", 1420, GF_KIND_FLOAT, 0},
    {"master.mod2.thresh", 1421, GF_KIND_FLOAT, 0},
    {"master.mod3.source", 1422, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"master.mod3.band", 1423, GF_KIND_LIST, GF_MOD_NBANDS},
    {"master.mod3.dest", 1424, GF_KIND_LIST, GN_MOD_NMDEST},
    {"master.mod3.amount", 1425, GF_KIND_FLOAT, 0},
    {"master.mod3.attack", 1426, GF_KIND_FLOAT, 0},
    {"master.mod3.release", 1427, GF_KIND_FLOAT, 0},
    {"master.mod3.thresh", 1428, GF_KIND_FLOAT, 0},
    {"master.mod4.source", 1429, GF_KIND_LIST, GF_MOD_NSRC_SYNTH},
    {"master.mod4.band", 1430, GF_KIND_LIST, GF_MOD_NBANDS},
    {"master.mod4.dest", 1431, GF_KIND_LIST, GN_MOD_NMDEST},
    {"master.mod4.amount", 1432, GF_KIND_FLOAT, 0},
    {"master.mod4.attack", 1433, GF_KIND_FLOAT, 0},
    {"master.mod4.release", 1434, GF_KIND_FLOAT, 0},
    {"master.mod4.thresh", 1435, GF_KIND_FLOAT, 0},
    {"part.output", 1436, GF_KIND_LIST, GF_OUT_NAMES_COUNT},
};

static void test_gn_frozen(void)
{
    size_t n = sizeof k_frozen / sizeof k_frozen[0];
    CHECK(gn_params.count >= n);
    for (size_t i = 0; i < n && i < gn_params.count; i++) {
        const gf_param_t *p = &gn_params.params[i];
        const frozen_t *f = &k_frozen[i];
        if (strcmp(p->key, f->key) != 0 || p->id != f->id || p->kind != f->kind ||
            (f->count && p->count != f->count)) {
            printf("        changed: %s (id %u)\n", f->key, f->id);
            CHECK(0);
        }
    }
    char why[96] = "";
    CHECK(gf_param_table_valid(&gn_params, why, sizeof why));
}

/* Every slot is used by exactly one row, so the engine stores every setting somewhere. */
static void test_gn_slots(void)
{
    int part_slots[GN_NP] = {0}, global_slots[GN_NG] = {0};
    for (size_t i = 0; i < gn_params.count; i++) {
        const gf_param_t *p = &gn_params.params[i];
        if (p->scope == GF_SCOPE_PART) part_slots[p->slot]++;
        else global_slots[p->slot]++;
    }
    for (int i = 0; i < GN_NP; i++) CHECK_EQ(part_slots[i], 1);
    for (int i = 0; i < GN_NG; i++) CHECK_EQ(global_slots[i], 1);
}

/* A patch sets the sound (every in-patch setting, in range) and its name, never the mixer. */
typedef struct {
    int sound, mixer, patch, bad;
} seen_t;

static void seen(void *ctx, const struct gf_param *p, float plain)
{
    seen_t *s = ctx;
    if (p->slot == GN_P_PATCH) s->patch++;
    else if (gn_param_in_patch(p)) s->sound++;
    else s->mixer++;
    if (plain < p->min || plain > p->max) s->bad++;
}

static void test_gn_patches(void)
{
    int sound = 0;
    for (size_t i = 0; i < gn_params.count; i++) sound += gn_param_in_patch(&gn_params.params[i]);
    for (uint8_t i = 0; i < GN_PATCH_COUNT; i++) {
        seen_t s = {0, 0, 0, 0};
        gn_patch_values(i, seen, &s);
        CHECK(strlen(gn_patch_names[i]) <= 16);
        CHECK_EQ(s.sound, sound);
        CHECK_EQ(s.mixer, 0);
        CHECK_EQ(s.patch, 1);
        CHECK_EQ(s.bad, 0);
        if (!gn_patch_valid(i)) printf("        %s: a bad key or value\n", gn_patch_names[i]);
        CHECK(gn_patch_valid(i));
    }
}

void run_gn_params_tests(void)
{
    RUN_TEST(test_gn_frozen);
    RUN_TEST(test_gn_slots);
    RUN_TEST(test_gn_patches);
}
