/*
 * Ensemble arp tests (M5): one pattern dealt across member ports, end to end
 * through the router with the fake HAL (1 ms clock). 120 BPM, 1/16 = 125 ms.
 */
#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "test.h"

enum { C2 = 36, C3 = 48, E3 = 52, G3 = 55 };

typedef struct {
    uint32_t ms;
    uint8_t port, status, note;
} ev_t;

static ev_t s_ev[1024];
static int s_n;
static uint8_t s_sounding[FAKE_PORTS][16][128];
static int s_bad;

static void collect(void)
{
    for (int port = 1; port < FAKE_PORTS; port++) {
        for (int i = 0; i + 2 < fake_out_len[port]; i += 3) {
            uint8_t st = fake_out[port][i], n = fake_out[port][i + 1], v = fake_out[port][i + 2];
            if (s_n < 1024) s_ev[s_n++] = (ev_t){fake_now, (uint8_t)port, st, n};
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

static int balanced(void)
{
    if (s_bad) return 0;
    for (int p = 0; p < FAKE_PORTS; p++)
        for (int ch = 0; ch < 16; ch++)
            for (int n = 0; n < 128; n++)
                if (s_sounding[p][ch][n]) return 0;
    return 1;
}

/* Ports 1..`members` join the ensemble; the rest of ports 1-5 stay off the route. */
static chord_ensemble_t setup_ensemble(int members, uint8_t deal)
{
    fake_reset();
    s_n = 0;
    s_bad = 0;
    memset(s_sounding, 0, sizeof s_sounding);
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.route[0].out_mask = (uint8_t)(((1u << members) - 1u) << 1);
    app_init(&fake_app, &fake_hal, &cfg);
    for (int p = 1; p <= members; p++) {
        chord_part_t part;
        chord_default_part(&part);
        part.rhythm = CHORD_RHYTHM_ENSEMBLE;
        app_set_part(&fake_app, (uint8_t)p, &part);
    }
    chord_ensemble_t ens;
    chord_default_ensemble(&ens);
    ens.deal = deal;
    app_set_ensemble(&fake_app, &ens);
    collect();
    return ens;
}

/* The note-ons in order: "port:note" pairs */
static int ons(uint8_t *ports, uint8_t *notes, uint32_t *times, int max)
{
    int k = 0;
    for (int i = 0; i < s_n && k < max; i++) {
        if ((s_ev[i].status & 0xF0) == 0x90) {
            ports[k] = s_ev[i].port;
            notes[k] = s_ev[i].note;
            if (times) times[k] = s_ev[i].ms;
            k++;
        }
    }
    return k;
}

static void test_round_robin(void)
{
    setup_ensemble(3, CHORD_DEAL_ROUND_ROBIN);
    key(1, C3);
    run_to(15 + 125 * 5 + 5);
    uint8_t port[8], note[8];
    uint32_t t[8];
    CHECK_EQ(ons(port, note, t, 8), 6);
    const uint8_t want_port[] = {1, 2, 3, 1, 2, 3}, want_note[] = {C3, E3, G3, C3, E3, G3};
    CHECK(memcmp(port, want_port, 6) == 0);
    CHECK(memcmp(note, want_note, 6) == 0);
    for (int i = 1; i < 6; i++) CHECK(t[i] - t[i - 1] >= 124 && t[i] - t[i - 1] <= 126);
    key(0, C3);
    run_to(fake_now + 200);
    CHECK(balanced());
}

static void test_ping_pong(void)
{
    setup_ensemble(3, CHORD_DEAL_PING_PONG);
    key(1, C3);
    run_to(15 + 125 * 5 + 5);
    uint8_t port[8], note[8];
    CHECK_EQ(ons(port, note, NULL, 8), 6);
    const uint8_t want[] = {1, 2, 3, 2, 1, 2};
    CHECK(memcmp(port, want, 6) == 0);
    key(0, C3);
    CHECK(balanced());
}

/* Each tone goes to the ports whose Plays include it; each in its own register. */
static void test_by_part_in_own_register(void)
{
    setup_ensemble(3, CHORD_DEAL_BY_PART);
    chord_part_t bass, upper, thirds;
    chord_default_part(&bass);
    bass.rhythm = CHORD_RHYTHM_ENSEMBLE;
    bass.tones = CHORD_TONE_ROOT;
    bass.octave = -1;
    upper = bass;
    upper.tones = CHORD_TONE_THIRD | CHORD_TONE_FIFTH;
    upper.octave = 0;
    thirds = upper;
    thirds.tones = CHORD_TONE_THIRD;
    app_set_part(&fake_app, 1, &bass);
    app_set_part(&fake_app, 2, &upper);
    app_set_part(&fake_app, 3, &thirds);
    collect();
    key(1, C3);
    run_to(15 + 125 * 2 + 5); /* C, E, G */
    uint8_t port[8], note[8];
    CHECK_EQ(ons(port, note, NULL, 8), 4);
    CHECK(port[0] == 1 && note[0] == C2);                     /* root -> bass, an octave down */
    CHECK(port[1] == 2 && note[1] == E3 && port[2] == 3 && note[2] == E3); /* 3rd -> both */
    CHECK(port[3] == 2 && note[3] == G3);                     /* 5th -> upper only */
    key(0, C3);
    CHECK(balanced());
}

static void test_density_two(void)
{
    chord_ensemble_t ens = setup_ensemble(3, CHORD_DEAL_ROUND_ROBIN);
    ens.density = 2;
    app_set_ensemble(&fake_app, &ens);
    key(1, C3);
    run_to(15 + 125 * 2 + 5);
    uint8_t port[8], note[8];
    CHECK_EQ(ons(port, note, NULL, 8), 6); /* 3 steps x 2 ports */
    /* steps deal ports 1+2, 2+3, 3+1; within a step they fire in port order */
    const uint8_t want_port[] = {1, 2, 2, 3, 1, 3}, want_note[] = {C3, C3, E3, E3, G3, G3};
    CHECK(memcmp(port, want_port, 6) == 0);
    CHECK(memcmp(note, want_note, 6) == 0);
    key(0, C3);
    CHECK(balanced());
}

static void test_random_deal(void)
{
    chord_ensemble_t ens = setup_ensemble(4, CHORD_DEAL_RANDOM);
    ens.density = 2;
    app_set_ensemble(&fake_app, &ens);
    key(1, C3);
    run_to(15 + 125 * 39 + 5); /* 40 steps */
    uint8_t port[100], note[100];
    int k = ons(port, note, NULL, 100);
    CHECK_EQ(k, 80); /* exactly `density` ports per step */
    int used[FAKE_PORTS] = {0};
    for (int i = 0; i < k; i += 2) {
        CHECK(port[i] != port[i + 1]); /* two different ports each step */
        CHECK(note[i] == note[i + 1]); /* playing the same note */
        used[port[i]]++;
        used[port[i + 1]]++;
    }
    for (int p = 1; p <= 4; p++) CHECK(used[p] > 0); /* everyone gets dealt in */
    key(0, C3);
    CHECK(balanced());
}

/* Port 1 in the ensemble, port 2 holding the chord: they don't interfere. */
static void test_mixed_with_hold_and_leaving(void)
{
    setup_ensemble(2, CHORD_DEAL_ROUND_ROBIN);
    chord_part_t hold;
    chord_default_part(&hold);
    app_set_part(&fake_app, 2, &hold); /* port 2 leaves: holds the full chord */
    collect();
    key(1, C3);
    run_to(15 + 125 * 2 + 5);
    uint8_t port[8], note[8];
    int k = ons(port, note, NULL, 8);
    CHECK_EQ(k, 6); /* port 2: C E G once; port 1: C, E, G stepped (the only member) */
    int p1 = 0, p2 = 0;
    for (int i = 0; i < k; i++) *(port[i] == 1 ? &p1 : &p2) += 1;
    CHECK_EQ(p1, 3);
    CHECK_EQ(p2, 3);

    /* Port 1 leaves too: the ensemble stops, its note is released; port 2 keeps holding. */
    app_set_part(&fake_app, 1, &hold);
    collect();
    run_to(fake_now + 500);
    key(0, C3);
    CHECK(balanced());
}

/* Presses, releases, ensemble/part changes, transport jumps: nothing sticks anywhere. */
static void test_soak(void)
{
    chord_ensemble_t ens = setup_ensemble(4, CHORD_DEAL_ROUND_ROBIN);
    uint32_t rng = 777;
    uint8_t down[4] = {0};
    for (int i = 0; i < 2000; i++) {
        rng = rng * 1103515245u + 12345u;
        uint32_t r = rng >> 16;
        if (r % 13 == 0) {
            ens.pattern = (uint8_t)(r % CHORD_NUM_ENS_PATTERNS);
            ens.deal = (uint8_t)((r / 7) % CHORD_NUM_DEALS);
            ens.rate = (uint8_t)(r % CHORD_NUM_RATES);
            ens.gate = (uint8_t)(10 + r % 91);
            ens.span = (uint8_t)(1 + r % 3);
            ens.density = (uint8_t)(1 + r % 4);
            ens.length = (uint8_t)(1 + r % CHORD_MAX_STEPS);
            for (int k = 0; k < CHORD_MAX_STEPS; k++)
                ens.steps[k] = (chord_step_t){(uint8_t)((r >> k) % 6), (uint8_t)((r + (uint32_t)k) % 8)};
            app_set_ensemble(&fake_app, &ens);
            collect();
        } else if (r % 11 == 0) {
            chord_part_t part;
            chord_default_part(&part);
            part.rhythm = (uint8_t)(r % CHORD_NUM_RHYTHMS);
            part.tones = (uint8_t)(1 + r % 15);
            part.octave = (int8_t)((int)(r % 3) - 1);
            app_set_part(&fake_app, (uint8_t)(1 + r % 4), &part);
            collect();
        } else if (r % 17 == 0) {
            app_locate(&fake_app, (r * 7u) % 20000u, (uint16_t)r, (r & 1u) != 0);
        } else {
            int k = (int)(r % 4);
            key(!down[k], (uint8_t)(C3 + k * 2));
            down[k] = !down[k];
        }
        run_to(fake_now + (r % 90));
    }
    for (int k = 0; k < 4; k++)
        if (down[k]) key(0, (uint8_t)(C3 + k * 2));
    run_to(fake_now + 500);
    CHECK(s_n > 300);
    CHECK(balanced());
}

/* Explicit step list: the default is the plan's A:root, B:3rd, C:5th, B:7th. */
static void test_step_list(void)
{
    chord_ensemble_t ens = setup_ensemble(3, CHORD_DEAL_STEPS);
    CHECK_EQ(ens.length, 4);
    key(1, C3);
    key(1, 50);
    key(1, 52); /* 3 keys: C7 = C E G Bb */
    run_to(15 + 125 * 7 + 5);
    uint8_t port[16], note[16];
    int k = ons(port, note, NULL, 16);
    CHECK_EQ(k, 8);
    const uint8_t want_port[] = {1, 2, 3, 2, 1, 2, 3, 2};
    const uint8_t want_note[] = {C3, E3, G3, 58, C3, E3, G3, 58};
    CHECK(memcmp(port, want_port, 8) == 0);
    CHECK(memcmp(note, want_note, 8) == 0);
    key(0, 52);
    key(0, 50);
    key(0, C3);
    run_to(fake_now + 200);
    CHECK(balanced());

    /* Rests, "all", an octave up, a 7th the triad doesn't have, a non-member port */
    ens = setup_ensemble(2, CHORD_DEAL_STEPS);
    ens.length = 5;
    ens.steps[0] = (chord_step_t){CHORD_STEP_ALL, 0};  /* both: C3 */
    ens.steps[1] = (chord_step_t){CHORD_STEP_REST, 0}; /* nobody */
    ens.steps[2] = (chord_step_t){2, 6};               /* port 2: 5th, octave up: G4 */
    ens.steps[3] = (chord_step_t){1, 3};               /* 7th of a triad: rest */
    ens.steps[4] = (chord_step_t){5, 0};               /* port 5 isn't a member: rest */
    app_set_ensemble(&fake_app, &ens);
    key(1, C3);
    run_to(15 + 125 * 4 + 5);
    k = ons(port, note, NULL, 16);
    CHECK_EQ(k, 3);
    CHECK(port[0] == 1 && note[0] == C3 && port[1] == 2 && note[1] == C3);
    CHECK(port[2] == 2 && note[2] == 67);
    key(0, C3);
    CHECK(balanced());
}

void run_ensemble_tests(void)
{
    printf("ensemble\n");
    RUN_TEST(test_round_robin);
    RUN_TEST(test_ping_pong);
    RUN_TEST(test_by_part_in_own_register);
    RUN_TEST(test_density_two);
    RUN_TEST(test_random_deal);
    RUN_TEST(test_mixed_with_hold_and_leaving);
    RUN_TEST(test_step_list);
    RUN_TEST(test_soak);
}
