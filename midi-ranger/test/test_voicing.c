/*
 * Voicing tests (M2): chord_voice() is pure, so check the plan's examples
 * exactly, then sweep every root x quality x voicing for invariants.
 */
#include <string.h>

#include "chord.h"
#include "test.h"

#define C2 36
#define C3 48
#define E1 28
#define E2 40

static chord_harmony_t harmony(uint8_t root, int quality)
{
    static const uint8_t q[4][4] = {{0, 4, 7, 0}, {0, 3, 7, 0}, {0, 4, 7, 10}, {0, 3, 7, 10}};
    chord_harmony_t h = {(uint8_t)(quality < 2 ? 3 : 4), root, {0}, 100, 0, 0};
    memcpy(h.intervals, q[quality], 4);
    return h;
}

static chord_part_t part(void)
{
    chord_part_t p;
    chord_default_part(&p);
    return p;
}

/* voice and compare with an expected list */
static int voices(const chord_harmony_t *h, const chord_part_t *p, const uint8_t *exp, uint8_t n)
{
    uint8_t out[CHORD_MAX_VOICES];
    uint8_t got = chord_voice(h, p, out);
    return got == n && memcmp(out, exp, n) == 0;
}

static void test_plan_examples_on_c_major(void)
{
    chord_harmony_t c = harmony(C3, 0);
    chord_part_t p = part();

    const uint8_t root_pos[] = {48, 52, 55}; /* C3 E3 G3 */
    CHECK(voices(&c, &p, root_pos, 3));

    p.inversion = 1;
    const uint8_t inv1[] = {52, 55, 60}; /* E3 G3 C4 */
    CHECK(voices(&c, &p, inv1, 3));

    p.inversion = 2;
    const uint8_t inv2[] = {55, 60, 64}; /* G3 C4 E4 */
    CHECK(voices(&c, &p, inv2, 3));

    p.inversion = 3; /* = root position again for a triad */
    CHECK(voices(&c, &p, root_pos, 3));

    /* Bass only, mono synth with range E1-E2: C3 -> C2 */
    p = part();
    p.tones = CHORD_TONE_ROOT;
    p.low = E1;
    p.high = E2;
    p.max_voices = 1;
    const uint8_t bass[] = {C2};
    CHECK(voices(&c, &p, bass, 1));

    /* Upper structure (no root), an octave up */
    p = part();
    p.tones = CHORD_TONES_ALL & (uint8_t)~CHORD_TONE_ROOT;
    p.octave = 1;
    const uint8_t upper[] = {64, 67}; /* E4 G4 */
    CHECK(voices(&c, &p, upper, 2));
}

static void test_seventh_chords(void)
{
    chord_harmony_t c7 = harmony(C3, 2); /* C E G Bb */
    chord_part_t p = part();
    const uint8_t full[] = {48, 52, 55, 58};
    CHECK(voices(&c7, &p, full, 4));

    p.inversion = 3; /* Bb in the bass... of the inverted stack: Bb3 C4 E4 G4 */
    const uint8_t inv3[] = {58, 60, 64, 67};
    CHECK(voices(&c7, &p, inv3, 4));

    /* Shell voicing: root, 3rd, 7th */
    p = part();
    p.tones = CHORD_TONE_ROOT | CHORD_TONE_THIRD | CHORD_TONE_SEVENTH;
    const uint8_t shell[] = {48, 52, 58};
    CHECK(voices(&c7, &p, shell, 3));

    /* The 7th of a triad doesn't exist: selecting only it is silence */
    chord_harmony_t c = harmony(C3, 0);
    p.tones = CHORD_TONE_SEVENTH;
    CHECK_EQ(chord_voice(&c, &p, (uint8_t[CHORD_MAX_VOICES]){0}), 0);
}

static void test_max_voices_keeps_lowest(void)
{
    chord_harmony_t cm7 = harmony(C3, 3);
    chord_part_t p = part();
    p.max_voices = 2;
    const uint8_t two[] = {48, 51};
    CHECK(voices(&cm7, &p, two, 2));
}

static void test_narrow_range_drops_what_cannot_fit(void)
{
    chord_harmony_t c = harmony(C3, 0);
    chord_part_t p = part();
    p.low = 60; /* C4 .. D4: only C fits */
    p.high = 62;
    const uint8_t only_c[] = {60};
    CHECK(voices(&c, &p, only_c, 1));
}

static void test_out_of_midi_range_is_dropped(void)
{
    chord_harmony_t c = harmony(125, 0);
    chord_part_t p = part();
    const uint8_t top[] = {125}; /* 129 and 132 don't exist */
    CHECK(voices(&c, &p, top, 1));
    c = harmony(5, 0);
    p.octave = -1;
    const uint8_t bottom[] = {0}; /* 5-12 and 9-12 don't exist, 12-12 = 0 does */
    CHECK(voices(&c, &p, bottom, 1));
}

/* Every root, quality and voicing: output is sorted, unique, inside the range
 * and MIDI, within max_voices, and only uses the selected chord tones. */
static void test_sweep_invariants(void)
{
    static const uint8_t tone_sets[] = {0x0F, 0x01, 0x0E, 0x0B, 0x0A, 0x05};
    static const uint8_t ranges[][2] = {{0, 127}, {28, 40}, {48, 72}, {60, 64}, {100, 127}};
    long bad = 0, voiced = 0;
    for (int root = 0; root < 128; root++) {
        for (int q = 0; q < 4; q++) {
            chord_harmony_t h = harmony((uint8_t)root, q);
            for (unsigned t = 0; t < sizeof tone_sets; t++) {
                for (int inv = 0; inv < 4; inv++) {
                    for (int oct = -4; oct <= 4; oct++) {
                        for (unsigned r = 0; r < sizeof ranges / sizeof ranges[0]; r++) {
                            for (int maxv = 1; maxv <= 4; maxv++) {
                                chord_part_t p = part();
                                p.tones = tone_sets[t];
                                p.inversion = (uint8_t)inv;
                                p.octave = (int8_t)oct;
                                p.low = ranges[r][0];
                                p.high = ranges[r][1];
                                p.max_voices = (uint8_t)maxv;
                                uint8_t out[CHORD_MAX_VOICES];
                                uint8_t n = chord_voice(&h, &p, out);
                                voiced += n;
                                if (n > maxv) bad++;
                                for (uint8_t i = 0; i < n; i++) {
                                    if (out[i] > 127 || out[i] < p.low || out[i] > p.high) bad++;
                                    if (i > 0 && out[i] <= out[i - 1]) bad++;
                                    /* pitch class must be one of the selected tones */
                                    int ok = 0;
                                    for (uint8_t k = 0; k < h.count; k++) {
                                        if (((p.tones >> k) & 1u) &&
                                            (out[i] % 12) == (root + h.intervals[k]) % 12) ok = 1;
                                    }
                                    if (!ok) bad++;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    CHECK_EQ(bad, 0);
    CHECK(voiced > 0);
}

/* Diatonic reach: the harmony's inversion shift, per part (inv_follow). */
static void test_inversion_shift(void)
{
    chord_harmony_t c = harmony(C3, 0); /* C3 E3 G3 */
    chord_part_t p = part();
    const uint8_t up1[] = {52, 55, 60}, up3[] = {60, 64, 67}, down1[] = {43, 48, 52},
                  down2[] = {40, 43, 48}, both[] = {55, 60, 64}, plain[] = {48, 52, 55};
    c.inversion = 1;
    CHECK(voices(&c, &p, up1, 3));   /* E G C */
    c.inversion = 3;
    CHECK(voices(&c, &p, up3, 3));   /* root position, an octave up */
    c.inversion = -1;
    CHECK(voices(&c, &p, down1, 3)); /* G below */
    c.inversion = -2;
    CHECK(voices(&c, &p, down2, 3)); /* E G C, an octave down */
    c.inversion = 1;
    p.inversion = 1;                 /* adds to the part's own inversion */
    CHECK(voices(&c, &p, both, 3));
    p.inversion = 0;
    p.inv_follow = CHORD_INV_OFF;
    CHECK(voices(&c, &p, plain, 3));
}

static void test_inversion_bass(void)
{
    chord_harmony_t c = harmony(C3, 0);
    chord_part_t bass = part();
    bass.tones = CHORD_TONE_ROOT;
    bass.inv_follow = CHORD_INV_BASS;
    const uint8_t root[] = {48}, e3[] = {52}, g2[] = {43};
    CHECK(voices(&c, &bass, root, 1)); /* no shift: plays the root */
    c.inversion = 1;
    CHECK(voices(&c, &bass, e3, 1));   /* C/E: E, the nearest (up a 3rd) */
    c.inversion = 2;
    CHECK(voices(&c, &bass, g2, 1));   /* C/G: G, the nearest (down a 4th) */
    c.inversion = 3;
    CHECK(voices(&c, &bass, root, 1)); /* a whole cycle: back to the root */
    c.inversion = -1;
    CHECK(voices(&c, &bass, g2, 1));

    chord_part_t full = part();
    full.inv_follow = CHORD_INV_BASS;
    c.inversion = 1;
    const uint8_t slash[] = {40, 48, 52, 55}; /* E2 under C E G */
    CHECK(voices(&c, &full, slash, 4));
    chord_harmony_t c7 = harmony(C3, 2); /* C E G Bb: full, so the top voice gives way */
    c7.inversion = 1;
    const uint8_t slash7[] = {40, 48, 52, 55};
    CHECK(voices(&c7, &full, slash7, 4));
}

/* Shifts in both directions, every follow mode: still sorted, unique, in range,
 * and only chord tones. */
static void test_shift_sweep(void)
{
    static const uint8_t ranges[][2] = {{0, 127}, {28, 40}, {60, 72}};
    long bad = 0, voiced = 0;
    for (int root = 0; root < 128; root++) {
        for (int q = 0; q < 4; q++) {
            chord_harmony_t h = harmony((uint8_t)root, q);
            for (int sh = -9; sh <= 9; sh++) {
                h.inversion = (int8_t)sh;
                for (int f = 0; f < CHORD_NUM_INV_FOLLOWS; f++) {
                    for (int tones = 1; tones < 16; tones++) {
                        for (unsigned r = 0; r < 3; r++) {
                            chord_part_t p = part();
                            p.tones = (uint8_t)tones;
                            p.inv_follow = (uint8_t)f;
                            p.inversion = (uint8_t)(tones % 4);
                            p.low = ranges[r][0];
                            p.high = ranges[r][1];
                            uint8_t out[CHORD_MAX_VOICES];
                            uint8_t n = chord_voice(&h, &p, out);
                            voiced += n;
                            for (uint8_t i = 0; i < n; i++) {
                                if (out[i] > 127 || out[i] < p.low || out[i] > p.high) bad++;
                                if (i > 0 && out[i] <= out[i - 1]) bad++;
                                int ok = 0;
                                for (uint8_t k = 0; k < h.count; k++) {
                                    if ((out[i] % 12) == (root + h.intervals[k]) % 12) ok = 1;
                                }
                                if (!ok) bad++;
                            }
                        }
                    }
                }
            }
        }
    }
    CHECK_EQ(bad, 0);
    CHECK(voiced > 0);
}

/* Chord colors: the part rebuilds the harmony on its root, keeping its third and 7th. */
static void test_colors(void)
{
    chord_harmony_t cmaj = harmony(C3, 0), cmin = harmony(C3, 1), c7 = harmony(C3, 2), cm7 = harmony(C3, 3);
    chord_part_t p = part();

    p.color = CHORD_COLOR_SIXTH;
    const uint8_t c6[] = {48, 52, 55, 57}, cm6[] = {48, 51, 55, 57};
    CHECK(voices(&cmaj, &p, c6, 4));
    CHECK(voices(&cmin, &p, cm6, 4));

    p.color = CHORD_COLOR_SUS2;
    const uint8_t sus2[] = {48, 50, 55};
    CHECK(voices(&cmin, &p, sus2, 3));
    p.color = CHORD_COLOR_SUS4;
    const uint8_t sus4[] = {48, 53, 55};
    CHECK(voices(&cmaj, &p, sus4, 3));
    p.color = CHORD_COLOR_7SUS4;
    const uint8_t sus47[] = {48, 53, 55, 58};
    CHECK(voices(&cmaj, &p, sus47, 4));

    p.color = CHORD_COLOR_SEVENTH; /* maj -> maj7, min -> m7, a dominant 7th stays one */
    const uint8_t cmaj7[] = {48, 52, 55, 59}, cm7v[] = {48, 51, 55, 58}, c7v[] = {48, 52, 55, 58};
    CHECK(voices(&cmaj, &p, cmaj7, 4));
    CHECK(voices(&cmin, &p, cm7v, 4));
    CHECK(voices(&c7, &p, c7v, 4));

    p.color = CHORD_COLOR_NINTH; /* rootless 3 5 7 9 */
    const uint8_t c9[] = {52, 55, 58, 62}, cm9[] = {51, 55, 58, 62};
    CHECK(voices(&c7, &p, c9, 4));
    CHECK(voices(&cm7, &p, cm9, 4));

    p.color = CHORD_COLOR_SIX_NINE;
    const uint8_t c69[] = {48, 52, 57, 62};
    CHECK(voices(&cmaj, &p, c69, 4));
    p.color = CHORD_COLOR_ALTERED;
    const uint8_t calt[] = {52, 58, 63, 68};
    CHECK(voices(&cmin, &p, calt, 4));
    p.color = CHORD_COLOR_QUARTAL;
    const uint8_t q[] = {48, 53, 58, 63};
    CHECK(voices(&cmaj, &p, q, 4));

    /* a minor 6th chord in is a 6th, not a dim 7th */
    chord_harmony_t m6 = {4, C3, {0, 3, 7, 9}, 100, 0, 0};
    p.color = CHORD_COLOR_SEVENTH;
    CHECK(voices(&m6, &p, cm7v, 4));

    /* the part's tones, inversion and voices apply to the colored chord */
    p.color = CHORD_COLOR_SIXTH;
    p.tones = CHORD_TONE_ROOT | CHORD_TONE_SEVENTH; /* positions 0 and 3: R 6 */
    const uint8_t r6[] = {48, 57};
    CHECK(voices(&cmaj, &p, r6, 2));
    p.tones = CHORD_TONES_ALL;
    p.inversion = 1;
    const uint8_t c6inv[] = {52, 55, 57, 60};
    CHECK(voices(&cmaj, &p, c6inv, 4));

    /* silence stays silence; every color voices inside 0-127 on any root */
    chord_harmony_t none = {0, C3, {0}, 100, 0, 0};
    p = part();
    for (uint8_t col = 0; col < CHORD_NUM_COLORS; col++) {
        p.color = col;
        uint8_t out[CHORD_MAX_VOICES];
        CHECK_EQ(chord_voice(&none, &p, out), 0);
        for (int r = 0; r < 128; r++) {
            for (int qq = 0; qq < 4; qq++) {
                chord_harmony_t h = harmony((uint8_t)r, qq);
                uint8_t n = chord_voice(&h, &p, out);
                CHECK(n <= CHORD_MAX_VOICES);
                for (uint8_t k = 1; k < n; k++) CHECK(out[k] > out[k - 1]);
            }
        }
    }
}

void run_voicing_tests(void)
{
    printf("voicing\n");
    RUN_TEST(test_plan_examples_on_c_major);
    RUN_TEST(test_seventh_chords);
    RUN_TEST(test_max_voices_keeps_lowest);
    RUN_TEST(test_narrow_range_drops_what_cannot_fit);
    RUN_TEST(test_out_of_midi_range_is_dropped);
    RUN_TEST(test_sweep_invariants);
    RUN_TEST(test_inversion_shift);
    RUN_TEST(test_inversion_bass);
    RUN_TEST(test_shift_sweep);
    RUN_TEST(test_colors);
}
