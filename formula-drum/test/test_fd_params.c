/* test_fd_params.c - Formula Drum's IDs are frozen (projects and presets store them).
 *
 * Adding a setting: append a row in fd_params.c with the next free ID in its block, then append it
 * here. Never change a line below: if this fails, a stored ID or value would change meaning. */
#include <string.h>

#include "fd_engine.h"
#include "test.h"

typedef struct {
    const char *key;
    uint16_t id;
    uint8_t kind, count;
} frozen_t;

static const frozen_t k_frozen[] = {
    {"master.volume", 0, GF_KIND_FLOAT, 0},
    {"master.drive", 1, GF_KIND_FLOAT, 0},
    {"master.comp", 2, GF_KIND_FLOAT, 0},
    {"master.eq.low", 3, GF_KIND_FLOAT, 0},
    {"master.eq.lowmid", 4, GF_KIND_FLOAT, 0},
    {"master.eq.highmid", 5, GF_KIND_FLOAT, 0},
    {"master.eq.high", 6, GF_KIND_FLOAT, 0},
    {"seq.play", 7, GF_KIND_TOGGLE, 0},
    {"seq.bpm", 8, GF_KIND_FLOAT, 0},
    {"seq.swing", 9, GF_KIND_FLOAT, 0},
    {"seq.pattern", 10, GF_KIND_LIST, 64},
    {"seq.fill", 11, GF_KIND_TOGGLE, 0},
    {"fill.every", 12, GF_KIND_LIST, 5},
    {"fill.style", 13, GF_KIND_FLOAT, 0},
    {"seq.rec", 14, GF_KIND_TOGGLE, 0},
    {"rec.quantize", 15, GF_KIND_FLOAT, 0},
    {"perf.fx", 16, GF_KIND_LIST, 11},
    {"perf.amount", 17, GF_KIND_FLOAT, 0},
    {"input.map", 18, GF_KIND_LIST, 2},
    {"seq.switch", 19, GF_KIND_LIST, 2},
    {"kit", 20, GF_KIND_LIST, 8},
    {"part.level", 64, GF_KIND_FLOAT, 0},
    {"part.pan", 80, GF_KIND_FLOAT, 0},
    {"part.mute", 96, GF_KIND_TOGGLE, 0},
    {"part.solo", 112, GF_KIND_TOGGLE, 0},
    {"part.on", 128, GF_KIND_TOGGLE, 0},
    {"part.safe", 144, GF_KIND_TOGGLE, 0},
    {"part.patch", 160, GF_KIND_LIST, 32},
    {"track.tune", 176, GF_KIND_FLOAT, 0},
    {"track.punch", 192, GF_KIND_FLOAT, 0},
    {"track.eq.low", 208, GF_KIND_FLOAT, 0},
    {"track.eq.mid", 224, GF_KIND_FLOAT, 0},
    {"track.eq.freq", 240, GF_KIND_FLOAT, 0},
    {"track.eq.high", 256, GF_KIND_FLOAT, 0},
    {"comp.threshold", 272, GF_KIND_FLOAT, 0},
    {"comp.ratio", 288, GF_KIND_FLOAT, 0},
    {"comp.attack", 304, GF_KIND_FLOAT, 0},
    {"comp.release", 320, GF_KIND_FLOAT, 0},
    {"comp.makeup", 336, GF_KIND_FLOAT, 0},
    {"track.filter", 352, GF_KIND_LIST, 4},
    {"track.cutoff", 368, GF_KIND_FLOAT, 0},
    {"track.reso", 384, GF_KIND_FLOAT, 0},
    {"track.vintage", 400, GF_KIND_FLOAT, 0},
    {"track.delay", 416, GF_KIND_FLOAT, 0},
    {"track.delay.time", 432, GF_KIND_LIST, 10},
    {"track.delay.fb", 448, GF_KIND_FLOAT, 0},
    {"track.reverb", 464, GF_KIND_FLOAT, 0},
    {"track.reverb.size", 480, GF_KIND_FLOAT, 0},
    {"track.reverb.damp", 496, GF_KIND_FLOAT, 0},
    {"track.choke", 512, GF_KIND_LIST, 5},
    {"track.note", 528, GF_KIND_INT, 0},
    {"track.accent", 544, GF_KIND_FLOAT, 0},
    {"ext.port", 832, GF_KIND_INT, 0},
    {"ext.channel", 848, GF_KIND_INT, 0},
    {"ext.note", 864, GF_KIND_INT, 0},
    {"ext.mute", 880, GF_KIND_TOGGLE, 0},
    {"ext.solo", 896, GF_KIND_TOGGLE, 0},
    {"ext.on", 912, GF_KIND_TOGGLE, 0},
    {"ext.safe", 928, GF_KIND_TOGGLE, 0},
    {"ext.level", 944, GF_KIND_FLOAT, 0},
    {"v1.on", 2000, GF_KIND_TOGGLE, 0},
    {"v1.model", 2016, GF_KIND_LIST, 9},
    {"v1.tune", 2032, GF_KIND_FLOAT, 0},
    {"v1.decay", 2048, GF_KIND_FLOAT, 0},
    {"v1.sweep", 2064, GF_KIND_FLOAT, 0},
    {"v1.sweep.time", 2080, GF_KIND_FLOAT, 0},
    {"v1.tone", 2096, GF_KIND_FLOAT, 0},
    {"v1.color", 2112, GF_KIND_FLOAT, 0},
    {"v1.snap", 2128, GF_KIND_FLOAT, 0},
    {"v1.drive", 2144, GF_KIND_FLOAT, 0},
    {"v1.level", 2160, GF_KIND_FLOAT, 0},
    {"v1.pan", 2176, GF_KIND_FLOAT, 0},
    {"v1.eq.low", 2192, GF_KIND_FLOAT, 0},
    {"v1.eq.mid", 2208, GF_KIND_FLOAT, 0},
    {"v1.eq.freq", 2224, GF_KIND_FLOAT, 0},
    {"v1.eq.high", 2240, GF_KIND_FLOAT, 0},
    {"v1.filter", 2256, GF_KIND_LIST, 4},
    {"v1.cutoff", 2272, GF_KIND_FLOAT, 0},
    {"v1.reso", 2288, GF_KIND_FLOAT, 0},
    {"v1.vintage", 2304, GF_KIND_FLOAT, 0},
    {"v1.delay", 2320, GF_KIND_FLOAT, 0},
    {"v1.delay.time", 2336, GF_KIND_LIST, 10},
    {"v1.delay.fb", 2352, GF_KIND_FLOAT, 0},
    {"v1.reverb", 2368, GF_KIND_FLOAT, 0},
    {"v1.reverb.size", 2384, GF_KIND_FLOAT, 0},
    {"v1.vel", 2400, GF_KIND_FLOAT, 0},
    {"v1.attack", 2416, GF_KIND_FLOAT, 0},
    {"v1.nudge", 2432, GF_KIND_FLOAT, 0},
    {"v2.on", 2768, GF_KIND_TOGGLE, 0},
    {"v2.model", 2784, GF_KIND_LIST, 9},
    {"v2.tune", 2800, GF_KIND_FLOAT, 0},
    {"v2.decay", 2816, GF_KIND_FLOAT, 0},
    {"v2.sweep", 2832, GF_KIND_FLOAT, 0},
    {"v2.sweep.time", 2848, GF_KIND_FLOAT, 0},
    {"v2.tone", 2864, GF_KIND_FLOAT, 0},
    {"v2.color", 2880, GF_KIND_FLOAT, 0},
    {"v2.snap", 2896, GF_KIND_FLOAT, 0},
    {"v2.drive", 2912, GF_KIND_FLOAT, 0},
    {"v2.level", 2928, GF_KIND_FLOAT, 0},
    {"v2.pan", 2944, GF_KIND_FLOAT, 0},
    {"v2.eq.low", 2960, GF_KIND_FLOAT, 0},
    {"v2.eq.mid", 2976, GF_KIND_FLOAT, 0},
    {"v2.eq.freq", 2992, GF_KIND_FLOAT, 0},
    {"v2.eq.high", 3008, GF_KIND_FLOAT, 0},
    {"v2.filter", 3024, GF_KIND_LIST, 4},
    {"v2.cutoff", 3040, GF_KIND_FLOAT, 0},
    {"v2.reso", 3056, GF_KIND_FLOAT, 0},
    {"v2.vintage", 3072, GF_KIND_FLOAT, 0},
    {"v2.delay", 3088, GF_KIND_FLOAT, 0},
    {"v2.delay.time", 3104, GF_KIND_LIST, 10},
    {"v2.delay.fb", 3120, GF_KIND_FLOAT, 0},
    {"v2.reverb", 3136, GF_KIND_FLOAT, 0},
    {"v2.reverb.size", 3152, GF_KIND_FLOAT, 0},
    {"v2.vel", 3168, GF_KIND_FLOAT, 0},
    {"v2.attack", 3184, GF_KIND_FLOAT, 0},
    {"v2.nudge", 3200, GF_KIND_FLOAT, 0},
    {"v3.on", 3536, GF_KIND_TOGGLE, 0},
    {"v3.model", 3552, GF_KIND_LIST, 9},
    {"v3.tune", 3568, GF_KIND_FLOAT, 0},
    {"v3.decay", 3584, GF_KIND_FLOAT, 0},
    {"v3.sweep", 3600, GF_KIND_FLOAT, 0},
    {"v3.sweep.time", 3616, GF_KIND_FLOAT, 0},
    {"v3.tone", 3632, GF_KIND_FLOAT, 0},
    {"v3.color", 3648, GF_KIND_FLOAT, 0},
    {"v3.snap", 3664, GF_KIND_FLOAT, 0},
    {"v3.drive", 3680, GF_KIND_FLOAT, 0},
    {"v3.level", 3696, GF_KIND_FLOAT, 0},
    {"v3.pan", 3712, GF_KIND_FLOAT, 0},
    {"v3.eq.low", 3728, GF_KIND_FLOAT, 0},
    {"v3.eq.mid", 3744, GF_KIND_FLOAT, 0},
    {"v3.eq.freq", 3760, GF_KIND_FLOAT, 0},
    {"v3.eq.high", 3776, GF_KIND_FLOAT, 0},
    {"v3.filter", 3792, GF_KIND_LIST, 4},
    {"v3.cutoff", 3808, GF_KIND_FLOAT, 0},
    {"v3.reso", 3824, GF_KIND_FLOAT, 0},
    {"v3.vintage", 3840, GF_KIND_FLOAT, 0},
    {"v3.delay", 3856, GF_KIND_FLOAT, 0},
    {"v3.delay.time", 3872, GF_KIND_LIST, 10},
    {"v3.delay.fb", 3888, GF_KIND_FLOAT, 0},
    {"v3.reverb", 3904, GF_KIND_FLOAT, 0},
    {"v3.reverb.size", 3920, GF_KIND_FLOAT, 0},
    {"v3.vel", 3936, GF_KIND_FLOAT, 0},
    {"v3.attack", 3952, GF_KIND_FLOAT, 0},
    {"v3.nudge", 3968, GF_KIND_FLOAT, 0},
    {"v4.on", 4304, GF_KIND_TOGGLE, 0},
    {"v4.model", 4320, GF_KIND_LIST, 9},
    {"v4.tune", 4336, GF_KIND_FLOAT, 0},
    {"v4.decay", 4352, GF_KIND_FLOAT, 0},
    {"v4.sweep", 4368, GF_KIND_FLOAT, 0},
    {"v4.sweep.time", 4384, GF_KIND_FLOAT, 0},
    {"v4.tone", 4400, GF_KIND_FLOAT, 0},
    {"v4.color", 4416, GF_KIND_FLOAT, 0},
    {"v4.snap", 4432, GF_KIND_FLOAT, 0},
    {"v4.drive", 4448, GF_KIND_FLOAT, 0},
    {"v4.level", 4464, GF_KIND_FLOAT, 0},
    {"v4.pan", 4480, GF_KIND_FLOAT, 0},
    {"v4.eq.low", 4496, GF_KIND_FLOAT, 0},
    {"v4.eq.mid", 4512, GF_KIND_FLOAT, 0},
    {"v4.eq.freq", 4528, GF_KIND_FLOAT, 0},
    {"v4.eq.high", 4544, GF_KIND_FLOAT, 0},
    {"v4.filter", 4560, GF_KIND_LIST, 4},
    {"v4.cutoff", 4576, GF_KIND_FLOAT, 0},
    {"v4.reso", 4592, GF_KIND_FLOAT, 0},
    {"v4.vintage", 4608, GF_KIND_FLOAT, 0},
    {"v4.delay", 4624, GF_KIND_FLOAT, 0},
    {"v4.delay.time", 4640, GF_KIND_LIST, 10},
    {"v4.delay.fb", 4656, GF_KIND_FLOAT, 0},
    {"v4.reverb", 4672, GF_KIND_FLOAT, 0},
    {"v4.reverb.size", 4688, GF_KIND_FLOAT, 0},
    {"v4.vel", 4704, GF_KIND_FLOAT, 0},
    {"v4.attack", 4720, GF_KIND_FLOAT, 0},
    {"v4.nudge", 4736, GF_KIND_FLOAT, 0},
    /* audio-reactive modulation (gf_mod.h) */
    {"mod1.source", 4752, GF_KIND_LIST, GF_MOD_NSRC_DRUM},
    {"mod1.band", 4768, GF_KIND_LIST, GF_MOD_NBANDS},
    {"mod1.dest", 4784, GF_KIND_LIST, FD_MOD_NDEST},
    {"mod1.amount", 4800, GF_KIND_FLOAT, 0},
    {"mod1.attack", 4816, GF_KIND_FLOAT, 0},
    {"mod1.release", 4832, GF_KIND_FLOAT, 0},
    {"mod1.thresh", 4848, GF_KIND_FLOAT, 0},
    {"mod2.source", 4864, GF_KIND_LIST, GF_MOD_NSRC_DRUM},
    {"mod2.band", 4880, GF_KIND_LIST, GF_MOD_NBANDS},
    {"mod2.dest", 4896, GF_KIND_LIST, FD_MOD_NDEST},
    {"mod2.amount", 4912, GF_KIND_FLOAT, 0},
    {"mod2.attack", 4928, GF_KIND_FLOAT, 0},
    {"mod2.release", 4944, GF_KIND_FLOAT, 0},
    {"mod2.thresh", 4960, GF_KIND_FLOAT, 0},
    {"mod3.source", 4976, GF_KIND_LIST, GF_MOD_NSRC_DRUM},
    {"mod3.band", 4992, GF_KIND_LIST, GF_MOD_NBANDS},
    {"mod3.dest", 5008, GF_KIND_LIST, FD_MOD_NDEST},
    {"mod3.amount", 5024, GF_KIND_FLOAT, 0},
    {"mod3.attack", 5040, GF_KIND_FLOAT, 0},
    {"mod3.release", 5056, GF_KIND_FLOAT, 0},
    {"mod3.thresh", 5072, GF_KIND_FLOAT, 0},
    {"mod4.source", 5088, GF_KIND_LIST, GF_MOD_NSRC_DRUM},
    {"mod4.band", 5104, GF_KIND_LIST, GF_MOD_NBANDS},
    {"mod4.dest", 5120, GF_KIND_LIST, FD_MOD_NDEST},
    {"mod4.amount", 5136, GF_KIND_FLOAT, 0},
    {"mod4.attack", 5152, GF_KIND_FLOAT, 0},
    {"mod4.release", 5168, GF_KIND_FLOAT, 0},
    {"mod4.thresh", 5184, GF_KIND_FLOAT, 0},
    {"master.mod1.source", 5200, GF_KIND_LIST, GF_MOD_NSRC_DRUM},
    {"master.mod1.band", 5201, GF_KIND_LIST, GF_MOD_NBANDS},
    {"master.mod1.dest", 5202, GF_KIND_LIST, FD_MOD_NMDEST},
    {"master.mod1.amount", 5203, GF_KIND_FLOAT, 0},
    {"master.mod1.attack", 5204, GF_KIND_FLOAT, 0},
    {"master.mod1.release", 5205, GF_KIND_FLOAT, 0},
    {"master.mod1.thresh", 5206, GF_KIND_FLOAT, 0},
    {"master.mod2.source", 5207, GF_KIND_LIST, GF_MOD_NSRC_DRUM},
    {"master.mod2.band", 5208, GF_KIND_LIST, GF_MOD_NBANDS},
    {"master.mod2.dest", 5209, GF_KIND_LIST, FD_MOD_NMDEST},
    {"master.mod2.amount", 5210, GF_KIND_FLOAT, 0},
    {"master.mod2.attack", 5211, GF_KIND_FLOAT, 0},
    {"master.mod2.release", 5212, GF_KIND_FLOAT, 0},
    {"master.mod2.thresh", 5213, GF_KIND_FLOAT, 0},
    {"master.mod3.source", 5214, GF_KIND_LIST, GF_MOD_NSRC_DRUM},
    {"master.mod3.band", 5215, GF_KIND_LIST, GF_MOD_NBANDS},
    {"master.mod3.dest", 5216, GF_KIND_LIST, FD_MOD_NMDEST},
    {"master.mod3.amount", 5217, GF_KIND_FLOAT, 0},
    {"master.mod3.attack", 5218, GF_KIND_FLOAT, 0},
    {"master.mod3.release", 5219, GF_KIND_FLOAT, 0},
    {"master.mod3.thresh", 5220, GF_KIND_FLOAT, 0},
    {"master.mod4.source", 5221, GF_KIND_LIST, GF_MOD_NSRC_DRUM},
    {"master.mod4.band", 5222, GF_KIND_LIST, GF_MOD_NBANDS},
    {"master.mod4.dest", 5223, GF_KIND_LIST, FD_MOD_NMDEST},
    {"master.mod4.amount", 5224, GF_KIND_FLOAT, 0},
    {"master.mod4.attack", 5225, GF_KIND_FLOAT, 0},
    {"master.mod4.release", 5226, GF_KIND_FLOAT, 0},
    {"master.mod4.thresh", 5227, GF_KIND_FLOAT, 0},
    {"part.output", 5228, GF_KIND_LIST, GF_OUT_NAMES_COUNT},
};

static void test_fd_ids_frozen(void)
{
    size_t n = sizeof k_frozen / sizeof k_frozen[0];
    CHECK(fd_params.count >= n);
    for (size_t i = 0; i < n; i++) {
        const gf_param_t *p = gf_param_by_key(&fd_params, k_frozen[i].key);
        CHECK(p != NULL);
        if (!p) continue;
        CHECK_EQ(p->id, k_frozen[i].id);
        CHECK_EQ(p->kind, k_frozen[i].kind);
        if (p->kind == GF_KIND_LIST) CHECK_EQ(p->count, k_frozen[i].count);
    }
}

static void test_fd_table(void)
{
    char why[96] = "";
    CHECK(gf_param_table_valid(&fd_params, why, sizeof why));
    if (why[0]) printf("        %s\n", why);
    for (size_t i = 0; i < fd_params.count; i++) {
        const gf_param_t *p = &fd_params.params[i];
        CHECK(strlen(p->short_name) <= 8);
        /* a row's instances never straddle 2000 (the VST3 shell moves IDs >= 2000 elsewhere) */
        uint16_t last = (uint16_t)(p->id + gf_param_instances(p) - 1);
        CHECK(!(p->id < 2000 && last >= 2000));
    }
    /* the drum map's defaults: General MIDI */
    const gf_param_t *note = gf_param_by_key(&fd_params, "track.note");
    CHECK_EQ(gf_param_default(note, 0), 36);
    CHECK_EQ(gf_param_default(note, 1), 38);
    CHECK_EQ(gf_param_default(note, 2), 42);
    /* every voice layer has the same rows */
    for (int l = 2; l <= 4; l++) {
        char k[32];
        snprintf(k, sizeof k, "v%d.reverb.size", l);
        CHECK(gf_param_by_key(&fd_params, k) != NULL);
    }
}

static void test_fd_factory(void)
{
    for (uint8_t i = 0; i < FD_SOUND_COUNT; i++) {
        bool ok = fd_sound_valid(i);
        CHECK(ok);
        if (!ok) printf("        sound %s\n", fd_sound_names[i]);
    }
    for (uint8_t k = 0; k < FD_KIT_COUNT; k++) {
        static gf_seq_data_t d;
        fd_kit_data(k, &d);
        CHECK(!gf_seq_pattern_empty(&d.pat[0]));
    }
}

void run_fd_params_tests(void)
{
    RUN_TEST(test_fd_ids_frozen);
    RUN_TEST(test_fd_table);
    RUN_TEST(test_fd_factory);
}
