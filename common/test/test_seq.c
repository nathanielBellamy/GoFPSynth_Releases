/* test_seq.c - The family's step sequencer (gf_seq.h): timing, swing, micro, retrigs, conditions,
 * chance, euclid, density, fills, pattern changes and chains, locks, commands, serialization. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gf_seq.h"
#include "test.h"

static gf_seq_data_t D, D2;

typedef struct {
    gf_seq_event_t ev[512];
    int n;
} got_t;

static void collect(void *ctx, const gf_seq_event_t *e)
{
    got_t *g = ctx;
    if (g->n < 512) g->ev[g->n++] = *e;
}

static int cmp_time(const void *a, const void *b)
{
    double x = ((const gf_seq_event_t *)a)->time, y = ((const gf_seq_event_t *)b)->time;
    return x < y ? -1 : x > y;
}

/* Run [b0, b1) in small windows (as an engine does), events sorted by time. */
static void run(gf_seq_t *s, double b0, double b1, got_t *g)
{
    g->n = 0;
    for (double b = b0; b < b1 - 1e-12; b += 1.0 / 64) gf_seq_run(s, &D, b, b + 1.0 / 64 < b1 ? b + 1.0 / 64 : b1, collect, g);
    qsort(g->ev, (size_t)g->n, sizeof g->ev[0], cmp_time);
}

static void trig(uint8_t pat, uint8_t track, uint8_t step, uint8_t vel)
{
    gf_seq_step_t s = gf_seq_step_default();
    s.flags = GF_STEP_TRIG;
    s.vel = vel;
    D.pat[pat].step[track][step] = s;
}

static int count_track(const got_t *g, uint8_t track)
{
    int n = 0;
    for (int i = 0; i < g->n; i++) n += g->ev[i].track == track && (g->ev[i].flags & GF_STEP_TRIG);
    return n;
}

static void test_seq_timing(void)
{
    static got_t g;
    gf_seq_data_init(&D);
    for (uint8_t k = 0; k < 16; k += 4) trig(0, 0, k, 100);
    gf_seq_t s;
    gf_seq_init(&s);
    gf_seq_start(&s, 0, 0.0);
    run(&s, 0.0, 4.0, &g);
    CHECK_EQ(g.n, 4);
    for (int i = 0; i < g.n && i < 4; i++) CHECK_NEAR(g.ev[i].time, i * 1.0, 1e-9);
    /* each exactly once, whatever the windows */
    run(&s, 4.0, 8.0, &g);
    CHECK_EQ(g.n, 4);
    CHECK_NEAR(g.ev[0].time, 4.0, 1e-9);
    /* swing: odd steps later; micro moves a step */
    gf_seq_data_init(&D);
    trig(0, 1, 1, 100);
    D.pat[0].step[1][2] = D.pat[0].step[1][1];
    D.pat[0].step[1][2].micro = -12; /* a quarter of a step early */
    gf_seq_start(&s, 0, 0.0);
    s.swing = 0.6f;
    run(&s, 0.0, 1.0, &g);
    CHECK_EQ(g.n, 2);
    CHECK_NEAR(g.ev[0].time, 0.25 + 0.2 * 0.25, 1e-6);
    CHECK_NEAR(g.ev[1].time, 0.5 - 0.25 * 0.25, 1e-6);
    /* scale: 1/2x = 1/8 notes */
    gf_seq_data_init(&D);
    trig(0, 2, 1, 100);
    D.pat[0].trk[2].scale = GF_SCALE_1_2X;
    s.swing = 0.5f;
    gf_seq_start(&s, 0, 0.0);
    run(&s, 0.0, 1.0, &g);
    CHECK_EQ(g.n, 1);
    CHECK_NEAR(g.ev[0].time, 0.5, 1e-9);
}

static void test_seq_retrig(void)
{
    static got_t g;
    gf_seq_data_init(&D);
    trig(0, 0, 0, 100);
    D.pat[0].step[0][0].retrig = 4;
    D.pat[0].step[0][0].rrate = 3; /* 4 a step */
    D.pat[0].step[0][0].rcurve = 100; /* fade in */
    gf_seq_t s;
    gf_seq_init(&s);
    gf_seq_start(&s, 0, 0.0);
    run(&s, 0.0, 0.25, &g);
    CHECK_EQ(g.n, 4);
    for (int i = 0; i < 4 && i < g.n; i++) {
        CHECK_NEAR(g.ev[i].time, i * 0.0625, 1e-9);
        CHECK_EQ(g.ev[i].hit, i);
        if (i) CHECK(g.ev[i].vel > g.ev[i - 1].vel);
    }
    CHECK_EQ(g.ev[3].vel, 100);
}

static void test_seq_conditions(void)
{
    static got_t g;
    gf_seq_data_init(&D);
    trig(0, 0, 0, 100);
    D.pat[0].step[0][0].cond = GF_COND_AB; /* 1:2 */
    trig(0, 1, 0, 100);
    D.pat[0].step[1][0].cond = GF_COND_FIRST;
    trig(0, 2, 0, 100);
    D.pat[0].step[2][0].prob = 50;
    trig(0, 3, 0, 100);
    D.pat[0].step[3][0].cond = GF_COND_PRE; /* follows track 3's own last result: none yet */
    trig(0, 4, 0, 100);
    D.pat[0].step[4][0].cond = GF_COND_NEI; /* follows track 3 (the one before) */
    gf_seq_t s;
    gf_seq_init(&s);
    gf_seq_start(&s, 0, 0.0);
    run(&s, 0.0, 4.0 * 40, &g);
    CHECK_EQ(count_track(&g, 0), 20);
    CHECK_EQ(count_track(&g, 1), 1);
    int half = count_track(&g, 2);
    CHECK(half > 10 && half < 30);
    /* the same loops give the same chances (repeatable, whatever the windows) */
    int first = half;
    gf_seq_start(&s, 0, 0.0);
    g.n = 0;
    gf_seq_run(&s, &D, 0.0, 4.0 * 40, collect, &g); /* one big window */
    CHECK_EQ(count_track(&g, 2), first);
    /* A:B, read back */
    uint8_t a = 0, b = 0;
    CHECK(gf_seq_cond_ab(GF_COND_AB + 3, &a, &b)); /* 1:2 2:2 1:3 [2:3] */
    CHECK_EQ(a, 2);
    CHECK_EQ(b, 3);
    CHECK(!gf_seq_cond_ab(GF_COND_ALWAYS, &a, &b));
}

static void test_seq_euclid_density(void)
{
    static got_t g;
    gf_seq_data_init(&D);
    gf_seq_track_t *t = &D.pat[0].trk[5];
    t->pulses = 3;
    t->length = 8;
    gf_seq_t s;
    gf_seq_init(&s);
    gf_seq_start(&s, 0, 0.0);
    run(&s, 0.0, 2.0, &g); /* one loop of 8 */
    CHECK_EQ(count_track(&g, 5), 3);
    int hits = 0;
    for (uint8_t k = 0; k < 8; k++) hits += gf_seq_euclid_hit(t, k);
    CHECK_EQ(hits, 3);
    /* density: ghosts on empty steps, at a lower velocity */
    t->pulses = 0;
    t->density = 100;
    run(&s, 2.0, 4.0, &g);
    CHECK_EQ(count_track(&g, 5), 8);
    for (int i = 0; i < g.n; i++) CHECK(g.ev[i].vel < 80 && g.ev[i].fill);
    t->density = -100; /* thins everything but accents */
    trig(0, 5, 0, 100);
    trig(0, 5, 4, 120);
    D.pat[0].step[5][4].flags |= GF_STEP_ACCENT;
    run(&s, 4.0, 6.0, &g);
    CHECK_EQ(count_track(&g, 5), 1);
}

static void test_seq_fills(void)
{
    static got_t g;
    gf_seq_data_init(&D);
    D.pat[0].trk[1].role = GF_ROLE_SNARE;
    trig(0, 1, 4, 100);
    trig(0, 1, 12, 100);
    gf_seq_t s;
    gf_seq_init(&s);
    gf_seq_start(&s, 0, 0.0);
    s.fill_every = 2;
    s.fill_style = 100;
    run(&s, 0.0, 4.0, &g); /* bar 1: plain */
    CHECK_EQ(count_track(&g, 1), 2);
    run(&s, 4.0, 8.0, &g); /* bar 2: a fill */
    CHECK(count_track(&g, 1) > 4);
    CHECK(gf_seq_fill_at(&s, 5.0) && !gf_seq_fill_at(&s, 1.0));
    /* a FILL condition plays only in fills */
    D.pat[0].step[1][0] = D.pat[0].step[1][4];
    D.pat[0].step[1][0].cond = GF_COND_FILL;
    s.fill_every = 0;
    run(&s, 8.0, 12.0, &g);
    CHECK_EQ(count_track(&g, 1), 2);
    s.fill = true;
    run(&s, 12.0, 13.0, &g);
    CHECK(count_track(&g, 1) >= 1 && g.ev[0].time == 12.0);
}

static void test_seq_patterns(void)
{
    static got_t g;
    gf_seq_data_init(&D);
    trig(0, 0, 0, 100); /* pattern A1: track 0 */
    trig(1, 1, 0, 100); /* pattern A2: track 1 */
    gf_seq_t s;
    gf_seq_init(&s);
    gf_seq_start(&s, 0, 0.0);
    run(&s, 0.0, 2.0, &g);
    gf_seq_queue(&s, &D, 1, false, 2.0); /* at the end of the bar */
    run(&s, 2.0, 9.0, &g);
    CHECK_EQ(count_track(&g, 0), 0);
    CHECK_EQ(count_track(&g, 1), 2);
    CHECK_NEAR(g.ev[0].time, 4.0, 1e-9);
    CHECK_EQ(s.pat, 1);
    /* a chain: A1 A2 A1 A2 ... */
    D.chain_len = 2;
    D.chain[0] = 0, D.chain[1] = 1;
    gf_seq_start(&s, 0, 0.0);
    run(&s, 0.0, 16.0, &g);
    CHECK_EQ(count_track(&g, 0), 2);
    CHECK_EQ(count_track(&g, 1), 2);
    /* the pattern's length: its longest track, or its master length */
    D.chain_len = 0;
    D.pat[0].trk[0].length = 32;
    CHECK_NEAR(gf_seq_pattern_beats(&D.pat[0]), 8.0, 1e-9);
    D.pat[0].master = 8;
    CHECK_NEAR(gf_seq_pattern_beats(&D.pat[0]), 2.0, 1e-9);
    gf_seq_start(&s, 0, 0.0);
    run(&s, 0.0, 8.0, &g); /* restarts every 2 beats */
    CHECK_EQ(count_track(&g, 0), 4);
}

static void test_seq_locks_commands(void)
{
    gf_seq_data_init(&D);
    uint8_t c[GF_SEQ_CMD];
    gf_seq_cmd_lock(c, 3, 2, 5, 900, 1000);
    gf_seq_apply(&D, c);
    gf_seq_cmd_lock(c, 3, 2, 5, 100, 2000);
    gf_seq_apply(&D, c);
    gf_seq_cmd_lock(c, 3, 1, 9, 100, 3000);
    gf_seq_apply(&D, c);
    gf_seq_cmd_lock(c, 3, 2, 5, 900, 1111); /* replaces */
    gf_seq_apply(&D, c);
    const gf_seq_pattern_t *p = &D.pat[3];
    CHECK_EQ(p->nlocks, 3);
    uint16_t first = 0, v = 0;
    CHECK_EQ(gf_seq_locks_at(p, 2, 5, &first), 2);
    CHECK_EQ(p->locks[first].target, 100); /* sorted */
    CHECK(gf_seq_lock_get(p, 2, 5, 900, &v) && v == 1111);
    gf_seq_cmd_unlock(c, 3, 2, 5, 0xFFFF);
    gf_seq_apply(&D, c);
    CHECK_EQ(p->nlocks, 1);
    /* steps, track settings, copy, shift */
    gf_seq_step_t s = gf_seq_step_default();
    s.flags = GF_STEP_TRIG;
    s.vel = 77;
    gf_seq_cmd_step(c, 3, 1, 9, &s);
    gf_seq_apply(&D, c);
    gf_seq_cmd_simple(c, GF_SEQ_OP_COPY_TRACK, 3, 1, 4, 7);
    gf_seq_apply(&D, c);
    CHECK_EQ(D.pat[4].step[7][9].vel, 77);
    CHECK(gf_seq_lock_get(&D.pat[4], 7, 9, 100, &v) && v == 3000);
    gf_seq_cmd_simple(c, GF_SEQ_OP_SHIFT, 4, 7, 1, 0);
    gf_seq_apply(&D, c);
    CHECK_EQ(D.pat[4].step[7][10].vel, 77);
    CHECK(gf_seq_lock_get(&D.pat[4], 7, 10, 100, &v));
    gf_seq_track_t t = D.pat[4].trk[7];
    t.length = 200; /* clamped */
    gf_seq_cmd_track(c, 4, 7, &t);
    gf_seq_apply(&D, c);
    CHECK_EQ(D.pat[4].trk[7].length, GF_SEQ_STEPS);
    /* mutate: the same seed makes the same change on both copies */
    D2 = D;
    gf_seq_cmd_simple(c, GF_SEQ_OP_MUTATE, 4, 7, 42, 80);
    gf_seq_apply(&D, c);
    gf_seq_apply(&D2, c);
    CHECK(memcmp(&D, &D2, sizeof D) == 0);
    /* serialization round trip */
    static uint8_t buf[1 << 20];
    size_t n = gf_seq_write(&D, buf, sizeof buf);
    CHECK(n > 0 && n < 20000);
    CHECK(gf_seq_read(&D2, buf, n));
    CHECK(memcmp(&D, &D2, sizeof D) == 0);
    CHECK_EQ(gf_seq_write(&D, buf, 10), 0); /* doesn't fit */
    CHECK(!gf_seq_read(&D2, (const uint8_t *)"xx", 2));
    /* clear */
    gf_seq_cmd_simple(c, GF_SEQ_OP_CLEAR_PAT, 4, 0, 0, 0);
    gf_seq_apply(&D, c);
    CHECK(gf_seq_pattern_empty(&D.pat[4]));
}

static void test_seq_locate(void)
{
    gf_seq_data_init(&D);
    gf_seq_t s;
    gf_seq_init(&s);
    gf_seq_start(&s, 0, 0.0);
    uint8_t step = 0;
    int8_t micro = 0;
    gf_seq_locate(&s, &D, 0, 1.0 + 0.25 * 0.25, &step, &micro); /* a quarter step after step 4 */
    CHECK_EQ(step, 4);
    CHECK_EQ(micro, 12);
    gf_seq_locate(&s, &D, 0, 3.99, &step, &micro); /* wraps to step 0 */
    CHECK_EQ(step, 0);
}

void run_seq_tests(void)
{
    RUN_TEST(test_seq_timing);
    RUN_TEST(test_seq_retrig);
    RUN_TEST(test_seq_conditions);
    RUN_TEST(test_seq_euclid_density);
    RUN_TEST(test_seq_fills);
    RUN_TEST(test_seq_patterns);
    RUN_TEST(test_seq_locks_commands);
    RUN_TEST(test_seq_locate);
}
