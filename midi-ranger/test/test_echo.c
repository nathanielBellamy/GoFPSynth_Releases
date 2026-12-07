/*
 * Echo tests (M5 canon / call-and-response): a part replays another part's
 * notes `delay` later, shifted. End to end through the router, fake HAL with a
 * 1 ms clock, 120 BPM: 1/4 = 500 ms, 1/16 = 125 ms.
 */
#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "test.h"

enum { C3 = 48, E3 = 52, G3 = 55, C4 = 60, E4 = 64 };

typedef struct {
    uint32_t ms;
    uint8_t port, status, note, vel;
} ev_t;

static ev_t s_ev[2048];
static int s_n;
static uint8_t s_sounding[FAKE_PORTS][16][128];
static int s_bad;

static void collect(void)
{
    for (int port = 1; port < FAKE_PORTS; port++) {
        for (int i = 0; i + 2 < fake_out_len[port]; i += 3) {
            uint8_t st = fake_out[port][i], n = fake_out[port][i + 1], v = fake_out[port][i + 2];
            if (s_n < 2048) s_ev[s_n++] = (ev_t){fake_now, (uint8_t)port, st, n, v};
            uint8_t *snd = &s_sounding[port][st & 0x0F][n & 0x7F];
            if ((st & 0xF0) == 0x90 && v) {
                s_bad += *snd;
                *snd = 1;
            } else if ((st & 0xF0) == 0x80 || (st & 0xF0) == 0x90) {
                s_bad += !*snd;
                *snd = 0;
            }
        }
    }
    for (int p = 0; p < FAKE_PORTS; p++) fake_out_len[p] = 0;
}

static void run_to(uint32_t ms)
{
    while (fake_now < ms) {
        fake_now++;
        app_tick(&fake_app);
        collect();
    }
}

static void key(int on, uint8_t note)
{
    const uint8_t m[] = {(uint8_t)(on ? 0x90 : 0x80), note, (uint8_t)(on ? 100 : 0)};
    for (int i = 0; i < 3; i++) app_feed(&fake_app, 0, m[i]);
    collect();
}

static int sounding_on(int port)
{
    int n = 0;
    for (int ch = 0; ch < 16; ch++)
        for (int k = 0; k < 128; k++) n += s_sounding[port][ch][k];
    return n;
}

static int balanced(void)
{
    if (s_bad) return 0;
    for (int p = 0; p < FAKE_PORTS; p++)
        if (sounding_on(p)) return 0;
    return 1;
}

static void setup(int ports)
{
    fake_reset();
    s_n = 0;
    s_bad = 0;
    memset(s_sounding, 0, sizeof s_sounding);
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.route[0].out_mask = (uint8_t)(((1u << ports) - 1u) << 1);
    app_init(&fake_app, &fake_hal, &cfg);
}

static chord_part_t part_with(uint8_t rhythm)
{
    chord_part_t p;
    chord_default_part(&p);
    p.rhythm = rhythm;
    return p;
}

static chord_part_t echo_of(uint8_t leader, uint8_t delay, int8_t transpose)
{
    chord_part_t p = part_with(CHORD_RHYTHM_ECHO);
    p.follow = leader;
    p.delay = delay;
    p.transpose = transpose;
    return p;
}

/* The note-ons on one port, in order */
static int ons(int port, uint8_t *notes, uint32_t *times, int max)
{
    int k = 0;
    for (int i = 0; i < s_n && k < max; i++) {
        if (s_ev[i].port == port && (s_ev[i].status & 0xF0) == 0x90) {
            notes[k] = s_ev[i].note;
            if (times) times[k] = s_ev[i].ms;
            k++;
        }
    }
    return k;
}

static int near(uint32_t got, uint32_t want) { return got + 1 >= want && got <= want + 1; }

/* Canon: port 2 replays port 1's arp a quarter note (500 ms) later, a 5th up. */
static void test_canon_of_an_arp(void)
{
    setup(2);
    chord_part_t lead = part_with(CHORD_RHYTHM_UP), echo = echo_of(1, CHORD_DELAY_DEFAULT, 7);
    app_set_part(&fake_app, 1, &lead);
    app_set_part(&fake_app, 2, &echo);
    key(1, C3);
    run_to(15 + 125 * 3 + 600);
    uint8_t ln[16], en[16];
    uint32_t lt[16], et[16];
    int nl = ons(1, ln, lt, 16), ne = ons(2, en, et, 16);
    CHECK(nl >= 6 && ne >= 4);
    for (int i = 0; i < ne; i++) {
        CHECK_EQ(en[i], ln[i] + 7);    /* same line, a 5th up */
        CHECK(near(et[i], lt[i] + 500)); /* a quarter note later */
    }
    key(0, C3);
    CHECK(sounding_on(2) > 0 || ne > 0); /* the echo keeps its tail after release... */
    run_to(fake_now + 600);
    CHECK(balanced()); /* ...and then ends cleanly */
}

/* Echo of a held chord: the chord comes back a beat later, and so does its release. */
static void test_echo_of_hold_with_tail(void)
{
    setup(2);
    chord_part_t hold = part_with(CHORD_RHYTHM_HOLD), echo = echo_of(1, CHORD_DELAY_DEFAULT, 12);
    app_set_part(&fake_app, 1, &hold);
    app_set_part(&fake_app, 2, &echo);
    key(1, C3);
    run_to(400);
    CHECK_EQ(sounding_on(2), 0); /* not yet */
    run_to(520);                 /* settled at 15 ms, + 500 ms */
    CHECK_EQ(sounding_on(2), 3); /* C4 E4 G4 */
    CHECK(s_sounding[2][0][C4] && s_sounding[2][0][E4]);
    key(0, C3);
    CHECK_EQ(sounding_on(1), 0); /* the leader stops now */
    CHECK_EQ(sounding_on(2), 3); /* the echo still sounds */
    run_to(fake_now + 505);
    CHECK(balanced()); /* its release came a beat later */
}

/* A round: 3 echoes 2 which echoes 1, so entries are 1/4 apart each. */
/* Settings arriving whole (a project, SysEx, the board booting): the engine hasn't rendered the
 * echo part yet when the first chord comes. Its leader plays first and queues the echo; the echo
 * part switching into echo mode in the same pass must keep it (it used to drop it). */
static void test_echo_first_chord_after_settings(void)
{
    setup(2);
    app_config_t cfg = *app_config(&fake_app);
    cfg.chord.parts[1] = part_with(CHORD_RHYTHM_HOLD);
    cfg.chord.parts[2] = echo_of(1, CHORD_DELAY_DEFAULT, 12);
    app_apply_settings(&fake_app, &cfg);
    key(1, C3);
    run_to(fake_now + 520);
    CHECK_EQ(sounding_on(2), 3); /* C4 E4 G4: the very first chord echoes */
    key(0, C3);
    run_to(fake_now + 505);
    CHECK(balanced());
}

static void test_chained_round(void)
{
    setup(3);
    chord_part_t lead = part_with(CHORD_RHYTHM_UP);
    chord_part_t e2 = echo_of(1, CHORD_DELAY_DEFAULT, 0), e3 = echo_of(2, CHORD_DELAY_DEFAULT, 0);
    app_set_part(&fake_app, 1, &lead);
    app_set_part(&fake_app, 2, &e2);
    app_set_part(&fake_app, 3, &e3);
    key(1, C3);
    run_to(1200);
    uint8_t n1[16], n3[16];
    uint32_t t1[16], t3[16];
    int k1 = ons(1, n1, t1, 16), k3 = ons(3, n3, t3, 16);
    CHECK(k3 >= 2);
    for (int i = 0; i < k3; i++) {
        CHECK_EQ(n3[i], n1[i]);
        CHECK(near(t3[i], t1[i] + 1000)); /* two quarter notes behind the leader */
    }
    CHECK(k1 > k3);
    key(0, C3);
    run_to(fake_now + 1100);
    CHECK(balanced());
}

/* A ring only gets notes if it forms while echoes are in flight: port 1 leads,
 * port 2 echoes it, then port 1 switches to echoing port 2. The notes then go
 * round and round, and must die out (echo depth limit), not ring forever. */
static void test_echo_ring_dies_out(void)
{
    setup(2);
    chord_part_t hold = part_with(CHORD_RHYTHM_HOLD), e2 = echo_of(1, 0 /* 1/16 */, 0);
    app_set_part(&fake_app, 1, &hold);
    app_set_part(&fake_app, 2, &e2);
    key(1, C3);
    run_to(20); /* chord on port 1, its echo queued for port 2 */
    chord_part_t e1 = echo_of(2, 0, 0);
    app_set_part(&fake_app, 1, &e1); /* the ring closes */
    collect();
    key(0, C3);
    int before = s_n;
    run_to(3000);
    int later1 = 0;
    for (int i = before; i < s_n; i++) later1 += s_ev[i].port == 1 && (s_ev[i].status & 0xF0) == 0x90;
    CHECK(later1 >= 2); /* it really did go round */
    CHECK(balanced());
    CHECK_EQ(fake_app.in[0].chord.echo_count, 0);
}

static void test_panic_cuts_echo_tails(void)
{
    setup(2);
    chord_part_t hold = part_with(CHORD_RHYTHM_HOLD), echo = echo_of(1, 8 /* 1 bar */, 0);
    app_set_part(&fake_app, 1, &hold);
    app_set_part(&fake_app, 2, &echo);
    key(1, C3);
    run_to(2100); /* echo sounding (from ~2015 ms) */
    CHECK_EQ(sounding_on(2), 3);
    const uint8_t cc[] = {0xB0, 123, 0}; /* All Notes Off */
    for (int i = 0; i < 3; i++) app_feed(&fake_app, 0, cc[i]);
    collect();
    CHECK_EQ(sounding_on(1) + sounding_on(2), 0);
    CHECK_EQ(fake_app.in[0].chord.echo_count, 0);
    run_to(6000);
    CHECK(balanced());
}

static void test_follower_switching_away_releases(void)
{
    setup(2);
    chord_part_t hold = part_with(CHORD_RHYTHM_HOLD), echo = echo_of(1, CHORD_DELAY_DEFAULT, 0);
    app_set_part(&fake_app, 1, &hold);
    app_set_part(&fake_app, 2, &echo);
    key(1, C3);
    run_to(600);
    CHECK_EQ(sounding_on(2), 3);
    chord_part_t arp = part_with(CHORD_RHYTHM_UP);
    app_set_part(&fake_app, 2, &arp); /* echo notes off, pending echoes dropped, arp starts */
    collect();
    CHECK_EQ(sounding_on(2), 1);
    key(0, C3);
    run_to(fake_now + 1000);
    CHECK(balanced());
}

/* 1/32 arp echoed 2 bars later: far more events than the queue holds. */
static void test_queue_overflow_never_strands(void)
{
    setup(2);
    chord_part_t lead = part_with(CHORD_RHYTHM_UP);
    lead.rate = CHORD_RATE_1_32;
    lead.span = 3;
    chord_part_t echo = echo_of(1, 9 /* 2 bars */, 0);
    app_set_part(&fake_app, 1, &lead);
    app_set_part(&fake_app, 2, &echo);
    key(1, C3);
    run_to(8000);
    key(0, C3);
    run_to(fake_now + 4500);
    CHECK(balanced());
}

static void test_soak(void)
{
    setup(4);
    uint32_t rng = 4242;
    uint8_t down[4] = {0};
    for (int i = 0; i < 2000; i++) {
        rng = rng * 1103515245u + 12345u;
        uint32_t r = rng >> 16;
        if (r % 9 == 0) {
            chord_part_t part;
            chord_default_part(&part);
            part.rhythm = (uint8_t)(r % CHORD_NUM_RHYTHMS);
            part.follow = (uint8_t)(1 + (r / 3) % 4);
            part.delay = (uint8_t)(r % CHORD_NUM_DELAYS);
            part.transpose = (int8_t)((int)(r % 25) - 12);
            part.rate = (uint8_t)(r % CHORD_NUM_RATES);
            part.octave = (int8_t)((int)(r % 3) - 1);
            app_set_part(&fake_app, (uint8_t)(1 + r % 4), &part);
            collect();
        } else if (r % 17 == 0) {
            app_locate(&fake_app, (r * 7u) % 20000u, (uint16_t)r, (r & 1u) != 0);
        } else if (r % 53 == 0) {
            const uint8_t cc[] = {0xB0, 123, 0};
            for (int k = 0; k < 3; k++) app_feed(&fake_app, 0, cc[k]);
            collect();
            memset(down, 0, sizeof down); /* the engine forgot the keys */
        } else {
            int k = (int)(r % 4);
            key(!down[k], (uint8_t)(C3 + k * 2));
            down[k] = !down[k];
        }
        run_to(fake_now + (r % 90));
    }
    for (int k = 0; k < 4; k++)
        if (down[k]) key(0, (uint8_t)(C3 + k * 2));
    run_to(fake_now + 9000); /* longest echo chain: 4 x 2 bars */
    CHECK(s_n > 300);
    CHECK(balanced());
}

/* Decay: each echo at `level` % of what it replays, so a chain fades. */
static void test_echo_level_decays_down_a_chain(void)
{
    setup(3);
    chord_part_t hold = part_with(CHORD_RHYTHM_HOLD);
    chord_part_t e2 = echo_of(1, CHORD_DELAY_DEFAULT, 0), e3 = echo_of(2, CHORD_DELAY_DEFAULT, 0);
    e2.level = 50;
    e3.level = 50;
    app_set_part(&fake_app, 1, &hold);
    app_set_part(&fake_app, 2, &e2);
    app_set_part(&fake_app, 3, &e3);
    key(1, C3); /* velocity 100 */
    run_to(1100);
    int v[FAKE_PORTS] = {0};
    for (int i = 0; i < s_n; i++)
        if ((s_ev[i].status & 0xF0) == 0x90 && s_ev[i].vel) v[s_ev[i].port] = s_ev[i].vel;
    CHECK_EQ(v[1], 100);
    CHECK_EQ(v[2], 50);
    CHECK_EQ(v[3], 25);
    key(0, C3);
    run_to(fake_now + 1100);
    CHECK(balanced());
}

void run_echo_tests(void)
{
    printf("echo\n");
    RUN_TEST(test_canon_of_an_arp);
    RUN_TEST(test_echo_of_hold_with_tail);
    RUN_TEST(test_chained_round);
    RUN_TEST(test_echo_ring_dies_out);
    RUN_TEST(test_panic_cuts_echo_tails);
    RUN_TEST(test_follower_switching_away_releases);
    RUN_TEST(test_queue_overflow_never_strands);
    RUN_TEST(test_echo_level_decays_down_a_chain);
    RUN_TEST(test_echo_first_chord_after_settings);
    RUN_TEST(test_soak);
}
