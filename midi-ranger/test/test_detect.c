/*
 * Chord detection modes (M6): Casio (count), Fingered (recognise), Diatonic
 * (key/scale). End to end through the router; port 1 plays the full chord.
 */
#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "test.h"

enum { C3 = 48, D3 = 50, E3 = 52, F3 = 53, G3 = 55, A3 = 57, B3 = 59, C4 = 60 };

static void setup_mode(uint8_t mode, uint8_t key, uint8_t scale)
{
    fake_reset();
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.route[0].out_mask = 0x02;
    cfg.chord.mode = mode;
    cfg.chord.key = key;
    cfg.chord.scale = scale;
    app_init(&fake_app, &fake_hal, &cfg);
}

/* Press `keys` together, let them settle, return what port 1 plays (sorted). */
static int play(const uint8_t *keys, int n, uint8_t *out)
{
    for (int i = 0; i < n; i++) {
        const uint8_t m[] = {0x90, keys[i], 100};
        for (int k = 0; k < 3; k++) app_feed(&fake_app, 0, m[k]);
    }
    fake_out_len[1] = 0;
    for (int t = 0; t < 20; t++) {
        fake_now++;
        app_tick(&fake_app);
    }
    int count = 0;
    for (int i = 0; i + 2 < fake_out_len[1]; i += 3)
        if ((fake_out[1][i] & 0xF0) == 0x90 && fake_out[1][i + 2]) out[count++] = fake_out[1][i + 1];
    for (int i = 1; i < count; i++) /* sort */
        for (int j = i; j > 0 && out[j - 1] > out[j]; j--) {
            uint8_t x = out[j];
            out[j] = out[j - 1];
            out[j - 1] = x;
        }
    for (int i = 0; i < n; i++) { /* release, so the next case starts clean */
        const uint8_t m[] = {0x80, keys[i], 0};
        for (int k = 0; k < 3; k++) app_feed(&fake_app, 0, m[k]);
    }
    return count;
}

#define EXPECT_CHORD(keys, ...)                                                     \
    do {                                                                            \
        const uint8_t _k[] = keys, _w[] = {__VA_ARGS__};                            \
        uint8_t _o[8];                                                              \
        int _n = play(_k, (int)sizeof _k, _o);                                      \
        g_test_checks++;                                                            \
        if (_n != (int)sizeof _w || memcmp(_o, _w, sizeof _w) != 0) {               \
            g_test_failures++;                                                      \
            fprintf(stderr, "  FAIL %s:%d: got", __FILE__, __LINE__);               \
            for (int _i = 0; _i < _n; _i++) fprintf(stderr, " %d", _o[_i]);         \
            fprintf(stderr, "\n");                                                  \
        }                                                                           \
    } while (0)
#define K(...) {__VA_ARGS__}

static void test_fingered_recognises_chords(void)
{
    setup_mode(CHORD_MODE_FINGERED, 0, 0);
    EXPECT_CHORD(K(C3, E3, G3), C3, E3, G3);                 /* C        */
    EXPECT_CHORD(K(E3, G3, C4), C3, E3, G3);                 /* C, 1st inversion: root at/below the bass */
    EXPECT_CHORD(K(A3, C4, 64), A3, C4, 64);                 /* Am       */
    EXPECT_CHORD(K(B3, 62, 65), B3, 62, 65);                 /* Bdim     */
    EXPECT_CHORD(K(C3, E3, 56), C3, E3, 56);                 /* Caug     */
    EXPECT_CHORD(K(C3, F3, G3), C3, F3, G3);                 /* Csus4    */
    EXPECT_CHORD(K(C3, D3, G3), C3, D3, G3);                 /* Csus2    */
    EXPECT_CHORD(K(C3, E3, 58), C3, E3, G3, 58);             /* C7, no 5th played */
    EXPECT_CHORD(K(C3, E3, G3, B3), C3, E3, G3, B3);         /* Cmaj7    */
    EXPECT_CHORD(K(C3, 51, 54, 58), C3, 51, 54, 58);         /* Cm7b5    */
    EXPECT_CHORD(K(C3, 51, 54, A3), C3, 51, 54, A3);         /* Cdim7    */
    EXPECT_CHORD(K(C3, F3, G3, 58), C3, F3, G3, 58);         /* C7sus4   */
}

/* Same notes, two readings: the bass note decides. */
static void test_fingered_bass_decides(void)
{
    setup_mode(CHORD_MODE_FINGERED, 0, 0);
    EXPECT_CHORD(K(A3, C4, 64, 67), A3, C4, 64, 67);         /* A bass: Am7 */
    EXPECT_CHORD(K(C3, E3, G3, A3), C3, E3, G3, A3);         /* C bass: C6  */
}

static void test_fingered_falls_back_to_casio(void)
{
    setup_mode(CHORD_MODE_FINGERED, 0, 0);
    EXPECT_CHORD(K(C3), C3, E3, G3);                         /* 1 key: major   */
    EXPECT_CHORD(K(C3, 65), C3, 51, G3);                     /* 2 keys: minor  */
    EXPECT_CHORD(K(C3, 49, D3), C3, E3, G3, 58);             /* cluster: Casio (3 keys = 7th) */
}

static void test_diatonic_c_major(void)
{
    setup_mode(CHORD_MODE_DIATONIC, 0 /* C */, CHORD_SCALE_MAJOR);
    EXPECT_CHORD(K(C3), C3, E3, G3);                         /* I   C    */
    EXPECT_CHORD(K(D3), D3, F3, A3);                         /* ii  Dm   */
    EXPECT_CHORD(K(G3), G3, B3, 62);                         /* V   G    */
    EXPECT_CHORD(K(B3), B3, 62, 65);                         /* vii Bdim */
    EXPECT_CHORD(K(G3, C4), G3, B3, 62, 65);                 /* 2 keys: G7 */
    EXPECT_CHORD(K(C3, G3), C3, E3, G3, B3);                 /* Cmaj7    */
    EXPECT_CHORD(K(54), F3, A3, C4);                         /* F# isn't in C major: snaps down to F */
}

static void test_diatonic_other_keys_and_scales(void)
{
    setup_mode(CHORD_MODE_DIATONIC, 2 /* D */, CHORD_SCALE_MAJOR);
    EXPECT_CHORD(K(D3), D3, 54, A3);                         /* D major: I = D */
    EXPECT_CHORD(K(54), 54, A3, 61);                         /* iii = F#m */
    setup_mode(CHORD_MODE_DIATONIC, 9 /* A */, CHORD_SCALE_MINOR);
    EXPECT_CHORD(K(A3), A3, C4, 64);                         /* i = Am  */
    EXPECT_CHORD(K(E3), E3, G3, B3);                         /* v = Em (natural minor) */
    setup_mode(CHORD_MODE_DIATONIC, 9, CHORD_SCALE_HARMONIC_MINOR);
    EXPECT_CHORD(K(E3), E3, 56, B3);                         /* V = E (harmonic minor) */
    EXPECT_CHORD(K(E3, A3), E3, 56, B3, 62);                 /* V7 = E7 */
}

static void test_casio_unchanged(void)
{
    setup_mode(CHORD_MODE_CASIO, 0, 0);
    EXPECT_CHORD(K(C3, E3, G3), C3, E3, G3, 58);             /* 3 keys = 7th, as always */
}

static void test_chord_memory(void)
{
    setup_mode(CHORD_MODE_MEMORY, 0, 0);
    EXPECT_CHORD(K(C3), C3, E3, G3);                         /* nothing captured: major */
    EXPECT_CHORD(K(C3, G3, 62, 64), C3, G3, 62, 64);         /* capture C G D E (an open add9) */
    EXPECT_CHORD(K(F3), F3, C4, 67, 69);                     /* 1 key: the same shape on F */
    EXPECT_CHORD(K(A3), A3, 64, 71, 73);                     /* ... and on A */
    EXPECT_CHORD(K(D3, A3), D3, A3);                         /* a new capture: a fifth */
    EXPECT_CHORD(K(G3), G3, 62);                             /* replayed */
}

/* ---- diatonic reach: press keys one at a time, watch what each port sounds ---- */

static uint8_t g_on[FAKE_PORTS][128];
static int g_seen[FAKE_PORTS];
static int g_note_ons[FAKE_PORTS][128]; /* note-ons sent since setup */

static void setup_reach(void)
{
    fake_reset();
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.route[0].out_mask = 0x0E; /* ports 1-3 */
    cfg.chord.mode = CHORD_MODE_DIATONIC;
    cfg.chord.reach = CHORD_REACH_INVERSION;
    cfg.chord.parts[2].inv_follow = CHORD_INV_OFF;     /* port 2: never moves  */
    cfg.chord.parts[3].tones = CHORD_TONE_ROOT;         /* port 3: a bass that  */
    cfg.chord.parts[3].inv_follow = CHORD_INV_BASS;     /* plays the slash note */
    app_init(&fake_app, &fake_hal, &cfg);
    memset(g_on, 0, sizeof g_on);
    memset(g_seen, 0, sizeof g_seen);
    memset(g_note_ons, 0, sizeof g_note_ons);
}

static void scan(void)
{
    for (int p = 1; p <= 3; p++) {
        for (; g_seen[p] + 2 < fake_out_len[p]; g_seen[p] += 3) {
            const uint8_t *m = &fake_out[p][g_seen[p]];
            bool on = (m[0] & 0xF0) == 0x90 && m[2];
            g_on[p][m[1]] = on;
            if (on) g_note_ons[p][m[1]]++;
        }
    }
}

static void key(uint8_t note, bool down)
{
    const uint8_t m[] = {(uint8_t)(down ? 0x90 : 0x80), note, down ? 100 : 0};
    for (int k = 0; k < 3; k++) app_feed(&fake_app, 0, m[k]);
    for (int t = 0; t < 20; t++) { /* past the settle window */
        fake_now++;
        app_tick(&fake_app);
    }
    scan();
}

/* What `port` sounds now, ascending, as one number per note in `out`. */
static int sounding(int port, uint8_t *out)
{
    int n = 0;
    for (int i = 0; i < 128; i++)
        if (g_on[port][i]) out[n++] = (uint8_t)i;
    return n;
}

#define EXPECT_ON(port, ...)                                                        \
    do {                                                                            \
        const uint8_t _w[] = {__VA_ARGS__};                                         \
        uint8_t _o[128];                                                            \
        int _n = sounding(port, _o);                                                \
        g_test_checks++;                                                            \
        if (_n != (int)sizeof _w || memcmp(_o, _w, sizeof _w) != 0) {               \
            g_test_failures++;                                                      \
            fprintf(stderr, "  FAIL %s:%d: port %d sounds", __FILE__, __LINE__, port); \
            for (int _i = 0; _i < _n; _i++) fprintf(stderr, " %d", _o[_i]);         \
            fprintf(stderr, "\n");                                                  \
        }                                                                           \
    } while (0)

static void test_reach_climbs(void)
{
    setup_reach();
    key(C3, true);
    EXPECT_ON(1, C3, E3, G3);
    /* each reach key, with the root still held: count chord tones up to it */
    static const struct { uint8_t reach; uint8_t a, b, c; } k_steps[] = {
        {D3, E3, G3, C4}, {E3, E3, G3, C4},   /* +1 */
        {F3, G3, C4, 64}, {G3, G3, C4, 64},   /* +2 */
        {A3, C4, 64, 67}, {B3, C4, 64, 67}, {C4, C4, 64, 67}, /* +3: up an octave */
        {62, 64, 67, 72},                     /* D4: +4 */
    };
    for (unsigned i = 0; i < sizeof k_steps / sizeof k_steps[0]; i++) {
        key(k_steps[i].reach, true);
        EXPECT_ON(1, k_steps[i].a, k_steps[i].b, k_steps[i].c);
        key(k_steps[i].reach, false);
        EXPECT_ON(1, C3, E3, G3); /* reach key up: back to root position */
    }
}

static void test_reach_down(void)
{
    setup_reach();
    key(C3, true);
    key(47, true); /* B2: -1 */
    EXPECT_ON(1, 43, C3, E3);
    key(47, false);
    key(41, true); /* F2: past G, -2 */
    EXPECT_ON(1, 40, 43, C3);
}

static void test_reach_root_is_first_key(void)
{
    setup_reach();
    key(E3, true); /* iii: Em */
    EXPECT_ON(1, E3, G3, B3);
    key(C3, true); /* below: Em, -1 (not Cmaj7 from the lowest key) */
    EXPECT_ON(1, 47, E3, G3);
    key(E3, false); /* the root lets go: C takes over, alone */
    EXPECT_ON(1, C3, E3, G3);
}

static void test_reach_together_and_sevenths(void)
{
    setup_reach();
    uint8_t out[8];
    const uint8_t two[] = {C3, E3};
    CHECK_EQ(play(two, 2, out), 3); /* pressed together: the lowest is the root, E = +1 */
    CHECK(out[0] == E3 && out[1] == G3 && out[2] == C4);
    key(C3, true);
    key(E3, true);
    key(G3, true); /* 3 keys: Cmaj7, shifted by the highest (G: +2) */
    EXPECT_ON(1, G3, B3, C4, 64);
}

static void test_reach_parts_follow_their_way(void)
{
    setup_reach();
    key(C3, true);
    key(E3, true);
    EXPECT_ON(1, E3, G3, C4); /* Shift */
    EXPECT_ON(2, C3, E3, G3); /* Off   */
    EXPECT_ON(3, E3);         /* Bass: C/E */
    key(E3, false);
    key(G3, true);
    EXPECT_ON(3, 43);         /* C/G: G below */
    key(G3, false);
    EXPECT_ON(3, C3);
}

static void test_reach_keeps_common_tones_and_strands_nothing(void)
{
    setup_reach();
    key(C3, true);
    key(E3, true); /* C E G -> E G C: E and G keep sounding */
    CHECK_EQ(g_note_ons[1][E3], 1);
    CHECK_EQ(g_note_ons[1][G3], 1);
    key(62, true);
    key(41, true);
    key(C3, false);
    key(E3, false);
    key(62, false);
    key(41, false);
    uint8_t out[128];
    CHECK_EQ(sounding(1, out) + sounding(2, out) + sounding(3, out), 0);
}

static void test_reach_off_is_unchanged(void)
{
    setup_mode(CHORD_MODE_DIATONIC, 0, CHORD_SCALE_MAJOR); /* reach off by default */
    EXPECT_CHORD(K(C3, E3), C3, E3, G3, B3);              /* 2 keys: still Cmaj7 */
}

void run_detect_tests(void)
{
    printf("detect\n");
    RUN_TEST(test_fingered_recognises_chords);
    RUN_TEST(test_fingered_bass_decides);
    RUN_TEST(test_fingered_falls_back_to_casio);
    RUN_TEST(test_diatonic_c_major);
    RUN_TEST(test_diatonic_other_keys_and_scales);
    RUN_TEST(test_chord_memory);
    RUN_TEST(test_casio_unchanged);
    RUN_TEST(test_reach_climbs);
    RUN_TEST(test_reach_down);
    RUN_TEST(test_reach_root_is_first_key);
    RUN_TEST(test_reach_together_and_sevenths);
    RUN_TEST(test_reach_parts_follow_their_way);
    RUN_TEST(test_reach_keeps_common_tones_and_strands_nothing);
    RUN_TEST(test_reach_off_is_unchanged);
}
