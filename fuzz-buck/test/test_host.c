/* test_host.c - gf_host: the keys -> enabled parts (layer / channels), sample accuracy, midi-ranger
 * as the arpeggiator of some parts while the others play the keys. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "fb_test_util.h"
#include "gf_host.h"
#include "params.h"
#include "test.h"

static gf_host_t H; /* big (event buffers): static */
static float L[48000], R[48000];

static void *host_new(void)
{
    void *st = aligned_alloc(16, (fb_engine.state_size + 15u) & ~(size_t)15u);
    gf_host_init(&H, &fb_engine, st, FBT_RATE);
    fbt_dry(st);
    return st;
}

static mr_plugin_event_t ev(uint32_t at, uint8_t s, uint8_t d1, uint8_t d2)
{
    mr_plugin_event_t e = {at, 3, {s, d1, d2}, 0};
    return e;
}

static uint16_t host_id(const char *key, int inst)
{
    return gf_param_edit_id(gf_param_by_key(&gf_host_params, key), (uint8_t)inst);
}

static gf_engine_status_t status(void *st)
{
    gf_engine_status_t s;
    fb_engine.status(st, &s);
    return s;
}

static void enable(void *st, int part, bool on) { fbt_set(st, "part.on", part, on ? 1.f : 0.f); }

static void test_channels(void)
{
    void *st = host_new();
    enable(st, 3, true);
    gf_host_set_param(&H, host_id("input.mode", 0), GF_INPUT_CHANNELS);
    mr_plugin_event_t in[] = {ev(0, 0x91, 60, 100)}; /* channel 2 -> Part 2 */
    gf_host_process(&H, in, 1, L, R, 256);
    gf_engine_status_t s = status(st);
    CHECK_EQ(s.part_voices[1], 2);
    CHECK_EQ(s.chains_used, 2);
    /* Part 4 listens on channel 2 too: both play (a layer) */
    gf_host_set_param(&H, host_id("part.channel", 3), 1);
    mr_plugin_event_t in2[] = {ev(0, 0x91, 64, 100)};
    gf_host_process(&H, in2, 1, L, R, 256);
    s = status(st);
    CHECK_EQ(s.part_voices[1], 4);
    CHECK_EQ(s.part_voices[3], 2);
    /* Off: Part 2 hears nothing */
    gf_host_set_param(&H, host_id("part.channel", 1), GF_CHANNEL_OFF);
    gf_host_process(&H, NULL, 0, L, R, 48000);
    mr_plugin_event_t in3[] = {ev(0, 0x91, 67, 100)};
    gf_host_process(&H, in3, 1, L, R, 256);
    s = status(st);
    CHECK_EQ(s.part_voices[1], 0);
    CHECK_EQ(s.part_voices[3], 4);
    /* bend and controllers follow the channel too */
    mr_plugin_event_t in4[] = {ev(0, 0xB1, 64, 127), ev(0, 0x81, 64, 0), ev(0, 0x81, 67, 0)};
    gf_host_process(&H, in4, 3, L, R, 48000);
    CHECK_EQ(status(st).part_voices[3], 4); /* sustained */
    free(st);
}

/* The default: the keys play every enabled part (Parts 1, 2), on any channel; a disabled part
 * plays nothing. A note-off finds the parts its note-on went to after the enabled set changed;
 * a part that leaves lets go of the pedal. */
static void test_layer(void)
{
    void *st = host_new();
    for (int p = 0; p < 4; p++) fbt_set(st, "amp.release", p, 0.01f);
    CHECK_EQ(H.input, GF_INPUT_LAYER);
    mr_plugin_event_t on[] = {ev(0, 0x95, 60, 100)}; /* channel 6: any channel */
    gf_host_process(&H, on, 1, L, R, 256);
    gf_engine_status_t s = status(st);
    CHECK_EQ(s.part_voices[0], 2); /* stereo voices: 2 chains each */
    CHECK_EQ(s.part_voices[1], 2);
    CHECK_EQ(s.part_voices[2], 0); /* Part 3: disabled by default */
    /* the pedal goes down on Parts 1, 2; Part 2 is disabled mid-note, Part 3 enabled */
    mr_plugin_event_t pedal[] = {ev(0, 0xB0, 64, 127), ev(0, 0x90, 64, 100), ev(10, 0x80, 64, 0)};
    gf_host_process(&H, pedal, 3, L, R, 256);
    CHECK_EQ(status(st).part_voices[0], 4); /* E held by the pedal */
    enable(st, 1, false);
    enable(st, 2, true);
    for (int b = 0; b < 4; b++) gf_host_process(&H, NULL, 0, L, R, 256);
    CHECK_EQ(status(st).part_voices[1], 0); /* disabled: faded out, nothing left */
    mr_plugin_event_t more[] = {ev(0, 0x90, 67, 100)};
    gf_host_process(&H, more, 1, L, R, 256);
    s = status(st);
    CHECK_EQ(s.part_voices[0], 6);
    CHECK_EQ(s.part_voices[1], 0); /* ignored */
    CHECK_EQ(s.part_voices[2], 2);
    /* disabling a part takes it out of the direct set: it lets go of its pedal (Part 3 got none) */
    mr_plugin_event_t up[] = {ev(0, 0xB0, 64, 0), ev(0, 0x80, 60, 0), ev(0, 0x80, 67, 0)};
    gf_host_process(&H, up, 3, L, R, 256);
    for (int b = 0; b < 40; b++) gf_host_process(&H, NULL, 0, L, R, 256);
    CHECK_EQ(status(st).chains_used, 0);
    free(st);
}

/* A part enabled mid-note doesn't get the note-off of a note it never had: the note it plays
 * itself after that still ends normally (its own note-off). */
static void test_layer_note_offs(void)
{
    void *st = host_new();
    fbt_set(st, "amp.release", 0, 0.01f);
    fbt_set(st, "amp.release", 2, 0.01f);
    mr_plugin_event_t on[] = {ev(0, 0x90, 60, 100)};
    gf_host_process(&H, on, 1, L, R, 256);
    CHECK_EQ(H.held[0][60], 0x3);
    enable(st, 2, true);
    mr_plugin_event_t off[] = {ev(0, 0x80, 60, 0)};
    gf_host_process(&H, off, 1, L, R, 256);
    CHECK_EQ(H.held[0][60], 0);
    mr_plugin_event_t again[] = {ev(0, 0x90, 60, 100)};
    gf_host_process(&H, again, 1, L, R, 256);
    CHECK_EQ(H.held[0][60], 0x7);
    CHECK_EQ(status(st).part_voices[2], 2);
    gf_host_process(&H, off, 1, L, R, 256);
    for (int b = 0; b < 40; b++) gf_host_process(&H, NULL, 0, L, R, 256);
    CHECK_EQ(status(st).part_voices[2], 0);
    free(st);
}

/* Ranger on: Part 1 (the default destination) plays the arp, Part 2 plays the keys: one key is
 * a held note on Part 2 under an arp on Part 1. */
static void test_ranger_layer(void)
{
    void *st = host_new();
    gf_host_set_param(&H, host_id("ranger.on", 0), 1);
    fbt_set(st, "voice.mode", 0, FB_VOICE_MONO);
    fbt_set(st, "voice.mode", 1, FB_VOICE_MONO);
    fbt_set(st, "amp.release", 0, 0.01f);
    fbt_set(st, "amp.release", 1, 0.01f);
    mr_plugin_set_transport(&H.mr, 500000, false, 0, 0, false); /* 120 bpm */
    mr_plugin_event_t in[] = {ev(0, 0x90, 60, 100)};
    gf_host_process(&H, in, 1, L, R, 512);
    uint32_t p1 = 0, p2 = 0;
    for (int b = 0; b < 94; b++) { /* 1 s */
        gf_host_process(&H, NULL, 0, L, R, 512);
        gf_engine_status_t s = status(st);
        p1 += s.part_voices[0] ? 1 : 0;
        p2 += s.part_voices[1] == 1 ? 1 : 0;
    }
    CHECK(p1 > 30);  /* the arp: notes come and go on Part 1 */
    CHECK_EQ(p2, 94); /* Part 2: the key, held the whole time, one voice */
    CHECK_EQ(H.held[0][60], 0x2);
    /* Part 2's ARP on (a destination on its channel): now it's the arp's too, keys play no part */
    app_dest_t d[2] = {{0, 1, 0, 0}, {0, 1, 1, 0}};
    mr_plugin_set_dests(&H.mr, d, 2);
    mr_plugin_event_t off[] = {ev(0, 0x80, 60, 0)};
    gf_host_process(&H, off, 1, L, R, 512);
    for (int b = 0; b < 40; b++) gf_host_process(&H, NULL, 0, L, R, 512);
    CHECK_EQ(status(st).chains_used, 0);
    CHECK_EQ(H.direct, 0);
    free(st);
}

/* midi-ranger's output also comes out as MIDI: port 1 (the synth's) is output 0. */
static void test_ranger_midi_out(void)
{
    void *st = host_new();
    gf_host_set_param(&H, host_id("ranger.on", 0), 1);
    static mr_plugin_event_t out[256];
    mr_plugin_event_t in[] = {ev(0, 0x90, 60, 100)};
    uint32_t n = gf_host_process_midi(&H, in, 1, L, R, 2048, out, 256);
    for (int b = 0; b < 10 && n == 0; b++) n = gf_host_process_midi(&H, NULL, 0, L, R, 2048, out, 256);
    CHECK(n > 0);
    bool on = false;
    for (uint32_t i = 0; i < n; i++) on |= (out[i].data[0] & 0xF0) == 0x90 && out[i].port == 0;
    CHECK(on);
    CHECK(status(st).part_voices[0] > 0); /* and the synth plays it */
    /* turning the ranger off sends the note-offs out too */
    gf_host_set_param(&H, host_id("ranger.on", 0), 0);
    n = gf_host_process_midi(&H, NULL, 0, L, R, 256, out, 256);
    bool offs = false;
    for (uint32_t i = 0; i < n; i++) offs |= (out[i].data[0] & 0xF0) == 0x80 || ((out[i].data[0] & 0xF0) == 0x90 && out[i].data[2] == 0);
    CHECK(offs);
    free(st);
}

/* A note at offset 100 sounds from sample 100, not from the block start. */
static void test_sample_accurate(void)
{
    void *st = host_new();
    fbt_set(st, "amp.attack", 0, 0.0005f);
    mr_plugin_event_t in[] = {ev(100, 0x90, 60, 127)};
    gf_host_process(&H, in, 1, L, R, 512);
    double before = fbt_peak(L, 100), after = fbt_peak(L + 101, 400);
    CHECK(before == 0.0);
    CHECK(after > 0.01);
    free(st);
}

/* midi-ranger on: one key -> a chord, arpeggiated (the family default: Part 1 arp up on ch 1). */
static void test_ranger_arp(void)
{
    void *st = host_new();
    gf_host_set_param(&H, host_id("ranger.on", 0), 1);
    fbt_set(st, "amp.release", 0, 0.01f);
    fbt_set(st, "voice.mode", 0, FB_VOICE_MONO);
    enable(st, 1, false); /* the arp's part alone */
    mr_plugin_set_transport(&H.mr, 500000, false, 0, 0, false); /* 120 bpm */
    mr_plugin_event_t in[] = {ev(0, 0x90, 60, 100)};
    gf_host_process(&H, in, 1, L, R, 512);
    uint32_t notes_seen = 0, events_before = H.events_engine;
    for (int b = 0; b < 94; b++) { /* 1 s */
        gf_host_process(&H, NULL, 0, L, R, 512);
        notes_seen += status(st).part_voices[0] ? 1 : 0;
    }
    uint32_t engine_events = H.events_engine - events_before;
    printf("        ranger: %u events to the engine in 1 s (1/16 arp at 120 bpm: ~16 notes on + off)\n",
           engine_events);
    CHECK(engine_events >= 12);
    CHECK(notes_seen > 50);
    /* the arp plays C E G: three different pitches go by */
    mr_plugin_event_t off[] = {ev(0, 0x80, 60, 0)};
    gf_host_process(&H, off, 1, L, R, 512);
    for (int b = 0; b < 40; b++) gf_host_process(&H, NULL, 0, L, R, 512);
    CHECK_EQ(status(st).chains_used, 0);
    /* turning the ranger off mid-chord leaves nothing hanging */
    gf_host_process(&H, in, 1, L, R, 512);
    for (int b = 0; b < 4; b++) gf_host_process(&H, NULL, 0, L, R, 512);
    gf_host_set_param(&H, host_id("ranger.on", 0), 0);
    for (int b = 0; b < 40; b++) gf_host_process(&H, NULL, 0, L, R, 512);
    CHECK_EQ(status(st).chains_used, 0);
    /* and with it off, the same key is one note */
    gf_host_process(&H, in, 1, L, R, 512);
    CHECK_EQ(status(st).part_voices[0], 1);
    free(st);
}

static void test_ranger_defaults(void)
{
    const param_desc_t *rhythm = param_by_key("part.rhythm");
    CHECK_EQ(gf_host_ranger_default(rhythm->id), CHORD_RHYTHM_UP);
    CHECK_EQ(gf_host_ranger_default((uint16_t)(rhythm->id + 1)), param_default(rhythm, 1));
    app_config_t c;
    memset(&c, 0, sizeof c);
    gf_host_ranger_default_dests(&c);
    CHECK_EQ(c.dest_count, 1);
    CHECK_EQ(c.dest[0].part, 0);
    CHECK_EQ(c.dest[0].port, 1);
    CHECK_EQ(c.dest[0].channel, 0);
}

/* A sample-rate change re-inits the engine but keeps every setting. */
static void test_rate_change(void)
{
    void *st = host_new();
    fbt_set(st, "filter.cutoff", 5, 777);
    fbt_set(st, "master.volume", 0, -9);
    gf_host_set_sample_rate(&H, 96000);
    const gf_param_t *cut = gf_param_by_key(&fb_params, "filter.cutoff");
    CHECK_NEAR(fb_engine.get_param(st, gf_param_edit_id(cut, 5)), 777, 0.01);
    CHECK_NEAR(fb_engine.get_param(st, gf_param_by_key(&fb_params, "master.volume")->id), -9, 0.01);
    mr_plugin_event_t in[] = {ev(0, 0x90, 69, 100)};
    fbt_clean(st, 0);
    enable(st, 1, false); /* Part 1 alone */
    gf_host_process(&H, in, 1, L, R, 48000); /* half a second at 96k */
    CHECK_NEAR(fbt_peak_hz(L + 4800, 43200, 300, 600, 96000), 440.0, 0.5);
    free(st);
}

/* The host's timeline (via midi-ranger's transport) reaches the engine: a beat-synced LFO
 * follows the song position the DAW plays from. */
static void test_host_clock(void)
{
    void *st = host_new();
    fbt_clean(st, 0);
    fbt_set(st, "lfo.sync", 0, FB_LSYNC_BEAT);
    fbt_set(st, "lfo.division", 0, 6); /* 1/4 */
    fbt_set(st, "lfo.shape", 0, FB_LFO_SINE);
    fbt_set(st, "lfo.amp", 0, 1);
    fbt_set(st, "part.on", 1, 0);
    /* playing from beat 1.25 (1200 ticks) at 120 BPM: the LFO is at phase 0.25 at the start */
    mr_plugin_set_transport(&H.mr, 500000, true, 1200, 0, true);
    static float l[FBT_RATE * 2], r[FBT_RATE * 2];
    mr_plugin_event_t on = ev(0, 0x90, 57, 100);
    for (int b = 0; b < 2 * FBT_RATE / 480; b++)
        gf_host_process(&H, b == 0 ? &on : NULL, b == 0, l + b * 480, r + b * 480, 480);
    const uint32_t win = 96, i0 = FBT_RATE / 2, n = FBT_RATE * 3 / 2;
    double a = 0, c = 0;
    for (uint32_t i = i0; i + win <= i0 + n; i += win) {
        double env = fbt_rms(l + i, win), t = (i + win / 2.0) / FBT_RATE;
        a += env * sin(2 * M_PI * 2.0 * t);
        c += env * cos(2 * M_PI * 2.0 * t);
    }
    double p = atan2(-c, -a) / (2 * M_PI);
    if (p < 0) p += 1;
    printf("        timeline at beat 1.25: LFO phase %.3f (want 0.250)\n", p);
    CHECK(fabs(p - 0.25) < 0.02);
    free(st);
}

/* Midi-Ranger HOLD ("latch") through gf_host: releasing the key keeps the arp going until
 * another note replaces it, HOLD goes off, or transport stops. */
static void test_ranger_hold(void)
{
    void *st = host_new();
    gf_host_set_param(&H, host_id("ranger.on", 0), 1);
    mr_plugin_set_param(&H.mr, PARAM_ID_LATCH, 1);
    fbt_set(st, "amp.release", 0, 0.01f);
    fbt_set(st, "voice.mode", 0, FB_VOICE_MONO);
    enable(st, 1, false); /* Part 1 (ARP) alone */
    mr_plugin_set_transport(&H.mr, 500000, false, 0, 0, true); /* playing at 120 bpm */
    mr_plugin_event_t on[] = {ev(0, 0x90, 60, 100)};
    mr_plugin_event_t off[] = {ev(0, 0x80, 60, 0)};
    gf_host_process(&H, on, 1, L, R, 512);
    for (int b = 0; b < 4; b++) gf_host_process(&H, NULL, 0, L, R, 512);
    gf_host_process(&H, off, 1, L, R, 512);
    uint32_t events_before = H.events_engine, active = 0;
    for (int b = 0; b < 60; b++) {
        gf_host_process(&H, NULL, 0, L, R, 512);
        active += status(st).part_voices[0] ? 1 : 0;
    }
    CHECK(H.events_engine - events_before >= 8); /* keeps arpeggiating after release */
    CHECK(active > 20);
    /* stopping transport stops the latched arp while leaving HOLD armed */
    mr_plugin_set_transport(&H.mr, 500000, false, 0, 0, false);
    for (int b = 0; b < 30; b++) gf_host_process(&H, NULL, 0, L, R, 512);
    CHECK_EQ(status(st).chains_used, 0);
    CHECK_EQ(mr_plugin_get_param(&H.mr, PARAM_ID_LATCH), 1);
    /* another note while stopped still latches until HOLD turns off */
    mr_plugin_event_t on2[] = {ev(0, 0x90, 65, 100)};
    mr_plugin_event_t off2[] = {ev(0, 0x80, 65, 0)};
    gf_host_process(&H, on2, 1, L, R, 512);
    for (int b = 0; b < 4; b++) gf_host_process(&H, NULL, 0, L, R, 512);
    gf_host_process(&H, off2, 1, L, R, 512);
    active = 0;
    for (int b = 0; b < 60; b++) {
        gf_host_process(&H, NULL, 0, L, R, 512);
        active += status(st).part_voices[0] ? 1 : 0;
    }
    CHECK(active > 20);
    mr_plugin_set_param(&H.mr, PARAM_ID_LATCH, 0);
    for (int b = 0; b < 30; b++) gf_host_process(&H, NULL, 0, L, R, 512);
    CHECK_EQ(status(st).chains_used, 0);
    free(st);
}

void run_host_tests(void)
{
    RUN_TEST(test_host_clock);
    RUN_TEST(test_channels);
    RUN_TEST(test_sample_accurate);
    RUN_TEST(test_layer);
    RUN_TEST(test_layer_note_offs);
    RUN_TEST(test_ranger_layer);
    RUN_TEST(test_ranger_midi_out);
    RUN_TEST(test_ranger_arp);
    RUN_TEST(test_ranger_hold);
    RUN_TEST(test_ranger_defaults);
    RUN_TEST(test_rate_change);
}
