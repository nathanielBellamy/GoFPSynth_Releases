/*
 * Settings format (R4): round trip, compatibility both ways, SysEx transport,
 * and applying settings received by SysEx while playing.
 */
#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "settings.h"
#include "test.h"

/* A config with something non-default in every record. */
static app_config_t busy_config(void)
{
    app_config_t c;
    app_default_config(&fake_hal, &c);
    c.route[0].chord_enabled = false;
    c.chord.mode = CHORD_MODE_DIATONIC;
    c.chord.key = 7;
    c.chord.scale = CHORD_SCALE_DORIAN;
    c.chord.latch = 1;
    c.chord.settle_ms = 22;
    c.chord.shapes[3].intervals[3] = 11; /* 4 keys = m(maj7) */
    for (uint8_t p = 1; p < 6; p++) {
        chord_part_t *t = &c.chord.parts[p];
        t->tones = (uint8_t)p;
        t->octave = (int8_t)(-(int)p + 2);
        t->rhythm = (uint8_t)(p % CHORD_NUM_RHYTHMS);
        t->rate = p;
        t->gate = (uint8_t)(10 * p);
        t->transpose = -7;
        t->level = 60;
        t->swing = 66;
        t->strum_dir = CHORD_STRUM_ALTERNATE;
        t->vel_top = 12;
        t->vel_inner = -9;
        t->inv_follow = (uint8_t)(p % CHORD_NUM_INV_FOLLOWS);
        t->harmony = (uint8_t)(1 + p % CHORD_MAX_VOICES);
        t->harmony_mode = (uint8_t)(p % CHORD_NUM_HARMONY_MODES);
    }
    c.chord.reach = CHORD_REACH_INVERSION;
    c.chord.ensemble.deal = CHORD_DEAL_STEPS;
    c.chord.ensemble.steps[5] = (chord_step_t){CHORD_STEP_ALL, 6};
    c.chord.ensemble.swing = 60;
    c.clock_mode = CLOCK_FOLLOW;
    c.clock_out_mask = 0x10A;         /* port 8 too: masks are 16 bits (R5) */
    c.route[0].out_mask = 0x3FE;      /* ports 1-9 */
    c.tempo_us_per_quarter = 432100;
    return c;
}

static void test_round_trip(void)
{
    fake_reset();
    app_config_t a = busy_config(), b;
    uint8_t blob1[SETTINGS_MAX_BYTES], blob2[SETTINGS_MAX_BYTES];
    size_t n1 = settings_write(&a, blob1, sizeof blob1);
    CHECK(n1 > 0 && n1 <= SETTINGS_MAX_BYTES);
    app_default_config(&fake_hal, &b); /* defaults first */
    CHECK(settings_read(&b, blob1, n1));
    size_t n2 = settings_write(&b, blob2, sizeof blob2);
    CHECK(n1 == n2 && memcmp(blob1, blob2, n1) == 0); /* everything survived */
    CHECK(b.chord.parts[3].transpose == -7 && b.tempo_us_per_quarter == 432100);
    CHECK(b.chord.ensemble.steps[5].port == CHORD_STEP_ALL);
    CHECK_EQ(b.clock_out_mask, 0x10A);
    CHECK_EQ(b.route[0].out_mask, 0x3FE);
    CHECK(b.chord.reach == CHORD_REACH_INVERSION && b.chord.parts[2].inv_follow == CHORD_INV_BASS);
    CHECK(b.chord.parts[3].harmony == 4 && b.chord.parts[3].harmony_mode == CHORD_HARMONY_TIE);
    CHECK_EQ(settings_write(&a, blob1, 10), 0); /* too small: refused, not truncated */
}

/* Newer firmware, older settings: a record shorter than today's keeps the rest at defaults.
 * Older firmware, newer settings: an unknown record is skipped. */
static void test_compatibility(void)
{
    fake_reset();
    app_config_t c;
    app_default_config(&fake_hal, &c);
    const uint8_t blob[] = {
        'M', 'R', 1,
        99, 3, 1, 2, 3,          /* a record from the future: skipped */
        4, 4, 2, 0x01, 1, 0xFF,  /* part 2: tones=root, inversion 1, octave -1, nothing more */
    };
    CHECK(settings_read(&c, blob, sizeof blob));
    CHECK_EQ(c.chord.parts[2].tones, CHORD_TONE_ROOT);
    CHECK_EQ(c.chord.parts[2].inversion, 1);
    CHECK_EQ(c.chord.parts[2].octave, -1);
    CHECK_EQ(c.chord.parts[2].rhythm, CHORD_RHYTHM_HOLD); /* missing tail: default */
    CHECK_EQ(c.chord.parts[2].level, 100);
    CHECK_EQ(c.chord.parts[2].harmony, 1);
    CHECK_EQ(c.chord.parts[2].harmony_mode, CHORD_HARMONY_RETRIGGER);
    CHECK_EQ(c.chord.parts[1].tones, CHORD_TONES_ALL);    /* untouched part */

    /* The 8-port record (8-bit masks) of older blobs still reads. */
    const uint8_t old_ports[] = {'M', 'R', 1, 1, 6, PORT_IN, 0x06, 1, PORT_OUT, 0, 0};
    CHECK(settings_read(&c, old_ports, sizeof old_ports));
    CHECK_EQ(c.route[0].out_mask, 0x06);
    CHECK(c.route[0].chord_enabled && c.dir[1] == PORT_OUT);

    const uint8_t bad_magic[] = {'X', 'R', 1};
    const uint8_t truncated[] = {'M', 'R', 1, 4, 30, 2, 1};
    CHECK(!settings_read(&c, bad_magic, sizeof bad_magic));
    CHECK(!settings_read(&c, truncated, sizeof truncated));
}

static void test_sysex_transport(void)
{
    fake_reset();
    app_config_t a = busy_config(), b;
    uint8_t sx[SETTINGS_SYSEX_MAX];
    size_t n = settings_to_sysex(&a, sx, sizeof sx);
    CHECK(n > 8 && n <= SETTINGS_SYSEX_MAX);
    CHECK(sx[0] == 0xF0 && sx[1] == 0x7D && sx[n - 1] == 0xF7);
    int clean = 1, msgs = 0;
    for (size_t i = 0; i < n; i++) {
        if (sx[i] == 0xF0) msgs++;
        else clean &= sx[i] < 0x80 || sx[i] == 0xF7; /* 7-bit inside each message */
    }
    CHECK(clean);
    CHECK(msgs >= 1 && msgs <= SETTINGS_CHUNKS);
    app_default_config(&fake_hal, &b);
    CHECK(settings_from_sysex(&b, sx, n));
    uint8_t x1[SETTINGS_MAX_BYTES], x2[SETTINGS_MAX_BYTES];
    size_t l1 = settings_write(&a, x1, sizeof x1), l2 = settings_write(&b, x2, sizeof x2);
    CHECK(l1 == l2 && memcmp(x1, x2, l1) == 0);
    sx[1] = 0x41; /* someone else's SysEx (Roland) */
    CHECK(!settings_from_sysex(&b, sx, n));
}

/* Settings arrive while a chord is held: its notes are released, then the new
 * settings play (port 1 becomes an arp). The SysEx also passes through. */
static void test_apply_by_sysex_while_playing(void)
{
    fake_reset();
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.route[0].out_mask = 0x02;
    app_init(&fake_app, &fake_hal, &cfg);
    const uint8_t on[] = {0x90, 48, 100};
    for (int i = 0; i < 3; i++) app_feed(&fake_app, 0, on[i]);
    for (int t = 0; t < 20; t++) {
        fake_now++;
        app_tick(&fake_app);
    }
    CHECK_EQ(fake_out_len[1], 9); /* C E G sounding */
    fake_out_len[1] = 0;

    app_config_t next = cfg;
    next.chord.parts[1].rhythm = CHORD_RHYTHM_UP;
    uint8_t sx[SETTINGS_SYSEX_MAX];
    size_t n = settings_to_sysex(&next, sx, sizeof sx);
    for (size_t i = 0; i < n; i++) app_feed(&fake_app, 0, sx[i]);
    CHECK_EQ(fake_app.settings_applied, 1);
    CHECK_EQ(app_config(&fake_app)->chord.parts[1].rhythm, CHORD_RHYTHM_UP);
    /* port 1 got: the SysEx passed through, then the chord's three note-offs */
    CHECK((int)n + 9 == fake_out_len[1]);
    CHECK(memcmp(fake_out[1], sx, n) == 0);
    CHECK(fake_out[1][n] == 0x80 && fake_out[1][n + 3] == 0x80 && fake_out[1][n + 6] == 0x80);

    /* Someone else's SysEx: passed through, not applied */
    fake_out_len[1] = 0;
    const uint8_t other[] = {0xF0, 0x43, 0x10, 0x4C, 0x00, 0xF7};
    for (size_t i = 0; i < sizeof other; i++) app_feed(&fake_app, 0, other[i]);
    CHECK_EQ(fake_app.settings_applied, 1);
    CHECK_EQ(fake_out_len[1], (int)sizeof other);
}

/* Destinations (plan/04): the most there can be (several records, several SysEx chunks),
 * none at all (clears the receiver's), and an app receiving them chunk by chunk. */
static void test_dests_round_trip(void)
{
    fake_reset();
    app_config_t a, b;
    app_default_config(&fake_hal, &a);
    a.dest_count = APP_MAX_DESTS;
    for (int i = 0; i < APP_MAX_DESTS; i++) {
        a.dest[i] = (app_dest_t){(uint8_t)(i % 16), (uint8_t)(1 + i % 5), (uint8_t)(i % 17 == 16 ? APP_DEST_CH_PART : i % 17),
                                 (int8_t)(i % 7 - 3)};
    }
    static uint8_t sx[SETTINGS_SYSEX_MAX];
    size_t n = settings_to_sysex(&a, sx, sizeof sx);
    CHECK(n > 0);
    int msgs = 0;
    for (size_t i = 0; i < n; i++) msgs += sx[i] == 0xF0;
    CHECK(msgs >= 2); /* too big for one 1 KB message */
    app_default_config(&fake_hal, &b);
    CHECK(settings_from_sysex(&b, sx, n));
    CHECK_EQ(b.dest_count, APP_MAX_DESTS);
    CHECK(memcmp(a.dest, b.dest, sizeof a.dest) == 0);

    /* none: the receiver's destinations go too */
    app_config_t none = a;
    none.dest_count = 0;
    size_t m = settings_to_sysex(&none, sx, sizeof sx);
    CHECK(settings_from_sysex(&b, sx, m));
    CHECK_EQ(b.dest_count, 0);

    /* an app takes the chunks in, byte by byte, and runs them */
    app_init(&fake_app, &fake_hal, &b);
    uint8_t before = fake_app.settings_applied;
    n = settings_to_sysex(&a, sx, sizeof sx);
    for (size_t i = 0; i < n; i++) app_feed(&fake_app, 0, sx[i]);
    CHECK_EQ((uint8_t)(fake_app.settings_applied - before), 1);
    CHECK_EQ(app_config(&fake_app)->dest_count, APP_MAX_DESTS);
    /* a chunk out of order drops the transfer: nothing applied */
    uint8_t applied = fake_app.settings_applied;
    size_t second = 1;
    while (sx[second] != 0xF0) second++;
    for (size_t i = second; i < n; i++) app_feed(&fake_app, 0, sx[i]);
    CHECK_EQ(fake_app.settings_applied, applied);
}

void run_settings_tests(void)
{
    printf("settings\n");
    RUN_TEST(test_round_trip);
    RUN_TEST(test_compatibility);
    RUN_TEST(test_sysex_transport);
    RUN_TEST(test_apply_by_sysex_while_playing);
    RUN_TEST(test_dests_round_trip);
}
