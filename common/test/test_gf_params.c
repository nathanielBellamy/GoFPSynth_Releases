/* test_gf_params.c - the param-table machinery (gf_params.h): mapping, text, lookups. */
#include <math.h>
#include <string.h>

#include "fb_engine.h"
#include "gf_host.h"
#include "gf_params.h"
#include "gf_mix.h"
#include "test.h"

static const gf_param_t *fb(const char *key) { return gf_param_by_key(&fb_params, key); }

static void test_tables_valid(void)
{
    char why[128];
    CHECK(gf_param_table_valid(&fb_params, why, sizeof why));
    if (why[0]) printf("        fb_params: %s\n", why);
    CHECK(gf_param_table_valid(&gf_host_params, why, sizeof why));
    if (why[0]) printf("        gf_host_params: %s\n", why);
}

static void test_find(void)
{
    uint8_t inst = 99;
    const gf_param_t *cut = fb("filter.cutoff");
    CHECK(gf_param_find(&fb_params, (uint16_t)(cut->id + 5), &inst) == cut);
    CHECK_EQ(inst, 5);
    CHECK(gf_param_find(&fb_params, fb_params.id_end, NULL) == NULL);
    CHECK(gf_param_find(&fb_params, 20, NULL) == NULL); /* a gap in the globals */
    CHECK_EQ(gf_param_edit_id(cut, 3), cut->id + 3);
    CHECK_EQ(gf_param_edit_id(fb("master.volume"), 3), fb("master.volume")->id);
    /* every instance of every row is found */
    for (size_t i = 0; i < fb_params.count; i++) {
        const gf_param_t *p = &fb_params.params[i];
        for (uint8_t k = 0; k < gf_param_instances(p); k++) {
            uint8_t got = 0;
            CHECK(gf_param_find(&fb_params, (uint16_t)(p->id + k), &got) == p && got == k);
        }
    }
}

static void test_mapping(void)
{
    const gf_param_t *cut = fb("filter.cutoff"), *saws = fb("osc.saws"), *att = fb("amp.attack");
    CHECK_NEAR(gf_param_to_plain(cut, 0), 20, 1e-3);
    CHECK_NEAR(gf_param_to_plain(cut, 1), 20000, 0.5);
    CHECK_NEAR(gf_param_to_plain(cut, 0.5), sqrt(20.0 * 20000.0), 0.5); /* exponential */
    CHECK_EQ((int)gf_param_to_plain(saws, 0.34), 1);
    CHECK_EQ((int)gf_param_to_plain(saws, 1), 3);
    /* round trips */
    for (size_t i = 0; i < fb_params.count; i++) {
        const gf_param_t *p = &fb_params.params[i];
        for (double n = 0; n <= 1.0; n += 0.125) {
            float v = gf_param_to_plain(p, n);
            double back = gf_param_to_norm(p, v);
            if (gf_param_steps(p)) CHECK_NEAR(gf_param_to_plain(p, back), v, 1e-6);
            else CHECK_NEAR(back, n, 1e-4);
        }
        CHECK(gf_param_default(p, 0) >= p->min && gf_param_default(p, 0) <= p->max);
    }
    CHECK_NEAR(gf_param_to_plain(att, gf_param_to_norm(att, 0.004f)), 0.004, 1e-6);
    CHECK_NEAR(gf_param_clamp(cut, 1e9f), 20000, 0);
    CHECK_NEAR(gf_param_clamp(cut, NAN), cut->def, 0);
}

/* Volume faders (GF_CURVE_FADER, user 2026-11-24): default at 75 % = 0 dB, +6 dB at the top,
 * and the travel spread evenly: the top quarter is only 6 dB of it (it was 16.5 dB). */
static void test_fader(void)
{
    const gf_param_t *lv = fb("part.level"), *ms = fb("master.volume");
    CHECK_NEAR(gf_param_to_norm(lv, gf_param_default(lv, 0)), 0.75, 1e-6);
    CHECK_NEAR(gf_param_to_norm(ms, gf_param_default(ms, 0)), 0.75, 1e-6);
    CHECK_NEAR(gf_param_to_plain(lv, 1.0), 6, 1e-4);
    CHECK_NEAR(gf_param_to_plain(lv, 0.75), 0, 1e-4);
    CHECK_NEAR(gf_param_to_plain(lv, 0.5), 40 * log10(0.5 / 0.75), 1e-3);  /* -7.0 dB */
    CHECK_NEAR(gf_param_to_plain(lv, 0.25), 40 * log10(0.25 / 0.75), 1e-3); /* -19.1 dB */
    CHECK_NEAR(gf_param_to_plain(lv, 0.0), -60, 0);                          /* "-inf" */
    CHECK_NEAR(gf_param_to_plain(lv, 0.01), -60, 0);
    float prev = -1000;
    for (int i = 0; i <= 1000; i++) {
        float v = gf_param_to_plain(lv, i / 1000.0);
        CHECK(v >= prev);
        prev = v;
    }
    for (float db = -59.f; db <= 6.f; db += 0.5f) CHECK_NEAR(gf_param_to_plain(lv, gf_param_to_norm(lv, db)), db, 1e-3);
}

static void check_text(const gf_param_t *p, float v, const char *want)
{
    char buf[32];
    gf_param_format(p, v, buf, sizeof buf);
    if (strcmp(buf, want) != 0) printf("        %s: %g -> \"%s\", want \"%s\"\n", p->key, v, buf, want);
    CHECK(strcmp(buf, want) == 0);
}

static void test_format(void)
{
    check_text(fb("filter.cutoff"), 440, "440 Hz");
    check_text(fb("filter.cutoff"), 1234, "1.23 kHz");
    check_text(fb("filter.cutoff"), 20000, "20.0 kHz");
    check_text(fb("amp.attack"), 0.004f, "4.00 ms");
    check_text(fb("amp.release"), 2.5f, "2.50 s");
    check_text(fb("amp.decay"), 0.35f, "350 ms");
    check_text(fb("osc.detune"), 0.35f, "35 %");
    check_text(fb("filter.env"), -0.5f, "-50 %");
    check_text(fb("filter.env"), 0.25f, "+25 %");
    check_text(fb("master.volume"), -60, "-inf");
    check_text(fb("master.volume"), -3, "-3.0 dB");
    check_text(fb("master.volume"), 2, "+2.0 dB");
    check_text(fb("part.pan"), 0, "C");
    check_text(fb("part.pan"), -0.4f, "L 40");
    check_text(fb("osc.tune"), 7, "+7 st");
    check_text(fb("osc.octave"), -1, "-1 oct");
    check_text(fb("osc.fine"), -12, "-12 ct");
    check_text(fb("filter.mode"), 2, "BP12");
    check_text(fb("osc.saws"), 3, "7");
    check_text(fb("part.mute"), 1, "On");
    check_text(fb("lfo.pitch"), 0.25f, "+0.25 st");
}

static void test_parse(void)
{
    float v = 0;
    CHECK(gf_param_parse(fb("filter.cutoff"), "1.2k", &v));
    CHECK_NEAR(v, 1200, 0.01);
    CHECK(gf_param_parse(fb("amp.attack"), "350 ms", &v));
    CHECK_NEAR(v, 0.35, 1e-6);
    CHECK(gf_param_parse(fb("filter.mode"), "hp12", &v));
    CHECK_EQ((int)v, 3);
    CHECK(gf_param_parse(fb("osc.detune"), "40 %", &v));
    CHECK_NEAR(v, 0.4, 1e-6);
    CHECK(gf_param_parse(fb("part.pan"), "R 25", &v));
    CHECK_NEAR(v, 0.25, 1e-6);
    CHECK(gf_param_parse(fb("master.volume"), "-inf", &v));
    CHECK_NEAR(v, -60, 0);
    CHECK(!gf_param_parse(fb("filter.mode"), "LP36", &v));
    CHECK(!gf_param_parse(fb("filter.cutoff"), "loud", &v));
}

/* gf_mix.h: the mixer rules, and UNSOLO's / UNMUTE's toggle (2, 4, 7, 10 -> none -> 2, 4, 7, 10). */
static void test_mix_rules(void)
{
    CHECK(gf_part_audible(true, false, false, 0, 3));
    CHECK(!gf_part_audible(false, false, false, 0, 3)); /* disabled */
    CHECK(!gf_part_audible(true, true, false, 0, 3));   /* muted */
    CHECK(!gf_part_audible(true, false, false, 0x1, 3)); /* someone else soloed */
    CHECK(gf_part_audible(true, false, false, 0x8, 3));  /* soloed */
    CHECK(gf_part_audible(true, false, true, 0x1, 3));   /* solo safe */
    CHECK(gf_part_audible(true, true, false, 0x8, 3));   /* soloed and muted: solo wins */
    CHECK(gf_part_audible(true, true, true, 0x8, 3));
    CHECK(!gf_part_audible(true, true, true, 0x1, 3));   /* solo safe, but muted: muted */
    CHECK(!gf_part_audible(false, false, false, 0x8, 3)); /* soloed, but disabled: off */
    uint16_t memory = 0, solo = (1u << 1) | (1u << 3) | (1u << 6) | (1u << 9);
    uint16_t cleared = gf_solo_toggle(solo, &memory);
    CHECK_EQ(cleared, 0);
    CHECK_EQ(gf_solo_toggle(cleared, &memory), solo);
    CHECK_EQ(gf_solo_toggle(0, &(uint16_t){0}), 0); /* nothing to bring back */
    uint16_t mute_memory = 0, mute = (1u << 0) | (1u << 5);
    CHECK_EQ(gf_mute_toggle(mute, &mute_memory), 0);
    CHECK_EQ(memory, solo); /* separate memories */
    CHECK_EQ(gf_mute_toggle(0, &mute_memory), mute);
}

void run_gf_params_tests(void)
{
    RUN_TEST(test_fader);
    RUN_TEST(test_tables_valid);
    RUN_TEST(test_find);
    RUN_TEST(test_mapping);
    RUN_TEST(test_format);
    RUN_TEST(test_parse);
    RUN_TEST(test_mix_rules);
}
