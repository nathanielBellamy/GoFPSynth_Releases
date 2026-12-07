/*
 * Plugin adapter tests (src/platform/plugin): block processing, sample
 * offsets, ports -> channels, panic. No plugin SDK involved.
 */
#include <string.h>

#include "mr_plugin.h"
#include "params.h"
#include "test.h"

#define MAX_EV 512

/* An output event with its absolute sample position. */
typedef struct {
    uint64_t at;
    uint8_t data[3];
} abs_event_t;

typedef struct {
    abs_event_t ev[MAX_EV];
    uint8_t port[MAX_EV]; /* which output each captured event came out of (0 = Out 1) */
    int n;
    int order_errors; /* offsets out of range or decreasing within a block */
} capture_t;

static mr_plugin_t s_p; /* big-ish: keep off the stack */

/* Run `total` samples through `p` in blocks of `block`, feeding input events
 * at absolute sample positions. */
static void run(mr_plugin_t *p, const abs_event_t *in, int n_in, uint64_t from, uint64_t total,
                uint32_t block, capture_t *cap)
{
    mr_plugin_event_t ib[16], ob[64];
    int next_in = 0;
    for (uint64_t t = from; t < from + total; t += block) {
        uint32_t n = block;
        if (t + n > from + total) {
            n = (uint32_t)(from + total - t);
        }
        uint32_t k = 0;
        while (next_in < n_in && in[next_in].at < t + n && k < 16) {
            ib[k].offset = (uint32_t)(in[next_in].at - t);
            ib[k].len = 3;
            memcpy(ib[k].data, in[next_in].data, 3);
            k++;
            next_in++;
        }
        uint32_t got = mr_plugin_process(p, ib, k, n, ob, 64);
        uint32_t prev = 0;
        for (uint32_t i = 0; i < got && cap->n < MAX_EV; i++) {
            if (ob[i].offset >= n || ob[i].offset < prev) {
                cap->order_errors++;
            }
            prev = ob[i].offset;
            cap->ev[cap->n].at = t + ob[i].offset;
            memcpy(cap->ev[cap->n].data, ob[i].data, 3);
            cap->port[cap->n] = ob[i].port;
            cap->n++;
        }
    }
}

static int count_status(const capture_t *c, uint8_t status)
{
    int n = 0;
    for (int i = 0; i < c->n; i++) n += c->ev[i].data[0] == status;
    return n;
}

static const abs_event_t *find(const capture_t *c, uint8_t status, uint8_t note)
{
    for (int i = 0; i < c->n; i++) {
        if (c->ev[i].data[0] == status && c->ev[i].data[1] == note) return &c->ev[i];
    }
    return NULL;
}

/* Chords off: MIDI thru, unchanged, to every output (plan/04: no per-out channels any more). */
static void test_passthrough_to_every_output(void)
{
    static capture_t cap;
    memset(&cap, 0, sizeof cap);
    mr_plugin_init(&s_p, 48000);
    mr_plugin_set_chords(&s_p, false);

    const abs_event_t in[] = {{100, {0x94, 60, 99}}, {300, {0x84, 60, 0}}}; /* channel 5 in */
    run(&s_p, in, 2, 0, 512, 512, &cap);

    CHECK_EQ(cap.n, 2 * MR_PLUGIN_OUTS);
    int on_ports = 0;
    for (int i = 0; i < cap.n; i++) {
        if (cap.ev[i].data[0] == 0x94) {
            CHECK(cap.ev[i].at == 100 && cap.ev[i].data[1] == 60 && cap.ev[i].data[2] == 99);
            on_ports |= 1 << cap.port[i];
        } else {
            CHECK(cap.ev[i].data[0] == 0x84 && cap.ev[i].at == 300);
        }
    }
    CHECK_EQ(on_ports, 0xFF);
    CHECK_EQ(cap.order_errors, 0);
    CHECK_EQ(mr_plugin_sounding_count(&s_p), 0);
}

/* 8 MIDI outputs (plan/04): Part 8 plays Out 8 channel 8, part 1 is doubled on Out 3. */
static void test_eight_outs(void)
{
    static capture_t cap;
    memset(&cap, 0, sizeof cap);
    mr_plugin_init(&s_p, 48000);
    CHECK_EQ(MR_PLUGIN_OUTS, 8);
    chord_part_t bass = *mr_plugin_part(&s_p, 7);
    bass.tones = CHORD_TONE_ROOT;
    bass.octave = -1;
    mr_plugin_set_part(&s_p, 7, &bass);
    const app_dest_t d[] = {{0, 1, 0, 0}, {0, 3, 4, 1}, {7, 8, 7, 0}};
    mr_plugin_set_dests(&s_p, d, 3);

    const abs_event_t in[] = {{100, {0x90, 60, 99}}, {4000, {0x80, 60, 0}}};
    run(&s_p, in, 2, 0, 8192, 256, &cap);
    const abs_event_t *a = find(&cap, 0x90, 64), *b = find(&cap, 0x94, 76), *c = find(&cap, 0x97, 48);
    CHECK(a && cap.port[a - cap.ev] == 0); /* part 1: Out 1 ch 1 */
    CHECK(b && cap.port[b - cap.ev] == 2); /* doubled: Out 3 ch 5, an octave up */
    CHECK(c && cap.port[c - cap.ev] == 7); /* part 8: Out 8 ch 8, the root an octave down */
    CHECK(find(&cap, 0x97, 64) == NULL); /* ...and only the root */
    CHECK(find(&cap, 0x91, 64) == NULL); /* part 2 has no destination now */
    CHECK(find(&cap, 0x87, 48) != NULL);
    CHECK_EQ(mr_plugin_sounding_count(&s_p), 0);
    CHECK_EQ(cap.order_errors, 0);
    uint8_t n = 0;
    CHECK(mr_plugin_dests(&s_p, &n)[2].port == 8 && n == 3);
}

/* The chord must come out at the same sample whatever the host's block size. */
static void test_settle_window_independent_of_block_size(void)
{
    static capture_t cap;
    const uint32_t blocks[] = {1, 32, 64, 500, 512, 4096};
    const abs_event_t in[] = {{1000, {0x90, 48, 100}}}; /* C3, at 20.83 ms */
    uint64_t first_at = 0;

    for (unsigned b = 0; b < sizeof blocks / sizeof blocks[0]; b++) {
        memset(&cap, 0, sizeof cap);
        mr_plugin_init(&s_p, 48000);
        run(&s_p, in, 1, 0, 48000 / 10, blocks[b], &cap); /* 100 ms */

        /* C major on ch 1 and ch 2: 6 note-ons, no offs (key still held). */
        CHECK_EQ(count_status(&cap, 0x90), 3);
        CHECK_EQ(count_status(&cap, 0x91), 3);
        CHECK_EQ(cap.order_errors, 0);
        const abs_event_t *c = find(&cap, 0x90, 48);
        CHECK(c != NULL);
        if (!c) continue;
        if (b == 0) {
            first_at = c->at;
            /* Exactly 15 ms (720 samples) after the key, not rounded to a ms (R2). */
            CHECK_EQ(first_at, 1000u + 720u);
        } else {
            CHECK_EQ(c->at, first_at);
        }
        CHECK(find(&cap, 0x90, 52) && find(&cap, 0x90, 55) && find(&cap, 0x91, 55));
    }
}

static void test_sample_rates(void)
{
    static capture_t cap;
    const uint32_t rates[] = {44100, 48000, 88200, 96000};
    for (unsigned r = 0; r < sizeof rates / sizeof rates[0]; r++) {
        memset(&cap, 0, sizeof cap);
        mr_plugin_init(&s_p, rates[r]);
        const abs_event_t in[] = {{0, {0x90, 60, 100}}};
        run(&s_p, in, 1, 0, rates[r] / 10, 256, &cap);
        const abs_event_t *c = find(&cap, 0x90, 60);
        CHECK(c != NULL);
        if (!c) continue;
        /* The first sample at or after exactly 15 ms */
        CHECK(c->at * 1000 >= 15ull * rates[r] && (c->at - 1) * 1000 < 15ull * rates[r]);
    }
}

static void test_panic_turns_everything_off(void)
{
    static capture_t cap;
    memset(&cap, 0, sizeof cap);
    mr_plugin_init(&s_p, 48000);
    const abs_event_t in[] = {{0, {0x90, 48, 100}}};
    run(&s_p, in, 1, 0, 4800, 256, &cap);
    CHECK_EQ(mr_plugin_sounding_count(&s_p), 6); /* C E G on two channels */

    mr_plugin_panic(&s_p);
    memset(&cap, 0, sizeof cap);
    run(&s_p, NULL, 0, 4800, 256, 256, &cap);
    CHECK_EQ(cap.n, 6);
    CHECK_EQ(count_status(&cap, 0x80), 3);
    CHECK_EQ(count_status(&cap, 0x81), 3);
    for (int i = 0; i < cap.n; i++) CHECK_EQ(cap.ev[i].at, 4800); /* offset 0 */
    CHECK_EQ(mr_plugin_sounding_count(&s_p), 0);

    /* The key is still physically down, but the engine forgot it: releasing
     * it must not produce anything stray. */
    memset(&cap, 0, sizeof cap);
    const abs_event_t rel[] = {{5100, {0x80, 48, 0}}};
    run(&s_p, rel, 1, 5056, 2400, 256, &cap);
    CHECK_EQ(cap.n, 0);
}

static void test_panic_survives_a_full_host_buffer(void)
{
    mr_plugin_init(&s_p, 48000);
    mr_plugin_set_chords(&s_p, false); /* MIDI thru: to all 8 outputs */
    mr_plugin_event_t in[3], out[64];
    for (int i = 0; i < 3; i++) {
        in[i].offset = 0;
        in[i].len = 3;
        in[i].data[0] = 0x90;
        in[i].data[1] = (uint8_t)(60 + i);
        in[i].data[2] = 100;
    }
    CHECK_EQ(mr_plugin_process(&s_p, in, 3, 64, out, 64), 24); /* 3 notes x 8 outs */

    mr_plugin_panic(&s_p);
    CHECK_EQ(mr_plugin_process(&s_p, NULL, 0, 64, out, 5), 5); /* host only takes 5 */
    CHECK_EQ(mr_plugin_sounding_count(&s_p), 19);
    CHECK_EQ(mr_plugin_process(&s_p, NULL, 0, 64, out, 64), 19); /* the rest next block */
    CHECK_EQ(mr_plugin_sounding_count(&s_p), 0);
    CHECK_EQ(mr_plugin_process(&s_p, NULL, 0, 64, out, 64), 0);
}

static void test_changing_dests_releases_old_notes(void)
{
    static capture_t cap;
    memset(&cap, 0, sizeof cap);
    mr_plugin_init(&s_p, 48000);
    const abs_event_t in[] = {{0, {0x90, 60, 100}}};
    run(&s_p, in, 1, 0, 2048, 64, &cap);
    CHECK(find(&cap, 0x91, 64) != NULL); /* part 2: Out 1 ch 2 */

    const app_dest_t d[] = {{0, 1, 0, 0}, {1, 2, 9, 0}}; /* part 2 -> Out 2 ch 10 */
    mr_plugin_set_dests(&s_p, d, 2);
    memset(&cap, 0, sizeof cap);
    const abs_event_t again[] = {{2100, {0x80, 60, 0}}, {2200, {0x90, 62, 100}}};
    run(&s_p, again, 2, 2048, 4096, 64, &cap);
    CHECK(find(&cap, 0x81, 64) != NULL); /* old note off where it played */
    const abs_event_t *n = find(&cap, 0x99, 66);
    CHECK(n && cap.port[n - cap.ev] == 1); /* D major's F#: Out 2 ch 10 */
    CHECK(find(&cap, 0x91, 66) == NULL);
    CHECK_EQ(cap.order_errors, 0);

    /* Setting the same destinations again is not a change. */
    mr_plugin_set_dests(&s_p, d, 2);
    CHECK(!s_p.dests_dirty);
}

static void test_two_plugins_are_independent(void)
{
    static mr_plugin_t a, b;
    static capture_t ca, cb;
    memset(&ca, 0, sizeof ca);
    memset(&cb, 0, sizeof cb);
    mr_plugin_init(&a, 48000);
    mr_plugin_init(&b, 44100);
    mr_plugin_set_chords(&b, false);
    const abs_event_t in[] = {{0, {0x90, 48, 100}}};
    run(&a, in, 1, 0, 4800, 128, &ca);
    run(&b, NULL, 0, 0, 4410, 128, &cb);
    CHECK_EQ(ca.n, 6);
    CHECK_EQ(cb.n, 0);
    CHECK_EQ(mr_plugin_sounding_count(&b), 0);
}

static void test_zero_sample_block_accepts_events(void)
{
    mr_plugin_init(&s_p, 48000);
    mr_plugin_set_chords(&s_p, false);
    mr_plugin_event_t in = {0, 3, {0x90, 60, 100}, 0}, out[8];
    CHECK_EQ(mr_plugin_process(&s_p, &in, 1, 0, out, 8), MR_PLUGIN_OUTS); /* thru: every output */
    CHECK_EQ(out[0].offset, 0);
}

static void test_parts_per_out(void)
{
    static capture_t cap;
    memset(&cap, 0, sizeof cap);
    mr_plugin_init(&s_p, 48000);
    chord_part_t bass = *mr_plugin_part(&s_p, 0), upper = *mr_plugin_part(&s_p, 1);
    bass.tones = CHORD_TONE_ROOT;
    bass.octave = -1;
    upper.tones = CHORD_TONE_THIRD | CHORD_TONE_FIFTH;
    upper.inversion = 1; /* G3 E4 */
    mr_plugin_set_part(&s_p, 0, &bass);
    mr_plugin_set_part(&s_p, 1, &upper);

    const abs_event_t in[] = {{0, {0x90, 48, 100}}};
    run(&s_p, in, 1, 0, 4800, 256, &cap);
    CHECK_EQ(cap.n, 3);
    CHECK(find(&cap, 0x90, 36) != NULL); /* out 1, ch 1: C2 */
    CHECK(find(&cap, 0x91, 55) != NULL); /* out 2, ch 2: G3 */
    CHECK(find(&cap, 0x91, 64) != NULL); /* out 2, ch 2: E4 */

    /* Change out 2 to the full chord while it's held: lands at the next block's start. */
    chord_part_t full;
    chord_default_part(&full);
    mr_plugin_set_part(&s_p, 1, &full);
    memset(&cap, 0, sizeof cap);
    run(&s_p, NULL, 0, 4800, 256, 256, &cap);
    CHECK(find(&cap, 0x81, 64) && find(&cap, 0x81, 64)->at == 4800); /* E4 off */
    CHECK(find(&cap, 0x91, 48) && find(&cap, 0x91, 52));             /* C3, E3 on */
    CHECK(find(&cap, 0x91, 55) == NULL);                             /* G3 kept */
    CHECK_EQ(mr_plugin_sounding_count(&s_p), 4);                     /* C2 + C3 E3 G3 */

    /* Setting the same part again is not a change. */
    mr_plugin_set_part(&s_p, 1, &full);
    CHECK_EQ(s_p.parts_dirty, 0);

    memset(&cap, 0, sizeof cap);
    const abs_event_t rel[] = {{5100, {0x80, 48, 0}}};
    run(&s_p, rel, 1, 5056, 256, 256, &cap);
    CHECK_EQ(mr_plugin_sounding_count(&s_p), 0);
}

/* The part mixer through the plug-in's parameters (Reaper automation): mute part 2 while its
 * chord holds, its notes stop at the next block; a new chord plays part 1 only; unmuted, the
 * held chord comes back. */
static void test_mixer_params(void)
{
    static capture_t cap;
    memset(&cap, 0, sizeof cap);
    mr_plugin_init(&s_p, 48000);
    const uint16_t mute2 = (uint16_t)(param_by_key("part.mute")->id + 1);
    const uint16_t gain1 = (uint16_t)(param_by_key("part.gain")->id + 0);
    mr_plugin_set_param(&s_p, gain1, 10); /* part 1: 50 % */
    const abs_event_t in[] = {{0, {0x90, 48, 100}}};
    run(&s_p, in, 1, 0, 4800, 256, &cap);
    CHECK(find(&cap, 0x90, 48) && find(&cap, 0x90, 48)->data[2] == 50);
    CHECK(find(&cap, 0x91, 52) && find(&cap, 0x91, 52)->data[2] == 100);
    mr_plugin_set_param(&s_p, mute2, 1);
    memset(&cap, 0, sizeof cap);
    run(&s_p, NULL, 0, 4800, 256, 256, &cap);
    CHECK(find(&cap, 0x81, 48) && find(&cap, 0x81, 52) && find(&cap, 0x81, 55));
    CHECK(find(&cap, 0x80, 48) == NULL); /* part 1 plays on */
    mr_plugin_set_param(&s_p, mute2, 0);
    memset(&cap, 0, sizeof cap);
    run(&s_p, NULL, 0, 5056, 256, 256, &cap);
    CHECK(find(&cap, 0x91, 48) && find(&cap, 0x91, 52) && find(&cap, 0x91, 55));
    memset(&cap, 0, sizeof cap);
    const abs_event_t rel[] = {{5400, {0x80, 48, 0}}};
    run(&s_p, rel, 1, 5312, 4800, 256, &cap);
    CHECK_EQ(count_status(&cap, 0x80), 3);
    CHECK_EQ(count_status(&cap, 0x81), 3);
    CHECK_EQ(cap.order_errors, 0);
}

static void test_follows_host_transport(void)
{
    mr_plugin_init(&s_p, 48000);
    mr_plugin_event_t out[8];

    /* Host playing at 90 BPM, at bar 3 (beat 8 = 8 quarters in). */
    mr_plugin_set_transport(&s_p, 666667, true, 8 * TRANSPORT_PPQ, 0, true);
    mr_plugin_process(&s_p, NULL, 0, 480, out, 8); /* 10 ms */
    const transport_t *t = app_transport(&s_p.app);
    CHECK(t->playing);
    CHECK_EQ(t->us_per_quarter, 666667);
    /* locked at block start, then advanced 10 ms at 90 BPM = 14.4 ticks */
    CHECK_EQ(transport_ticks(t, s_p.now_us), 8 * TRANSPORT_PPQ + 14);

    /* Host stops: we keep running at tempo from where we were. */
    uint32_t before = transport_ticks(t, s_p.now_us);
    mr_plugin_set_transport(&s_p, 666667, true, 8 * TRANSPORT_PPQ, 0, false);
    mr_plugin_process(&s_p, NULL, 0, 48000, out, 8); /* 1 s */
    CHECK(!t->playing);
    CHECK_EQ(transport_ticks(t, s_p.now_us) - before, 1440); /* 1 s at 90 BPM */
}

/* ---- nudge (part.nudge): a part's notes go out later, ons and offs alike ---- */

static void set_nudge(uint8_t part, uint8_t ms)
{
    mr_plugin_set_param(&s_p, (uint16_t)(param_by_key("part.nudge")->id + part), ms); /* index = ms */
}

static int index_of(const capture_t *c, uint8_t status, uint8_t note)
{
    for (int i = 0; i < c->n; i++)
        if (c->ev[i].data[0] == status && c->ev[i].data[1] == note) return i;
    return -1;
}

/* Live: part 2 nudged 10 ms plays its chord 480 samples after part 1's, and lets go 480 later. */
static void test_nudge_live_flam(void)
{
    static capture_t cap;
    memset(&cap, 0, sizeof cap);
    mr_plugin_init(&s_p, 48000);
    set_nudge(1, 10);
    const abs_event_t in[] = {{1000, {0x90, 48, 100}}, {6000, {0x80, 48, 0}}};
    run(&s_p, in, 2, 0, 9600, 256, &cap);
    CHECK_EQ(cap.order_errors, 0);
    const uint8_t notes[3] = {48, 52, 55};
    for (int k = 0; k < 3; k++) {
        const abs_event_t *on1 = find(&cap, 0x90, notes[k]), *on2 = find(&cap, 0x91, notes[k]);
        const abs_event_t *off1 = find(&cap, 0x80, notes[k]), *off2 = find(&cap, 0x81, notes[k]);
        CHECK(on1 && on2 && off1 && off2);
        if (!on1 || !on2 || !off1 || !off2) return;
        CHECK_EQ(on1->at, 1000u + 720u); /* the settle window */
        CHECK_EQ(on2->at, on1->at + 480u);
        CHECK_EQ(off2->at, off1->at + 480u);
    }
    CHECK_EQ(mr_plugin_sounding_count(&s_p), 0);
}

/* Arps: two identical arps, part 2 nudged 20 ms: every note (and its end) 960 samples later. */
static void test_nudge_arp_flam(void)
{
    static capture_t cap;
    memset(&cap, 0, sizeof cap);
    mr_plugin_init(&s_p, 48000);
    for (uint8_t p = 0; p < 2; p++) {
        chord_part_t a = *mr_plugin_part(&s_p, p);
        a.rhythm = CHORD_RHYTHM_UP;
        mr_plugin_set_part(&s_p, p, &a);
    }
    set_nudge(1, 20);
    const abs_event_t in[] = {{0, {0x90, 48, 100}}};
    run(&s_p, in, 1, 0, 48000, 64, &cap);
    CHECK_EQ(cap.order_errors, 0);
    abs_event_t on[2][64], off[2][64];
    int non[2] = {0, 0}, noff[2] = {0, 0};
    for (int i = 0; i < cap.n; i++) {
        int ch = cap.ev[i].data[0] & 0x0F, type = cap.ev[i].data[0] & 0xF0;
        if (ch > 1) continue;
        if (type == 0x90 && non[ch] < 64) on[ch][non[ch]++] = cap.ev[i];
        if (type == 0x80 && noff[ch] < 64) off[ch][noff[ch]++] = cap.ev[i];
    }
    CHECK(non[0] >= 4);
    CHECK(non[1] == non[0] || non[1] == non[0] - 1); /* the last may still be on its way */
    for (int k = 0; k < non[1] && k < non[0]; k++) {
        CHECK_EQ(on[1][k].data[1], on[0][k].data[1]);
        CHECK_EQ(on[1][k].at, on[0][k].at + 960u);
    }
    for (int k = 0; k < noff[1] && k < noff[0]; k++) CHECK_EQ(off[1][k].at, off[0][k].at + 960u);
}

/* Nudge changed while notes wait: the part's order holds (no note-off before its note-on). */
static void test_nudge_change_keeps_order(void)
{
    static capture_t cap;
    memset(&cap, 0, sizeof cap);
    mr_plugin_init(&s_p, 48000);
    set_nudge(1, 50);
    const abs_event_t in[] = {{1000, {0x90, 48, 100}}};
    run(&s_p, in, 1, 0, 2048, 256, &cap); /* part 2's chord is queued for 1720 + 2400 */
    CHECK(find(&cap, 0x91, 48) == NULL);
    set_nudge(1, 0);
    const abs_event_t rel[] = {{2100, {0x80, 48, 0}}};
    run(&s_p, rel, 1, 2048, 4800, 256, &cap);
    const uint8_t notes[3] = {48, 52, 55};
    for (int k = 0; k < 3; k++) {
        int on = index_of(&cap, 0x91, notes[k]), off = index_of(&cap, 0x81, notes[k]);
        CHECK(on >= 0 && off > on);
        if (on >= 0) CHECK_EQ(cap.ev[on].at, 1720u + 2400u);
    }
    CHECK_EQ(mr_plugin_sounding_count(&s_p), 0);
}

/* All notes off flushes what's queued (ons, then offs: nothing hangs); a plug-in panic drops it
 * (it never sounded). */
static void test_nudge_panic(void)
{
    static capture_t cap;
    memset(&cap, 0, sizeof cap);
    mr_plugin_init(&s_p, 48000);
    set_nudge(1, 50);
    const abs_event_t in[] = {{1000, {0x90, 48, 100}}, {2100, {0xB0, 123, 0}}};
    run(&s_p, in, 2, 0, 9600, 256, &cap);
    CHECK_EQ(count_status(&cap, 0x91), 3);
    CHECK_EQ(count_status(&cap, 0x81), 3);
    for (int i = 0; i < cap.n; i++)
        if ((cap.ev[i].data[0] & 0x0F) == 1) CHECK_EQ(cap.ev[i].at, 2100u);
    CHECK(index_of(&cap, 0x91, 55) < index_of(&cap, 0x81, 48));
    CHECK_EQ(mr_plugin_sounding_count(&s_p), 0);

    memset(&cap, 0, sizeof cap);
    mr_plugin_init(&s_p, 48000);
    set_nudge(1, 50);
    run(&s_p, in, 1, 0, 2048, 256, &cap);
    mr_plugin_panic(&s_p);
    memset(&cap, 0, sizeof cap);
    run(&s_p, NULL, 0, 2048, 9600, 256, &cap);
    CHECK_EQ(count_status(&cap, 0x91), 0);
    CHECK_EQ(mr_plugin_sounding_count(&s_p), 0);
}

void run_plugin_tests(void)
{
    printf("plugin\n");
    RUN_TEST(test_passthrough_to_every_output);
    RUN_TEST(test_eight_outs);
    RUN_TEST(test_settle_window_independent_of_block_size);
    RUN_TEST(test_sample_rates);
    RUN_TEST(test_panic_turns_everything_off);
    RUN_TEST(test_panic_survives_a_full_host_buffer);
    RUN_TEST(test_changing_dests_releases_old_notes);
    RUN_TEST(test_two_plugins_are_independent);
    RUN_TEST(test_zero_sample_block_accepts_events);
    RUN_TEST(test_parts_per_out);
    RUN_TEST(test_follows_host_transport);
    RUN_TEST(test_mixer_params);
    RUN_TEST(test_nudge_live_flam);
    RUN_TEST(test_nudge_arp_flam);
    RUN_TEST(test_nudge_change_keeps_order);
    RUN_TEST(test_nudge_panic);
}
