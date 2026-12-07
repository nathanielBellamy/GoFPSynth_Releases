/* test_keymap.c - S3b: per-note locks, splits, velocity layers, round-robin, layers, learn. */
#include <math.h>
#include <string.h>

#include "fb_keymap.h"
#include "fb_patches.h"
#include "fb_test_util.h"
#include "test.h"

#define N 24000
static float L[N], R[N];

static gf_engine_status_t status(void *st)
{
    gf_engine_status_t s;
    fb_engine.status(st, &s);
    return s;
}

static double centroid_of_note(void *st, uint8_t part, uint8_t note)
{
    fb_engine.note_on(st, part, note, 100);
    fbt_render(st, L, R, N);
    fb_engine.all_off(st, true);
    return fbt_centroid(L + 4800, N - 4800, 12000, FBT_RATE);
}

/* The plan's test: one part, two notes with locked cutoffs, each renders with its own spectrum;
 * locks never change the voice count. */
static void test_per_note_lock(void)
{
    void *st = fbt_new();
    fbt_dry(st);
    fbt_set(st, "fuzz.mix", 0, 0);
    fbt_set(st, "filter.cutoff", 0, 1500);
    fb_keymap_t *km = fb_keymap(st);
    uint8_t dark = fb_keymap_new_lock(km, FB_LOCK_OVERRIDES_KIND, 0);
    uint8_t bright = fb_keymap_new_lock(km, FB_LOCK_OVERRIDES_KIND, 0);
    CHECK(dark && bright && dark != bright);
    CHECK(fb_keymap_set_override(km, dark, "filter.cutoff", 250));
    CHECK(fb_keymap_set_override(km, bright, "filter.cutoff", 9000));
    CHECK(!fb_keymap_set_override(km, dark, "part.level", 0)); /* the mixer can't lock */
    CHECK(!fb_keymap_set_override(km, dark, "fuzz.drive", 1)); /* nor part fx */
    fb_keymap_add_zone(km, 0, (fb_zone_t){48, 48, 0, 0, 0, dark, 0, 0});
    fb_keymap_add_zone(km, 0, (fb_zone_t){50, 50, 0, 0, 0, bright, 0, 0});
    double c48 = centroid_of_note(st, 0, 48), c50 = centroid_of_note(st, 0, 50), c49 = centroid_of_note(st, 0, 49);
    printf("        centroids: C3 locked dark %.0f Hz, C#3 unlocked %.0f Hz, D3 locked bright %.0f Hz\n", c48, c49,
           c50);
    CHECK(c48 < c49 * 0.8);
    CHECK(c50 > c49 * 1.3);
    /* one voice each, still */
    fb_engine.note_on(st, 0, 48, 100);
    fb_engine.note_on(st, 0, 50, 100);
    fbt_render(st, L, R, 256);
    CHECK_EQ(status(st).chains_used, 4); /* two stereo voices */
    /* note-off and all-notes-off still work on locked voices */
    fb_engine.note_off(st, 0, 48);
    fb_engine.note_off(st, 0, 50);
    fbt_render(st, L, R, N);
    fbt_render(st, L, R, N);
    CHECK_EQ(status(st).chains_used, 0);
    /* an override lock follows the part's other knobs live */
    fb_keymap_set_override(km, dark, "voice.mode", FB_VOICE_MONO);
    fb_engine.note_on(st, 0, 48, 100);
    fbt_render(st, L, R, 256);
    CHECK_EQ(status(st).chains_used, 1); /* a lock can switch a note to a mono voice */
    fbt_free(st);
}

static void test_splits_and_velocity(void)
{
    fb_keymap_t km;
    fb_keymap_init(&km);
    uint8_t bass = fb_keymap_new_lock(&km, FB_LOCK_PATCH, 3), soft = fb_keymap_new_lock(&km, FB_LOCK_PATCH, 5),
            hard = fb_keymap_new_lock(&km, FB_LOCK_PATCH, 6);
    fb_keymap_add_zone(&km, 2, (fb_zone_t){0, 47, 0, 0, 0, bass, 0, 0});    /* split: bass below C3 */
    fb_keymap_add_zone(&km, 2, (fb_zone_t){48, 127, 1, 89, 0, soft, 0, 0}); /* soft above */
    fb_keymap_add_zone(&km, 2, (fb_zone_t){48, 127, 90, 127, 0, hard, 0, 0});
    uint8_t locks[FB_KM_HITS];
    CHECK_EQ(fb_keymap_resolve(&km, 2, 40, 100, locks), 1);
    CHECK_EQ(locks[0], bass);
    CHECK_EQ(fb_keymap_resolve(&km, 2, 47, 1, locks), 1);
    CHECK_EQ(locks[0], bass);
    CHECK_EQ(fb_keymap_resolve(&km, 2, 48, 89, locks), 1); /* boundaries */
    CHECK_EQ(locks[0], soft);
    CHECK_EQ(fb_keymap_resolve(&km, 2, 48, 90, locks), 1);
    CHECK_EQ(locks[0], hard);
    CHECK_EQ(fb_keymap_resolve(&km, 2, 127, 127, locks), 1);
    CHECK_EQ(locks[0], hard);
    CHECK_EQ(fb_keymap_resolve(&km, 3, 60, 100, locks), 0); /* other parts: no zones */
}

static void test_round_robin(void)
{
    fb_keymap_t km;
    fb_keymap_init(&km);
    uint8_t a = fb_keymap_new_lock(&km, FB_LOCK_PATCH, 1), b = fb_keymap_new_lock(&km, FB_LOCK_PATCH, 2),
            c = fb_keymap_new_lock(&km, FB_LOCK_PATCH, 3);
    fb_keymap_add_zone(&km, 0, (fb_zone_t){0, 127, 0, 0, 1, a, 0, 0});
    fb_keymap_add_zone(&km, 0, (fb_zone_t){0, 127, 0, 0, 1, b, 0, 0});
    fb_keymap_add_zone(&km, 0, (fb_zone_t){0, 127, 0, 0, 1, c, 0, 0});
    uint8_t locks[FB_KM_HITS], seq[7];
    for (int i = 0; i < 7; i++) {
        CHECK_EQ(fb_keymap_resolve(&km, 0, 60, 100, locks), 1);
        seq[i] = locks[0];
    }
    uint8_t want[7] = {a, b, c, a, b, c, a}; /* cycles in order */
    CHECK(memcmp(seq, want, 7) == 0);
    /* random: never the same twice in a row, and every member shows up */
    fb_keymap_init(&km);
    a = fb_keymap_new_lock(&km, FB_LOCK_PATCH, 1);
    b = fb_keymap_new_lock(&km, FB_LOCK_PATCH, 2);
    c = fb_keymap_new_lock(&km, FB_LOCK_PATCH, 3);
    for (uint8_t l = a; l <= c; l++) fb_keymap_add_zone(&km, 0, (fb_zone_t){0, 127, 0, 0, 2, l, FB_ZONE_RR_RANDOM, 0});
    uint8_t last = 0, seen = 0;
    bool repeat = false;
    for (int i = 0; i < 200; i++) {
        fb_keymap_resolve(&km, 0, 60, 100, locks);
        repeat |= locks[0] == last;
        last = locks[0];
        seen |= (uint8_t)(1u << locks[0]);
    }
    CHECK(!repeat);
    CHECK_EQ(seen, (1u << a) | (1u << b) | (1u << c));
}

/* Layers start extra voices; they come from the same pool and obey stealing. */
static void test_layers(void)
{
    void *st = fbt_new();
    fb_set_chain_limit(st, 16); /* a board's pool, so 11 layered notes overflow it */
    fb_keymap_t *km = fb_keymap(st);
    uint8_t sub = fb_keymap_new_lock(km, FB_LOCK_OVERRIDES_KIND, 0);
    fb_keymap_set_override(km, sub, "osc.octave", -1);
    fb_keymap_set_override(km, sub, "voice.mode", FB_VOICE_MONO);
    fb_keymap_add_zone(km, 0, (fb_zone_t){0, 127, 0, 0, 0, 0, FB_ZONE_LAYER, 0}); /* the part's own sound... */
    fb_keymap_add_zone(km, 0, (fb_zone_t){0, 127, 0, 0, 0, sub, 0, 0});           /* ...plus a sub layer */
    uint8_t locks[FB_KM_HITS];
    CHECK_EQ(fb_keymap_resolve(km, 0, 60, 100, locks), 2);
    fb_engine.note_on(st, 0, 60, 100);
    fbt_render(st, L, R, 256);
    CHECK_EQ(status(st).chains_used, 3); /* stereo + mono */
    for (int i = 0; i < 10; i++) fb_engine.note_on(st, 0, (uint8_t)(62 + i), 100);
    fbt_render(st, L, R, 4096);
    gf_engine_status_t s = status(st);
    CHECK(s.chains_used <= 16);
    CHECK(s.steals > 0);
    fb_engine.all_off(st, true);
    CHECK_EQ(status(st).chains_used, 0);
    fbt_free(st);
}

static void test_learn_and_bytes(void)
{
    fb_keymap_t km, back;
    fb_keymap_init(&km);
    uint8_t wide = fb_keymap_new_lock(&km, FB_LOCK_PATCH, 4);
    fb_keymap_add_zone(&km, 1, (fb_zone_t){0, 127, 0, 0, 0, wide, 0, 0});
    CHECK(fb_keymap_learn(&km, 1, 64, "filter.cutoff", 333));
    CHECK(fb_keymap_learn(&km, 1, 64, "voice.drive", 0.9f)); /* same key: same lock */
    CHECK(!fb_keymap_learn(&km, 1, 64, "part.pan", 0.5f));
    CHECK_EQ(km.zones[1], 2);
    uint8_t locks[FB_KM_HITS];
    fb_keymap_resolve(&km, 1, 64, 100, locks);
    CHECK(locks[0] != wide); /* the learned key wins over the wide zone */
    CHECK_EQ(km.lock[locks[0] - 1].count, 2);
    fb_keymap_resolve(&km, 1, 65, 100, locks);
    CHECK_EQ(locks[0], wide);
    static uint8_t buf[FB_KEYMAP_MAX_BYTES];
    size_t n = fb_keymap_write(&km, buf, sizeof buf);
    CHECK(n > 0);
    CHECK(fb_keymap_read(&back, buf, n));
    CHECK(memcmp(back.zone, km.zone, sizeof km.zone) == 0);
    CHECK(memcmp(back.zones, km.zones, sizeof km.zones) == 0);
    CHECK(memcmp(back.lock, km.lock, sizeof km.lock) == 0);
    buf[0] = 'X';
    CHECK(!fb_keymap_read(&back, buf, n));
    CHECK(!fb_keymap_read(&back, buf, 2));
}

void run_keymap_tests(void)
{
    RUN_TEST(test_per_note_lock);
    RUN_TEST(test_splits_and_velocity);
    RUN_TEST(test_round_robin);
    RUN_TEST(test_layers);
    RUN_TEST(test_learn_and_bytes);
}
