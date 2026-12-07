/*
 * Vintage (M15): random pitch drift per OUT port, sent as pitch bend, end to end
 * through the router with the fake HAL (1 ms clock); and the plug-in's panic.
 */
#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "mr_plugin.h"
#include "test.h"

enum { C3 = 48 };
#define MAX_EV 8192
#define DEPTH_2ST 1228 /* 30 cents at +-2 st: 100 * 30 * 8192 / (100 * 100 * 2) */

typedef struct {
    uint32_t ms;
    uint8_t port, status, d1, d2;
} ev_t;

static ev_t s_ev[MAX_EV];
static int s_n;

static void collect(void)
{
    for (int p = 1; p < FAKE_PORTS; p++) {
        for (int i = 0; i + 2 < fake_out_len[p]; i += 3) {
            if (s_n < MAX_EV) {
                s_ev[s_n++] = (ev_t){fake_now, (uint8_t)p, fake_out[p][i], fake_out[p][i + 1], fake_out[p][i + 2]};
            }
        }
        fake_out_len[p] = 0;
    }
}

static void run_to(uint32_t ms)
{
    while (fake_now < ms) {
        fake_now++;
        app_tick(&fake_app);
        collect();
    }
}

static void feed(uint8_t port, uint8_t a, uint8_t b, uint8_t c)
{
    app_feed(&fake_app, port, a);
    app_feed(&fake_app, port, b);
    app_feed(&fake_app, port, c);
    collect();
}

static void key(int on, uint8_t note) { feed(0, (uint8_t)(on ? 0x90 : 0x80), note, (uint8_t)(on ? 100 : 0)); }

static void player_bend(uint8_t ch, uint16_t v) { feed(0, (uint8_t)(0xE0 | ch), v & 0x7F, (uint8_t)(v >> 7)); }

static bool is_bend(const ev_t *e) { return (e->status & 0xF0) == 0xE0; }
static uint16_t bend_of(const ev_t *e) { return (uint16_t)(e->d1 | e->d2 << 7); }

static int bends(uint8_t port, uint32_t from_ms, uint32_t to_ms)
{
    int k = 0;
    for (int i = 0; i < s_n; i++)
        if (s_ev[i].port == port && is_bend(&s_ev[i]) && s_ev[i].ms >= from_ms && s_ev[i].ms < to_ms) k++;
    return k;
}

/* The last bend `port` sent on channel `ch` (-1: none). */
static int last_bend(uint8_t port, uint8_t ch)
{
    for (int i = s_n; i-- > 0;)
        if (s_ev[i].port == port && s_ev[i].status == (0xE0 | ch)) return bend_of(&s_ev[i]);
    return -1;
}

/* Ports 1-2 out; port 1 holds the chord with vintage 100 %, port 2 silent. */
static void setup(uint8_t vintage)
{
    fake_reset();
    s_n = 0;
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.route[0].out_mask = 0x06;
    cfg.chord.parts[2].tones = 0;
    cfg.chord.parts[1].vintage = vintage;
    app_init(&fake_app, &fake_hal, &cfg);
}

static void set_part(uint8_t port, const chord_part_t *p)
{
    app_set_part(&fake_app, port, p);
    collect();
}

static void test_depth_and_rate(void)
{
    static const uint8_t ranges[] = {2, 12};
    for (int r = 0; r < 2; r++) {
        setup(100);
        chord_part_t p = fake_app.cfg.chord.parts[1];
        p.bend_range = ranges[r];
        p.drift = CHORD_DRIFT_FAST;
        set_part(1, &p);
        int depth = 100 * 30 * 8192 / (100 * 100 * ranges[r]);
        key(1, C3);
        run_to(20000);
        int n = 0, lo = 8192, hi = 8192, same = 0, prev = -1;
        uint32_t last_ms = 0;
        bool spaced = true;
        for (int i = 0; i < s_n; i++) {
            if (!is_bend(&s_ev[i])) continue;
            CHECK_EQ(s_ev[i].status, 0xE0); /* the part's channel (= the input's) */
            int v = bend_of(&s_ev[i]);
            lo = v < lo ? v : lo;
            hi = v > hi ? v : hi;
            same += v == prev;
            if (n > 0 && s_ev[i].ms - last_ms < 20) spaced = false;
            prev = v;
            last_ms = s_ev[i].ms;
            n++;
        }
        CHECK(n > 100);                         /* it moves ...                    */
        CHECK(n <= 20000 / 20 + 1);             /* ... at most every 20 ms         */
        CHECK(spaced);
        CHECK_EQ(same, 0);                      /* only when the value changes     */
        CHECK(lo >= 8192 - depth && hi <= 8192 + depth); /* inside +-depth         */
        CHECK(hi - lo > depth / 2);             /* and actually wanders            */
    }
}

static void test_off_by_default(void)
{
    setup(0);
    key(1, C3);
    run_to(5000);
    key(0, C3);
    player_bend(0, 8192);
    int n = 0;
    for (int i = 0; i < s_n; i++) n += is_bend(&s_ev[i]);
    CHECK_EQ(n, 2); /* only the player's own bend, once per out */
    uint32_t due;
    CHECK(!app_next_due(&fake_app, &due)); /* nothing scheduled: no polling */
}

static void test_freezes_when_silent(void)
{
    setup(100);
    key(1, C3);
    run_to(3000);
    key(0, C3);
    uint32_t off = fake_now;
    int before = last_bend(1, 0);
    run_to(off + 5000);
    CHECK_EQ(bends(1, off, off + 5000), 0);
    CHECK_EQ(last_bend(1, 0), before); /* stays where it was (release tails) */
    uint32_t due;
    CHECK(!app_next_due(&fake_app, &due));
}

/* A note from silence nudges the drift, and the bend goes out before the note. */
static void test_nudge_before_note(void)
{
    setup(100);
    int nudged = 0;
    for (int k = 0; k < 20; k++) {
        int i0 = s_n;
        key(1, C3);
        run_to(fake_now + 16); /* the 15 ms settle */
        int first_note = -1, first_bend = -1;
        for (int i = i0; i < s_n; i++) {
            if (is_bend(&s_ev[i]) && first_bend < 0) first_bend = i;
            if ((s_ev[i].status & 0xF0) == 0x90 && first_note < 0) first_note = i;
        }
        CHECK(first_note >= 0);
        if (first_bend >= 0) {
            CHECK(first_bend < first_note);
            nudged++;
        }
        run_to(fake_now + 100);
        key(0, C3);
        run_to(fake_now + 100);
    }
    CHECK(nudged >= 15);
}

static void record(uint8_t seed, uint16_t *out, int max, int *n)
{
    setup(100);
    chord_part_t p = fake_app.cfg.chord.parts[1];
    p.seed = seed;
    set_part(1, &p);
    key(1, C3);
    run_to(5000);
    *n = 0;
    for (int i = 0; i < s_n && *n < max; i++)
        if (is_bend(&s_ev[i])) out[(*n)++] = bend_of(&s_ev[i]);
}

static void test_deterministic_per_seed(void)
{
    static uint16_t a[512], b[512], c[512];
    int na, nb, nc;
    record(7, a, 512, &na);
    record(7, b, 512, &nb);
    record(8, c, 512, &nc);
    CHECK(na > 50);
    CHECK_EQ(na, nb);
    CHECK(memcmp(a, b, (size_t)na * sizeof a[0]) == 0);
    CHECK(na != nc || memcmp(a, c, (size_t)na * sizeof a[0]) != 0);
}

/* Drift on another part mustn't change this part's random note choices (R7). */
static void test_drift_leaves_chance_alone(void)
{
    uint8_t notes[2][256];
    int n[2];
    for (int run = 0; run < 2; run++) {
        setup(0);
        chord_part_t p = fake_app.cfg.chord.parts[1];
        p.rhythm = CHORD_RHYTHM_RANDOM;
        p.chance = 60;
        p.vintage = run ? 100 : 0;
        set_part(1, &p);
        key(1, C3);
        run_to(8000);
        n[run] = 0;
        for (int i = 0; i < s_n && n[run] < 256; i++)
            if ((s_ev[i].status & 0xF0) == 0x90 && s_ev[i].d2) notes[run][n[run]++] = s_ev[i].d1;
    }
    CHECK(n[0] > 20);
    CHECK_EQ(n[0], n[1]);
    CHECK(memcmp(notes[0], notes[1], (size_t)n[0]) == 0);
}

static void test_player_bend_sums_and_clamps(void)
{
    /* vintage off: the player's bend, exactly, on the part's channel */
    setup(0);
    chord_part_t p = fake_app.cfg.chord.parts[1];
    p.channel = 2;
    set_part(1, &p);
    key(1, C3);
    player_bend(0, 10000);
    CHECK_EQ(last_bend(1, 2), 10000); /* to the part's channel ... */
    CHECK_EQ(last_bend(1, 0), -1);    /* ... not the input's       */
    CHECK_EQ(last_bend(2, 0), 10000); /* port 2 plays on the input channel */

    /* vintage on: player + drift, clamped at the top */
    setup(100);
    key(1, C3);
    run_to(1000);
    player_bend(0, 16383);
    int i0 = s_n;
    run_to(fake_now + 10000);
    int lo = 16383, top = 0, n = 0;
    for (int i = i0; i < s_n; i++) {
        if (s_ev[i].port != 1 || !is_bend(&s_ev[i])) continue;
        int v = bend_of(&s_ev[i]);
        lo = v < lo ? v : lo;
        top += v == 16383;
        n++;
    }
    CHECK(n > 10);
    CHECK(lo >= 16383 - DEPTH_2ST);
    CHECK(top > 0); /* drift above the top clamps */
    player_bend(0, 6000);
    int v = last_bend(1, 0);
    CHECK(v >= 6000 - DEPTH_2ST && v <= 6000 + DEPTH_2ST && v != 6000);
}

static void test_back_to_player_value(void)
{
    /* vintage switched off mid-note: the player's bend (centre) */
    setup(100);
    key(1, C3);
    run_to(2000);
    CHECK(last_bend(1, 0) != 8192);
    chord_part_t p = fake_app.cfg.chord.parts[1];
    p.vintage = 0;
    set_part(1, &p);
    CHECK_EQ(last_bend(1, 0), 8192);
    run_to(fake_now + 1000);
    CHECK_EQ(last_bend(1, 0), 8192);

    /* ... with the player's bend held: back to that */
    setup(100);
    key(1, C3);
    player_bend(0, 9000);
    run_to(2000);
    p = fake_app.cfg.chord.parts[1];
    p.vintage = 0;
    set_part(1, &p);
    CHECK_EQ(last_bend(1, 0), 9000);

    /* panic (All notes off): centre */
    setup(100);
    key(1, C3);
    player_bend(0, 9000);
    run_to(2000);
    feed(0, 0xB0, 123, 0);
    CHECK_EQ(last_bend(1, 0), 8192);
    CHECK_EQ(last_bend(2, 0), 8192);
    uint32_t t = fake_now;
    run_to(t + 1000);
    CHECK_EQ(bends(1, t + 1, t + 1000), 0);

    /* new settings: the player's bend, and the drift stops */
    setup(100);
    key(1, C3);
    player_bend(0, 9000);
    run_to(2000);
    app_config_t cfg = fake_app.cfg;
    app_apply_settings(&fake_app, &cfg);
    collect();
    CHECK_EQ(last_bend(1, 0), 9000);
    t = fake_now;
    run_to(t + 1000);
    CHECK_EQ(bends(1, t + 1, t + 1000), 0);
}

static void test_channel_change_releases_old(void)
{
    setup(100);
    key(1, C3);
    run_to(2000);
    CHECK(last_bend(1, 0) != 8192);
    chord_part_t p = fake_app.cfg.chord.parts[1];
    p.channel = 5;
    set_part(1, &p); /* hold re-voices on channel 5 */
    CHECK_EQ(last_bend(1, 0), 8192);
    run_to(fake_now + 1000);
    CHECK(last_bend(1, 5) >= 0);
    CHECK_EQ(last_bend(1, 0), 8192);
}

/* Two inputs feeding one out: one drift there, not one per input. */
static void test_shared_port_one_drift(void)
{
    fake_reset();
    s_n = 0;
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.dir[1] = PORT_IN;
    cfg.route[1].chord_enabled = true;
    cfg.route[0].out_mask = cfg.route[1].out_mask = 0x04;
    cfg.chord.parts[2].vintage = 100;
    cfg.chord.parts[2].drift = CHORD_DRIFT_FAST;
    app_init(&fake_app, &fake_hal, &cfg);
    feed(0, 0x90, 48, 100);
    feed(1, 0x90, 60, 100);
    run_to(5000);
    uint32_t last = 0;
    int n = 0;
    bool spaced = true;
    for (int i = 0; i < s_n; i++) {
        if (s_ev[i].port != 2 || !is_bend(&s_ev[i])) continue;
        if (n++ > 0 && s_ev[i].ms - last < 20) spaced = false;
        last = s_ev[i].ms;
    }
    CHECK(n > 50);
    CHECK(spaced);
}

/* Settings: the three fields survive a SysEx-style round trip via the param table. */
static void test_params(void)
{
    setup(0);
    const param_desc_t *v = param_by_key("part.vintage");
    const param_desc_t *d = param_by_key("part.drift");
    const param_desc_t *r = param_by_key("part.bend_range");
    CHECK(v && d && r);
    CHECK_EQ(param_default(v, 0), 0);
    CHECK_EQ(param_default(d, 0), CHORD_DRIFT_MEDIUM);
    CHECK_EQ(param_default(r, 0), 1); /* 2 st */
    CHECK(app_set_param(&fake_app, (uint16_t)(v->id + 1), 10)); /* part 1 (plays port 1): 50 % */
    CHECK_EQ(fake_app.cfg.chord.parts[1].vintage, 50);
    char buf[16];
    param_format(r, 11, buf, sizeof buf);
    CHECK(strcmp(buf, "12 st") == 0);
}

/* The plug-in: drift lands sample-accurately, and panic leaves no channel bent. */
static void test_plugin_panic_centres(void)
{
    static mr_plugin_t pl;
    static mr_plugin_event_t out[512];
    mr_plugin_init(&pl, 48000);
    chord_part_t p = *mr_plugin_part(&pl, 1);
    p.vintage = 100;
    mr_plugin_set_part(&pl, 1, &p); /* out 2 = channel 2 */
    mr_plugin_event_t on = {0, 3, {0x90, C3, 100}};
    mr_plugin_process(&pl, &on, 1, 64, out, 512);
    uint32_t n = mr_plugin_process(&pl, NULL, 0, 48000, out, 512); /* 1 s */
    uint32_t nb = 0, prev = 0;
    bool spaced = true;
    for (uint32_t i = 0; i < n; i++) {
        if ((out[i].data[0] & 0xF0) != 0xE0) continue;
        CHECK_EQ(out[i].data[0], 0xE1); /* out 2's channel only */
        if (nb++ > 0 && out[i].offset - prev < 960) spaced = false; /* 20 ms */
        prev = out[i].offset;
    }
    CHECK(nb > 20);
    CHECK(spaced);
    mr_plugin_panic(&pl);
    n = mr_plugin_process(&pl, NULL, 0, 64, out, 512);
    bool centred = false;
    for (uint32_t i = 0; i < n; i++) {
        if (out[i].data[0] == 0xE1) centred = out[i].data[1] == 0 && out[i].data[2] == 64;
        CHECK(out[i].data[0] != 0xE0); /* out 1 never drifted */
    }
    CHECK(centred);
    CHECK_EQ(mr_plugin_sounding_count(&pl), 0);
}

void run_vintage_tests(void)
{
    printf("vintage:\n");
    RUN_TEST(test_depth_and_rate);
    RUN_TEST(test_off_by_default);
    RUN_TEST(test_freezes_when_silent);
    RUN_TEST(test_nudge_before_note);
    RUN_TEST(test_deterministic_per_seed);
    RUN_TEST(test_drift_leaves_chance_alone);
    RUN_TEST(test_player_bend_sums_and_clamps);
    RUN_TEST(test_back_to_player_value);
    RUN_TEST(test_channel_change_releases_old);
    RUN_TEST(test_shared_port_one_drift);
    RUN_TEST(test_params);
    RUN_TEST(test_plugin_panic_centres);
}
