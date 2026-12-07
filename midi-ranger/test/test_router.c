/*
 * Router tests: port directions, the m-in x n-out routing matrix, merging,
 * config validation and SysEx protection on merged outputs.
 */
#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "hal.h"
#include "test.h"

#define BIT(p) (1u << (p))

static void feed(uint8_t port, const uint8_t *b, int n)
{
    for (int i = 0; i < n; i++) app_feed(&fake_app, port, b[i]);
}

static int out_is(uint8_t port, const uint8_t *exp, int n)
{
    return fake_out_len[port] == n && memcmp(fake_out[port], exp, (size_t)n) == 0;
}

static void clear_out(void)
{
    for (int p = 0; p < FAKE_PORTS; p++) fake_out_len[p] = 0;
}

/* Blank config: every port OFF, chords off, default chord settings. */
static app_config_t blank(void)
{
    app_config_t c;
    memset(&c, 0, sizeof c);
    chord_default_config(&c.chord);
    c.clock_out_mask = 0xFF; /* clock to every OUT port (app_init keeps only real OUTs) */
    c.tempo_us_per_quarter = TRANSPORT_DEFAULT_US_PER_QUARTER;
    return c;
}

static const uint8_t CC[] = {0xB0, 7, 100};

static void test_default_is_one_in_rest_out(void)
{
    fake_reset();
    app_config_t c;
    app_default_config(&fake_hal, &c);
    CHECK_EQ(c.dir[0], PORT_IN);
    for (int p = 1; p < FAKE_PORTS; p++) CHECK_EQ(c.dir[p], PORT_OUT);
    CHECK_EQ(c.dir[6], PORT_OFF); /* board has no port 6 */
    CHECK_EQ(c.route[0].out_mask, 0xFFFF); /* a chord route's mask is Parts: all 16 */
    CHECK(c.route[0].chord_enabled);
}

static void test_default_respects_caps(void)
{
    fake_reset();
    fake_caps[0] = HAL_PORT_CAN_OUT; /* first IN-capable port is 1 */
    fake_caps[3] = 0;                /* port 3 not populated       */
    app_config_t c;
    app_default_config(&fake_hal, &c);
    CHECK_EQ(c.dir[0], PORT_OUT);
    CHECK_EQ(c.dir[1], PORT_IN);
    CHECK_EQ(c.dir[3], PORT_OFF);
    CHECK_EQ(c.route[1].out_mask, 0xFFFF); /* Parts, whatever the ports */
}

static void test_routing_matrix(void)
{
    /* 2 in x 4 out:  in0 -> out1,out2   in3 -> out4,out5 */
    fake_reset();
    app_config_t c = blank();
    c.dir[0] = PORT_IN;
    c.dir[3] = PORT_IN;
    c.dir[1] = c.dir[2] = c.dir[4] = c.dir[5] = PORT_OUT;
    c.route[0].out_mask = BIT(1) | BIT(2);
    c.route[3].out_mask = BIT(4) | BIT(5);
    app_init(&fake_app, &fake_hal, &c);
    CHECK_EQ(app_stats(&fake_app)->config_errors, 0);

    feed(0, CC, 3);
    CHECK(out_is(1, CC, 3));
    CHECK(out_is(2, CC, 3));
    CHECK_EQ(fake_out_len[4] + fake_out_len[5], 0);
    clear_out();

    const uint8_t pb[] = {0xE1, 0, 64};
    feed(3, pb, 3);
    CHECK(out_is(4, pb, 3));
    CHECK(out_is(5, pb, 3));
    CHECK_EQ(fake_out_len[1] + fake_out_len[2], 0);
}

static void test_merge_two_inputs(void)
{
    fake_reset();
    app_config_t c = blank();
    c.dir[0] = c.dir[2] = PORT_IN;
    c.dir[1] = PORT_OUT;
    c.route[0].out_mask = BIT(1);
    c.route[2].out_mask = BIT(1);
    app_init(&fake_app, &fake_hal, &c);

    /* Interleave bytes from both inputs: each message must arrive whole. */
    const uint8_t a[] = {0x90, 60, 100};
    const uint8_t b[] = {0x91, 62, 90};
    for (int i = 0; i < 3; i++) {
        app_feed(&fake_app, 0, a[i]);
        app_feed(&fake_app, 2, b[i]);
    }
    const uint8_t exp[] = {0x90, 60, 100, 0x91, 62, 90};
    CHECK(out_is(1, exp, 6));
}

static void test_running_status_is_per_input(void)
{
    fake_reset();
    app_config_t c = blank();
    c.dir[0] = c.dir[2] = PORT_IN;
    c.dir[1] = PORT_OUT;
    c.route[0].out_mask = BIT(1);
    c.route[2].out_mask = BIT(1);
    app_init(&fake_app, &fake_hal, &c);

    const uint8_t a1[] = {0x90, 60, 100};
    const uint8_t b1[] = {0xB2, 1, 5};
    const uint8_t a2[] = {64, 100}; /* running status from input 0 */
    feed(0, a1, 3);
    feed(2, b1, 3);
    feed(0, a2, 2);
    const uint8_t exp[] = {0x90, 60, 100, 0xB2, 1, 5, 0x90, 64, 100};
    CHECK(out_is(1, exp, 9));
}

static void test_chords_per_input(void)
{
    /* Chords on input 0 only; input 2 passes notes untouched. */
    fake_reset();
    app_config_t c = blank();
    c.dir[0] = c.dir[2] = PORT_IN;
    c.dir[1] = PORT_OUT;
    c.route[0].out_mask = BIT(1);
    c.route[0].chord_enabled = true;
    c.route[2].out_mask = BIT(1);
    app_default_dests(&c); /* part 1 -> port 1 */
    app_init(&fake_app, &fake_hal, &c);

    const uint8_t n[] = {0x90, 48, 100};
    feed(2, n, 3);
    CHECK(out_is(1, n, 3));
    clear_out();

    feed(0, n, 3);
    for (int i = 0; i < 20; i++) {
        fake_now++;
        app_tick(&fake_app);
    }
    const uint8_t chord[] = {0x90, 48, 100, 0x90, 52, 100, 0x90, 55, 100};
    CHECK(out_is(1, chord, 9));
}

static void test_bad_config_is_corrected(void)
{
    fake_reset();
    fake_caps[0] = HAL_PORT_CAN_IN;
    fake_caps[1] = HAL_PORT_CAN_OUT;
    app_config_t c = blank();
    c.dir[0] = PORT_OUT; /* can't: IN-only            -> OFF (error 1) */
    c.dir[1] = PORT_IN;  /* can't: OUT-only           -> OFF (error 2) */
    c.dir[2] = PORT_IN;
    c.dir[3] = PORT_OUT;
    c.dir[7] = PORT_OUT; /* port doesn't exist        -> OFF (error 3) */
    c.route[2].out_mask = BIT(2) | BIT(3) | BIT(4); /* self + OFF port (error 4) */
    app_init(&fake_app, &fake_hal, &c);

    const app_config_t *a = app_config(&fake_app);
    CHECK_EQ(a->dir[0], PORT_OFF);
    CHECK_EQ(a->dir[1], PORT_OFF);
    CHECK_EQ(a->dir[7], PORT_OFF);
    CHECK_EQ(a->route[2].out_mask, BIT(3));
    CHECK_EQ(app_stats(&fake_app)->config_errors, 4);

    feed(0, CC, 3); /* OFF port: ignored */
    feed(2, CC, 3);
    CHECK(out_is(3, CC, 3));
    CHECK_EQ(fake_out_len[2], 0);
}

static void test_too_many_inputs(void)
{
    fake_reset();
    app_config_t c = blank();
    for (int p = 0; p < FAKE_PORTS; p++) c.dir[p] = PORT_IN;
    app_init(&fake_app, &fake_hal, &c);
    int ins = 0;
    for (int p = 0; p < FAKE_PORTS; p++) ins += app_config(&fake_app)->dir[p] == PORT_IN;
    CHECK_EQ(ins, APP_MAX_INPUTS);
    CHECK_EQ(app_stats(&fake_app)->config_errors, FAKE_PORTS - APP_MAX_INPUTS);
}

/* Two inputs (0, 2) merged into one output (1). */
static void setup_merge(void)
{
    fake_reset();
    app_config_t c = blank();
    c.dir[0] = c.dir[2] = PORT_IN;
    c.dir[1] = PORT_OUT;
    c.route[0].out_mask = BIT(1);
    c.route[2].out_mask = BIT(1);
    app_init(&fake_app, &fake_hal, &c);
}

static void tick(int ms)
{
    for (int i = 0; i < ms; i++) {
        fake_now++;
        app_tick(&fake_app);
    }
}

static const uint8_t SX_START[] = {0xF0, 0x7D, 0x01};

static void test_sysex_defers_and_replays(void)
{
    setup_merge();
    feed(0, SX_START, 3);
    feed(2, CC, 3);       /* would corrupt the SysEx: deferred */
    const uint8_t clk = 0xF8;
    feed(2, &clk, 1);     /* real-time is legal inside SysEx: immediate */
    const uint8_t sx2[] = {0x02, 0xF7};
    feed(0, sx2, 2);
    const uint8_t cc2[] = {0xB0, 7, 50};
    feed(2, cc2, 3);      /* SysEx over, but must not overtake the deferred CC */
    const uint8_t mid[] = {0xF0, 0x7D, 0x01, 0xF8, 0x02, 0xF7};
    CHECK(out_is(1, mid, 6));
    tick(1);
    const uint8_t exp[] = {0xF0, 0x7D, 0x01, 0xF8, 0x02, 0xF7, 0xB0, 7, 100, 0xB0, 7, 50};
    CHECK(out_is(1, exp, 12));
    CHECK_EQ(app_stats(&fake_app)->deferred, 2);
    CHECK_EQ(app_stats(&fake_app)->tx_dropped, 0);
}

static void test_deferred_note_off_beats_overflow(void)
{
    setup_merge();
    const uint8_t on[] = {0x91, 60, 100};
    feed(2, on, 3);       /* sounds before the SysEx starts */
    feed(0, SX_START, 3);
    for (int i = 0; i < APP_DEFER_DEPTH; i++) feed(2, CC, 3); /* fill the queue */
    const uint8_t off[] = {0x81, 60, 0};
    feed(2, off, 3);      /* queue full: evicts the oldest CC instead */
    const uint8_t eox = 0xF7;
    feed(0, &eox, 1);
    tick(1);
    /* Last thing out must be the note-off. */
    CHECK_EQ(fake_out[1][fake_out_len[1] - 3], 0x81);
    CHECK_EQ(fake_out[1][fake_out_len[1] - 2], 60);
    CHECK_EQ(app_stats(&fake_app)->tx_dropped, 1);
    CHECK_EQ(app_stats(&fake_app)->note_offs_lost, 0);
}

static void test_overflow_cancels_note_pair(void)
{
    setup_merge();
    feed(0, SX_START, 3);
    const uint8_t on[] = {0x91, 64, 100};
    feed(2, on, 3);
    for (int i = 1; i < APP_DEFER_DEPTH; i++) feed(2, CC, 3); /* queue now full */
    const uint8_t off[] = {0x81, 64, 0};
    feed(2, off, 3);      /* cancels the queued note-on: neither is sent */
    const uint8_t eox = 0xF7;
    feed(0, &eox, 1);
    tick(1);
    for (int i = 0; i + 2 < fake_out_len[1]; i++) {
        CHECK(!(fake_out[1][i] == 0x91 && fake_out[1][i + 1] == 64));
        CHECK(!(fake_out[1][i] == 0x81 && fake_out[1][i + 1] == 64));
    }
    CHECK_EQ(app_stats(&fake_app)->deferred, APP_DEFER_DEPTH - 1);
}

static void test_all_note_offs_overflow_is_counted(void)
{
    setup_merge();
    feed(0, SX_START, 3);
    for (int i = 0; i <= APP_DEFER_DEPTH; i++) {
        const uint8_t off[] = {0x81, (uint8_t)(30 + i), 0};
        feed(2, off, 3);
    }
    CHECK_EQ(app_stats(&fake_app)->note_offs_lost, 1);
}

static void test_colliding_sysex_dropped_whole(void)
{
    setup_merge();
    feed(0, SX_START, 3);
    const uint8_t other[] = {0xF0, 0x41, 0x10, 0xF7};
    feed(2, other, 4);    /* second SysEx collides: dropped, not interleaved */
    const uint8_t eox = 0xF7;
    feed(0, &eox, 1);
    tick(1);
    const uint8_t exp[] = {0xF0, 0x7D, 0x01, 0xF7};
    CHECK(out_is(1, exp, 4));
    CHECK_EQ(app_stats(&fake_app)->sysex_dropped, 1);
    feed(2, other, 4);    /* no collision now: goes through */
    CHECK_EQ(fake_out_len[1], 8);
}

static void test_unterminated_sysex_releases_lock(void)
{
    setup_merge();
    const uint8_t sx[] = {0xF0, 0x7D, 0x90, 60, 100}; /* SysEx cut off by a note-on */
    feed(0, sx, 5);
    feed(2, CC, 3);
    tick(1);
    const uint8_t exp[] = {0xF0, 0x7D, 0x90, 60, 100, 0xB0, 7, 100};
    CHECK(out_is(1, exp, 8));
}

static void test_stalled_sysex_times_out(void)
{
    setup_merge();
    feed(0, SX_START, 3); /* ...and then the cable is pulled */
    feed(2, CC, 3);
    tick(APP_SYSEX_TIMEOUT_MS - 1);
    CHECK_EQ(fake_out_len[1], 3);
    tick(1);              /* closed with F7, deferred CC flushed */
    const uint8_t exp[] = {0xF0, 0x7D, 0x01, 0xF7, 0xB0, 7, 100};
    CHECK(out_is(1, exp, 7));
    CHECK_EQ(app_stats(&fake_app)->sysex_timeouts, 1);
    const uint8_t rest[] = {0x02, 0x03, 0xF7}; /* late tail of the dead SysEx */
    feed(0, rest, 3);
    CHECK_EQ(fake_out_len[1], 7);
}

static void test_chord_from_other_input_waits_for_sysex(void)
{
    fake_reset();
    app_config_t c = blank();
    c.dir[0] = c.dir[2] = PORT_IN;
    c.dir[1] = PORT_OUT;
    c.route[0].out_mask = BIT(1);
    c.route[2].out_mask = BIT(1);
    c.route[2].chord_enabled = true;
    app_default_dests(&c); /* part 1 -> port 1 */
    app_init(&fake_app, &fake_hal, &c);

    feed(0, SX_START, 3);
    const uint8_t on[] = {0x90, 48, 100};
    feed(2, on, 3);
    tick(20);             /* chord fires, gets deferred behind the SysEx */
    CHECK_EQ(fake_out_len[1], 3);
    const uint8_t eox = 0xF7;
    feed(0, &eox, 1);
    tick(1);
    const uint8_t exp[] = {0xF0, 0x7D, 0x01, 0xF7, 0x90, 48, 100, 0x90, 52, 100, 0x90, 55, 100};
    CHECK(out_is(1, exp, 13));
}

/* ---- two instances (R1): each has its own state, clock and outputs ------- */

typedef struct {
    uint32_t now; /* ms */
    uint8_t out[FAKE_PORTS][64];
    int len[FAKE_PORTS];
} rig_t;

static uint8_t rig_caps(void *ctx, uint8_t port)
{
    (void)ctx;
    return port < FAKE_PORTS ? (HAL_PORT_CAN_IN | HAL_PORT_CAN_OUT) : 0;
}

static uint32_t rig_now_us(void *ctx) { return ((rig_t *)ctx)->now * 1000u; }

static bool rig_write(void *ctx, uint8_t port, const uint8_t *data, uint8_t len)
{
    rig_t *r = ctx;
    if (port >= FAKE_PORTS || r->len[port] + len > (int)sizeof r->out[port]) {
        return false;
    }
    memcpy(&r->out[port][r->len[port]], data, len);
    r->len[port] += len;
    return true;
}

static void test_two_instances_are_independent(void)
{
    static rig_t ra, rb;
    static app_t a, b;
    memset(&ra, 0, sizeof ra);
    memset(&rb, 0, sizeof rb);
    const hal_t ha = {&ra, rig_caps, rig_now_us, rig_write};
    const hal_t hb = {&rb, rig_caps, rig_now_us, rig_write};

    app_config_t c;
    app_default_config(&ha, &c); /* port 0 IN, chords on, -> ports 1-5 */
    app_init(&a, &ha, &c);
    c.chord.settle_ms = 40; /* b settles slower: proves configs aren't shared */
    app_init(&b, &hb, &c);

    /* a gets C3, b gets the first key of a two-key D minor at the same time. */
    const uint8_t c3[] = {0x90, 48, 100}, d3[] = {0x90, 50, 90}, f3[] = {0x90, 53, 90};
    for (int i = 0; i < 3; i++) app_feed(&a, 0, c3[i]);
    for (int i = 0; i < 3; i++) app_feed(&b, 0, d3[i]);
    for (int i = 0; i < 3; i++) app_feed(&b, 0, f3[i]);

    /* 20 ms: a (15 ms settle) has played C major; b (40 ms) is still gathering. */
    for (int t = 1; t <= 20; t++) {
        ra.now = rb.now = (uint32_t)t;
        app_tick(&a);
        app_tick(&b);
    }
    const uint8_t cmaj[] = {0x90, 48, 100, 0x90, 52, 100, 0x90, 55, 100};
    CHECK_EQ(ra.len[1], 9);
    CHECK(memcmp(ra.out[1], cmaj, 9) == 0);
    CHECK_EQ(rb.len[1], 0);

    for (int t = 21; t <= 45; t++) {
        rb.now = (uint32_t)t;
        app_tick(&b);
    }
    const uint8_t dmin[] = {0x90, 50, 90, 0x90, 53, 90, 0x90, 57, 90};
    CHECK_EQ(rb.len[1], 9);
    CHECK(memcmp(rb.out[1], dmin, 9) == 0);
    CHECK_EQ(ra.len[1], 9); /* b's chord never leaked into a */
    CHECK_EQ(app_stats(&a)->rx_bytes, 3);
    CHECK_EQ(app_stats(&b)->rx_bytes, 6);
}

void run_router_tests(void)
{
    printf("router\n");
    RUN_TEST(test_default_is_one_in_rest_out);
    RUN_TEST(test_default_respects_caps);
    RUN_TEST(test_routing_matrix);
    RUN_TEST(test_merge_two_inputs);
    RUN_TEST(test_running_status_is_per_input);
    RUN_TEST(test_chords_per_input);
    RUN_TEST(test_bad_config_is_corrected);
    RUN_TEST(test_too_many_inputs);
    RUN_TEST(test_sysex_defers_and_replays);
    RUN_TEST(test_deferred_note_off_beats_overflow);
    RUN_TEST(test_overflow_cancels_note_pair);
    RUN_TEST(test_all_note_offs_overflow_is_counted);
    RUN_TEST(test_colliding_sysex_dropped_whole);
    RUN_TEST(test_unterminated_sysex_releases_lock);
    RUN_TEST(test_stalled_sysex_times_out);
    RUN_TEST(test_chord_from_other_input_waits_for_sysex);
    RUN_TEST(test_two_instances_are_independent);
}
