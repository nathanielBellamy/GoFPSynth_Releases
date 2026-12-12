/*
 * FM-1 adapter tests (src/platform/fm1): inputs merged into the conductor,
 * parts out on their channels, pass-through, the routing-task queue, SysEx
 * settings, all-notes-off. No FM-1 SDK involved.
 */
#include <string.h>

#include "mr_fm1.h"
#include "params.h"
#include "settings.h"
#include "test.h"

#define MAX_POSTS 512

typedef struct {
    uint32_t now_us;
    bool refuse; /* engine queue "full" */
    int n;
    uint8_t msg[MAX_POSTS][3];
    /* USB / BLE out: links that can send (bit MR_FM1_SRC_*), what they sent */
    unsigned ready;
    int send_result; /* != 0: every send fails like this (-2 = full) */
    int sends;
    uint8_t sent[MAX_POSTS][3], sent_link[MAX_POSTS];
    /* A song's 808 drum mutes (board.drum_mute) */
    bool drums_on;
    uint16_t drums_mask;
    int drums_calls;
} fake_fm1_t;

static fake_fm1_t s_fake;
static mr_fm1_t s_f; /* big: keep off the stack */

static uint32_t fake_now(void *ctx) { return ((fake_fm1_t *)ctx)->now_us; }

static bool fake_post(void *ctx, const uint8_t *msg, uint8_t len)
{
    fake_fm1_t *k = ctx;
    if (k->refuse) return false;
    if (k->n < MAX_POSTS) {
        memset(k->msg[k->n], 0, 3);
        memcpy(k->msg[k->n], msg, len);
        k->n++;
    }
    return true;
}

static int fake_send(void *ctx, uint8_t link, const uint8_t *msg, uint8_t len)
{
    fake_fm1_t *k = ctx;
    if (!(k->ready >> link & 1u)) return -1;
    if (k->send_result) return k->send_result;
    if (k->sends < MAX_POSTS) {
        memset(k->sent[k->sends], 0, 3);
        memcpy(k->sent[k->sends], msg, len);
        k->sent_link[k->sends++] = link;
    }
    return 0;
}

static unsigned fake_ready(void *ctx) { return ((fake_fm1_t *)ctx)->ready; }

static void fake_drums(void *ctx, bool on, uint16_t mask)
{
    fake_fm1_t *k = ctx;
    k->drums_on = on;
    k->drums_mask = mask;
    k->drums_calls++;
}

static void setup(const app_config_t *cfg)
{
    memset(&s_fake, 0, sizeof s_fake);
    s_fake.now_us = 1000;
    s_fake.ready = 1u << MR_FM1_SRC_USB | 1u << MR_FM1_SRC_BLE;
    mr_fm1_board_t b = {&s_fake, fake_now, fake_post, fake_send, fake_ready, fake_drums};
    mr_fm1_init(&s_f, &b, cfg);
}

/* Poll every millisecond for `ms`. */
static void run_ms(uint32_t ms)
{
    for (uint32_t i = 0; i < ms; i++) {
        s_fake.now_us += 1000;
        mr_fm1_poll(&s_f);
    }
}

static void key(uint8_t status, uint8_t d1, uint8_t d2)
{
    uint8_t m[3] = {status, d1, d2};
    CHECK(mr_fm1_key(&s_f, m, 3));
}

/* Note-ons on a channel, optionally only of one note (-1 = any), from `from` on. */
static int ons(uint8_t ch, int note, int from)
{
    int c = 0;
    for (int i = from; i < s_fake.n; i++) {
        if (s_fake.msg[i][0] == (0x90 | ch) && s_fake.msg[i][2] != 0 && (note < 0 || s_fake.msg[i][1] == note)) c++;
    }
    return c;
}

/* The highest number of notes sounding at once on a channel. */
static int max_poly(uint8_t ch)
{
    int now = 0, most = 0;
    for (int i = 0; i < s_fake.n; i++) {
        uint8_t st = s_fake.msg[i][0];
        if (st == (0x90 | ch) && s_fake.msg[i][2]) now++;
        else if (st == (0x80 | ch) || st == (0x90 | ch)) now--;
        if (now > most) most = now;
    }
    return most;
}

static void test_fm1_keys_play_the_ensemble(void)
{
    setup(NULL);
    key(0x92, 60, 100); /* any channel: C -> Casio major across the 6 conducted voices */
    run_ms(1000);
    CHECK_EQ(ons(0, -1, 0), 1);       /* V1 bass 1: one held root */
    CHECK_EQ(ons(0, 36, 0), 1);       /* C2, inside E1..D#3 */
    CHECK_EQ(ons(1, -1, 0), 4);       /* V2 bass 2: 1/8 arp, 120 BPM: 4 in a second */
    CHECK_EQ(max_poly(1), 1);
    CHECK_EQ(ons(2, -1, 0), 3);       /* V3 pad 1: C E G held */
    CHECK_EQ(ons(3, -1, 0), 2);       /* V4 pad 2: E G, strummed; again after a second */
    CHECK_EQ(ons(4, -1, 0), 8);       /* V5 arp lead: 1/16 arp */
    CHECK_EQ(max_poly(4), 1);
    CHECK_EQ(ons(5, -1, 0), 4);       /* V6 pluck: 1/8 shell arp down */
    /* Voice 7 is the Solo voice (the keys play it while a song plays); track 8 (channel 10)
     * the 808 drum machine: midi-ranger's parts send nothing there. */
    for (uint8_t ch = 6; ch < 16; ch++) CHECK_EQ(ons(ch, -1, 0), 0);
    int most = 0;
    for (uint8_t ch = 0; ch < 16; ch++) most += max_poly(ch);
    CHECK(most <= 13); /* the synth voice budget: well under the FM-1's ~20 */
    CHECK_EQ(s_f.stats.post_failed, 0);
}

static void test_fm1_play_runs_the_drums(void)
{
    /* PLAY / STOP (0xFA / 0xFC) start and stop midi-ranger's internal transport while returning
     * false so FM1 Open's dedicated Track 8 drum sequencer starts and stops in lockstep. */
    setup(NULL);
    chord_pattern_t pat;
    memset(&pat, 0, sizeof pat);
    pat.steps[0].flags = CHORD_PAT_TRIG;
    pat.steps[0].vel = CHORD_PAT_VEL_DEFAULT;
    pat.steps[0].count = 1;
    pat.steps[0].notes[0].note = 36;
    pat.steps[0].notes[0].vel = 100;
    pat.steps[4].flags = CHORD_PAT_TRIG;
    pat.steps[4].vel = CHORD_PAT_VEL_DEFAULT;
    pat.steps[4].count = 1;
    pat.steps[4].notes[0].note = 36;
    pat.steps[4].notes[0].vel = 100;
    app_set_pattern(&s_f.app, 0, &pat);
    mr_fm1_param_set(&s_f, param_by_key("part.rhythm")->id, CHORD_RHYTHM_SEQ);
    mr_fm1_param_set(&s_f, param_by_key("part.seq_mode")->id, CHORD_SEQ_OFF);
    mr_fm1_param_set(&s_f, param_by_key("part.seq_gate")->id, CHORD_SEQ_FREE);
    mr_fm1_param_set(&s_f, param_by_key("part.pat_length")->id, 15); /* 16 steps */

    uint8_t start = 0xFA, stop = 0xFC;
    CHECK(!mr_fm1_key(&s_f, &start, 1));
    run_ms(2000 - 1); /* one bar at 120 BPM */
    CHECK_EQ(ons(0, 36, 0), 2);
    CHECK(!mr_fm1_key(&s_f, &stop, 1));
    int at = s_fake.n;
    run_ms(2000);
    CHECK_EQ(ons(0, -1, at), 0);

    /* Tempo sync from FM-1: 150 BPM = a bar in 1.6 s -> two bars in 3.2 s = 4 hits. */
    mr_fm1_set_bpm(&s_f, 150);
    CHECK_EQ(s_f.bpm, 150);
    CHECK(!mr_fm1_key(&s_f, &start, 1));
    run_ms(1600 - 1);
    CHECK_EQ(ons(0, 36, at), 2);
    CHECK_EQ(app_config(&s_f.app)->clock_mode, CLOCK_INTERNAL);
}

static void test_fm1_routing_task_queue(void)
{
    setup(NULL);
    uint8_t on[3] = {0x90, 62, 90}; /* D: Casio 1 key = major */
    CHECK(mr_fm1_midi_in(&s_f, MR_FM1_SRC_USB, on, 3));
    CHECK_EQ(s_fake.n, 0); /* nothing happens before the control task polls */
    run_ms(50);
    CHECK_EQ(ons(0, 38, 0), 1); /* bass 1: D2 */
    CHECK_EQ(ons(2, -1, 0), 3); /* pad 1: D F# A */

    /* Full queue: conductor notes are lost (counted), never leaked to the FM-1. */
    setup(NULL);
    int taken = 0;
    for (int i = 0; i < (int)MR_FM1_QUEUE + 10; i++) {
        uint8_t cc[3] = {0xB0, 1, (uint8_t)(i & 0x7F)};
        taken += mr_fm1_midi_in(&s_f, MR_FM1_SRC_DIN, cc, 3);
    }
    CHECK_EQ(taken, MR_FM1_QUEUE + 10);
    CHECK_EQ(s_f.stats.queue_full, 10);
    run_ms(1);
    CHECK_EQ(s_f.stats.in_messages, MR_FM1_QUEUE);
}

static void test_fm1_conductor_channel(void)
{
    setup(NULL);
    s_f.conductor_channel = 15; /* conduct from channel 16 */
    uint8_t direct[3] = {0x92, 60, 100};
    CHECK(!mr_fm1_midi_in(&s_f, MR_FM1_SRC_DIN, direct, 3)); /* the FM-1 plays it itself */
    CHECK_EQ(s_f.stats.passed, 1);
    uint8_t conduct[3] = {0x9F, 60, 100};
    CHECK(mr_fm1_midi_in(&s_f, MR_FM1_SRC_DIN, conduct, 3));
    /* The FM-1's own keys always conduct, whatever their channel. */
    CHECK(mr_fm1_key(&s_f, direct, 3));
    s_f.conductor_channel = MR_FM1_OMNI;

    /* Real time goes to both: the core (Follow) and the FM-1's sequencer. */
    uint8_t clock = 0xF8;
    CHECK(!mr_fm1_midi_in(&s_f, MR_FM1_SRC_USB, &clock, 1));
    run_ms(1);
    CHECK_EQ(s_f.stats.in_messages, 3);
}

static void test_fm1_rejects_malformed(void)
{
    setup(NULL);
    uint8_t short_on[2] = {0x90, 60};
    uint8_t data_with_status[3] = {0x90, 0x90, 1};
    uint8_t running[2] = {60, 100};
    uint8_t pc[2] = {0xC0, 5};
    CHECK(!mr_fm1_midi_in(&s_f, 0, short_on, 2));
    CHECK(!mr_fm1_midi_in(&s_f, 0, data_with_status, 3));
    CHECK(!mr_fm1_midi_in(&s_f, 0, running, 2));
    CHECK(!mr_fm1_midi_in(&s_f, 0, NULL, 3));
    CHECK(!mr_fm1_key(&s_f, short_on, 2));
    CHECK(mr_fm1_midi_in(&s_f, 0, pc, 2)); /* 2-byte channel messages are fine */
}

static void test_fm1_settings_sysex(void)
{
    setup(NULL);
    app_config_t cfg;
    mr_fm1_default_config(&cfg);
    cfg.tempo_us_per_quarter = 400000; /* 150 BPM */
    static uint8_t sx[SETTINGS_SYSEX_MAX];
    size_t n = settings_to_sysex(&cfg, sx, sizeof sx);
    CHECK(n > 0);
    /* Settings come in chunks (plan/04): each message fits FM1 Open's 1024-byte frames. */
    size_t starts[SETTINGS_CHUNKS + 1];
    int msgs = 0;
    for (size_t i = 0; i < n; i++)
        if (sx[i] == 0xF0 && msgs < SETTINGS_CHUNKS) starts[msgs++] = i;
    starts[msgs] = n;
    CHECK(msgs >= 1);
    for (int m = 0; m < msgs; m++) CHECK(starts[m + 1] - starts[m] <= MR_FM1_SYSEX_MAX);

    uint8_t theirs[9] = {0xF0, 0x7D, 'F', 'M', 2, 0, 0, 0, 0xF7}; /* FM1 Open's own transfers */
    CHECK(!mr_fm1_sysex(&s_f, theirs, sizeof theirs));

    /* The FM-1 hands them over one frame at a time; the slot holds one until the poll. */
    CHECK(mr_fm1_sysex(&s_f, sx, starts[1]));
    CHECK(mr_fm1_sysex(&s_f, sx, starts[1])); /* ours, but the slot is still full */
    CHECK_EQ(s_f.stats.sysex_busy, 1);
    run_ms(1);
    for (int m = 1; m < msgs; m++) {
        CHECK(app_config(&s_f.app)->tempo_us_per_quarter != 400000); /* not before the last */
        CHECK(mr_fm1_sysex(&s_f, sx + starts[m], starts[m + 1] - starts[m]));
        run_ms(1);
    }
    CHECK_EQ(app_config(&s_f.app)->tempo_us_per_quarter, 400000);
    CHECK_EQ(app_transport(&s_f.app)->us_per_quarter, 400000);
    CHECK_EQ(app_config(&s_f.app)->dest[3].channel, 3); /* the destinations came along */
}

static void test_fm1_all_notes_off(void)
{
    setup(NULL);
    key(0x90, 60, 100);
    run_ms(50);
    /* Mid-arp: what's sounding is what the parts left on. */
    int sounding = 0;
    for (uint8_t ch = 0; ch < 16; ch++) {
        for (int b = 0; b < 16; b++) sounding += __builtin_popcount(s_f.sounding[MR_FM1_PORT_INTERNAL - 1][ch][b]);
    }
    CHECK(sounding >= 4); /* bass 1 + the pad 1 chord at least */
    s_fake.n = 0;
    mr_fm1_all_notes_off(&s_f);
    CHECK_EQ(s_fake.n, sounding);
    for (int i = 0; i < s_fake.n; i++) CHECK_EQ(s_fake.msg[i][0] & 0xF0, 0x80);
    s_fake.n = 0;
    mr_fm1_all_notes_off(&s_f);
    CHECK_EQ(s_fake.n, 0);

    /* A refused note-on isn't tracked as sounding. */
    setup(NULL);
    s_fake.refuse = true;
    key(0x90, 60, 100);
    run_ms(50);
    CHECK(s_f.stats.post_failed > 0);
    s_fake.refuse = false;
    mr_fm1_all_notes_off(&s_f);
    CHECK_EQ(s_fake.n, 0);
}

static void test_fm1_bypass(void)
{
    setup(NULL);
    key(0x90, 60, 100);
    run_ms(50);
    CHECK(ons(2, -1, 0) == 3); /* pad 1 sounding */
    s_fake.n = 0;
    mr_fm1_set_bypass(&s_f, true);
    /* Everything we left sounding goes off, and nothing plays any more. */
    int offs = 0;
    for (int i = 0; i < s_fake.n; i++) offs += (s_fake.msg[i][0] & 0xF0) == 0x80;
    CHECK(offs >= 4);
    for (uint8_t ch = 0; ch < 16; ch++)
        for (int b = 0; b < 16; b++) CHECK_EQ(s_f.sounding[MR_FM1_PORT_INTERNAL - 1][ch][b], 0);
    uint8_t on[3] = {0x90, 64, 100};
    CHECK(!mr_fm1_key(&s_f, on, 3));                      /* the FM-1 plays it itself */
    CHECK(!mr_fm1_midi_in(&s_f, MR_FM1_SRC_USB, on, 3));
    s_fake.n = 0;
    run_ms(500);
    CHECK_EQ(s_fake.n, 0);
    /* Back on: the key held before bypass is forgotten (no chord appears by itself). */
    mr_fm1_set_bypass(&s_f, false);
    run_ms(500);
    CHECK_EQ(s_fake.n, 0);
    key(0x90, 62, 100);
    run_ms(50);
    CHECK_EQ(ons(0, 38, 0), 1);
    /* Bypass through the parameter, like the panel. */
    uint16_t id = param_by_key("bypass")->id;
    mr_fm1_param_set(&s_f, id, 1);
    CHECK(s_f.bypass);
    CHECK_EQ(mr_fm1_param_get(&s_f, id), 1);
}

static void test_fm1_panel_params(void)
{
    setup(NULL);
    const param_desc_t *edit = param_by_key("edit.part"), *oct = param_by_key("part.octave");
    CHECK_EQ(mr_fm1_param_get(&s_f, edit->id), 0);
    mr_fm1_param_set(&s_f, edit->id, 15);
    CHECK_EQ(mr_fm1_param_get(&s_f, edit->id), 15); /* 16 parts, 8 tracks */
    /* Parts 1..6 -> Synth Voices 1..6 (channels 0..5); Voice 7 is the Solo voice, Track 8
     * (ch 10) the drums. */
    const app_config_t *c = app_config(&s_f.app);
    CHECK_EQ(c->dest_count, MR_FM1_PARTS);
    CHECK_EQ(c->dest[5].part, 5);
    CHECK_EQ(c->dest[5].port, MR_FM1_PORT_INTERNAL);
    CHECK_EQ(c->dest[5].channel, 5);
    mr_fm1_param_set(&s_f, oct->id + 2, 4); /* part 3 octave: index 4 = +1 */
    CHECK_EQ(app_config(&s_f.app)->chord.parts[2].octave, 1);
    CHECK_EQ(mr_fm1_param_get(&s_f, oct->id + 2), 4);
}

/* What USB / BLE sent on a link: note-ons (or note-offs) of a status, optionally one note. */
static int sent(uint8_t link, uint8_t status, int note, int from)
{
    int c = 0;
    for (int i = from; i < s_fake.sends; i++) {
        bool on = (status & 0xF0) == 0x90;
        if (s_fake.sent_link[i] != link || s_fake.sent[i][0] != status) continue;
        if (on && s_fake.sent[i][2] == 0) continue;
        if (note < 0 || s_fake.sent[i][1] == note) c++;
    }
    return c;
}

static int usb_sounding(void)
{
    int n = 0;
    for (uint8_t ch = 0; ch < 16; ch++)
        for (int b = 0; b < 16; b++) n += __builtin_popcount(s_f.sounding[MR_FM1_PORT_USB - 1][ch][b]);
    return n;
}

static void test_fm1_outboard_ports(void)
{
    setup(NULL);
    char name[12];
    CHECK_EQ(mr_fm1_port_name(MR_FM1_PORT_INTERNAL, name, sizeof name), 8);
    CHECK(strcmp(name, "Internal") == 0);
    CHECK(mr_fm1_port_name(MR_FM1_PORT_USB, name, sizeof name) && strcmp(name, "USB") == 0);
    CHECK(mr_fm1_port_name(MR_FM1_PORT_BLE, name, sizeof name) && strcmp(name, "BLE") == 0);
    CHECK_EQ(mr_fm1_port_name(MR_FM1_IN_PORT, name, sizeof name), 0);
    CHECK_EQ(mr_fm1_port_name(4, name, sizeof name), 0);

    /* Bass 1 doubled on a USB synth, channel 3, an octave up. */
    mr_fm1_dest_toggle(&s_f, MR_FM1_BASS_1, MR_FM1_PORT_USB, 2);
    mr_fm1_dest_octave(&s_f, MR_FM1_BASS_1, MR_FM1_PORT_USB, 2, 1);
    mr_fm1_dest_octave(&s_f, MR_FM1_BASS_1, MR_FM1_PORT_BLE, 2, 1); /* not there: nothing */
    const app_config_t *c = app_config(&s_f.app);
    CHECK_EQ(c->dest_count, MR_FM1_PARTS + 1);
    CHECK_EQ(c->dest[MR_FM1_PARTS].port, MR_FM1_PORT_USB);
    CHECK_EQ(c->dest[MR_FM1_PARTS].octave, 1);
    key(0x90, 60, 100);
    run_ms(50);
    CHECK_EQ(ons(0, 36, 0), 1);                       /* Internal, track 1: C2 */
    CHECK_EQ(sent(MR_FM1_SRC_USB, 0x92, 48, 0), 1);   /* USB ch 3: C3 */
    CHECK_EQ(sent(MR_FM1_SRC_BLE, 0x92, -1, 0), 0);
    CHECK_EQ(usb_sounding(), 1);
    key(0x80, 60, 0);
    run_ms(50);
    CHECK_EQ(sent(MR_FM1_SRC_USB, 0x82, 48, 0) + sent(MR_FM1_SRC_USB, 0x92, -1, 0), 2);
    CHECK_EQ(usb_sounding(), 0);

    /* All notes off reaches USB too. */
    key(0x90, 62, 100);
    run_ms(50);
    CHECK_EQ(usb_sounding(), 1);
    int at = s_fake.sends;
    mr_fm1_all_notes_off(&s_f);
    CHECK_EQ(sent(MR_FM1_SRC_USB, 0x82, 50, at), 1);
    CHECK_EQ(usb_sounding(), 0);
    key(0x80, 62, 0);
    run_ms(50);

    /* The link goes away with a note on: when it's back, that channel gets an
     * all-notes-off (CC 123). */
    key(0x90, 60, 100);
    run_ms(50);
    CHECK_EQ(usb_sounding(), 1);
    s_fake.ready = 1u << MR_FM1_SRC_BLE;
    run_ms(5);
    CHECK_EQ(usb_sounding(), 0);
    CHECK_EQ(s_f.recover[MR_FM1_PORT_USB - 1], 1u << 2);
    key(0x80, 60, 0); /* offline: dropped, counted */
    run_ms(5);
    CHECK(s_f.stats.send_failed > 0);
    at = s_fake.sends;
    s_fake.ready |= 1u << MR_FM1_SRC_USB;
    run_ms(5);
    CHECK_EQ(s_fake.sends - at, 1);
    CHECK_EQ(s_fake.sent[at][0], 0xB2);
    CHECK_EQ(s_fake.sent[at][1], 123);
    CHECK_EQ(s_f.recover[MR_FM1_PORT_USB - 1], 0);

    /* A full link: the lost message's channel gets the all-notes-off later. */
    s_fake.send_result = -2;
    key(0x90, 64, 100);
    run_ms(50);
    CHECK_EQ(s_f.recover[MR_FM1_PORT_USB - 1], 1u << 2);
    s_fake.send_result = 0;
    at = s_fake.sends;
    run_ms(2);
    CHECK_EQ(s_fake.sent[at][0], 0xB2);
    CHECK_EQ(s_f.recover[MR_FM1_PORT_USB - 1], 0);
    key(0x80, 64, 0);
    run_ms(50);

    /* Toggling it off again leaves the 6 conducted-voice defaults. */
    mr_fm1_dest_toggle(&s_f, MR_FM1_BASS_1, MR_FM1_PORT_USB, 2);
    CHECK_EQ(app_config(&s_f.app)->dest_count, MR_FM1_PARTS);

    /* No MIDI out on the board: USB / BLE destinations are just silent. */
    memset(&s_fake, 0, sizeof s_fake);
    mr_fm1_board_t b = {&s_fake, fake_now, fake_post, NULL, NULL, NULL};
    mr_fm1_init(&s_f, &b, NULL);
    mr_fm1_dest_toggle(&s_f, MR_FM1_BASS_1, MR_FM1_PORT_BLE, 0);
    key(0x90, 60, 100);
    run_ms(50);
    CHECK_EQ(ons(0, 36, 0), 1);
    CHECK_EQ(s_fake.sends, 0);
}

/* ---- Song (plan/05) ---- */

/* Pattern `pat`: one chord (`root` major) over its whole 4 bars. */
static void song_chord(uint8_t pat, uint8_t root)
{
    mr_song_event_t ev = {0, (uint16_t)(4u * MR_SONG_BAR_TICKS), root, 100, 0, 3, {4, 7, 0}, 0};
    CHECK_EQ(mr_song_pat_add_event(&s_f.song, pat, &ev), 0);
}

static void song_play(void)
{
    uint8_t start = 0xFA;
    mr_song_set_mode(&s_f.song, MR_SONG_PATTERN);
    mr_song_select_pat(&s_f.song, 0);
    CHECK(!mr_fm1_key(&s_f, &start, 1));
}

static void test_fm1_song_solo_voice(void)
{
    setup(NULL);
    CHECK_EQ(s_f.song.bank.solo_port, MR_FM1_PORT_INTERNAL);
    CHECK_EQ(s_f.song.bank.solo_ch, MR_FM1_SOLO_TRACK);
    song_chord(0, 60);
    key(0x90, 62, 100); /* held into the song: D major from the conductor */
    run_ms(20);
    CHECK_EQ(ons(2, 62, 0), 1);
    song_play();
    run_ms(100);
    /* The song plays the parts (C major), no keys needed; the held D was let go. */
    CHECK_EQ(ons(0, 36, 0), 1);
    CHECK_EQ(ons(2, 60, 0), 1);
    CHECK(mr_song_is_solo_active(&s_f.song));
    for (int i = 0; i < 16; i++) CHECK_EQ(s_f.in_held[0][i], 0);
    /* Keys play the Solo voice (Voice 7, channel 7) as they are, whatever their channel. */
    int at = s_fake.n;
    key(0x93, 72, 90);
    run_ms(5);
    CHECK_EQ(ons(MR_FM1_SOLO_TRACK, 72, at), 1);
    CHECK_EQ(s_fake.msg[at][2], 90);
    CHECK_EQ(ons(2, -1, at), 0); /* the parts don't follow the key */
    key(0xB3, 1, 64);            /* controllers too */
    CHECK_EQ(s_fake.msg[s_fake.n - 1][0], 0xB0 | MR_FM1_SOLO_TRACK);
    key(0x90, 74, 90);
    /* The song stops (mode Off) with keys down: the solo notes end, the keys conduct again. */
    mr_song_set_mode(&s_f.song, MR_SONG_OFF);
    at = s_fake.n;
    run_ms(5);
    CHECK(!mr_song_is_solo_active(&s_f.song));
    int offs = 0;
    for (int i = at; i < s_fake.n; i++)
        if (s_fake.msg[i][0] == (0x80 | MR_FM1_SOLO_TRACK)) offs++;
    CHECK_EQ(offs, 2);
    for (int i = 0; i < 16; i++) CHECK_EQ(s_f.solo_held[i], 0);
    at = s_fake.n;
    key(0x90, 67, 100);
    run_ms(20);
    CHECK_EQ(ons(2, 67, at), 1);
    CHECK_EQ(ons(MR_FM1_SOLO_TRACK, -1, at), 0);
    key(0x80, 67, 0);

    /* Panic stops the song (it starts over with the transport) and forgets the solo. */
    song_play();
    run_ms(10);
    key(0x90, 72, 90);
    mr_fm1_panic(&s_f);
    CHECK(!s_f.solo_active);
    for (int i = 0; i < 16; i++) CHECK_EQ(s_f.solo_held[i], 0);

    /* Bypass turns the song off. */
    song_play();
    run_ms(10);
    mr_fm1_set_bypass(&s_f, true);
    run_ms(10);
    CHECK_EQ(s_f.song.mode, MR_SONG_OFF);
    CHECK(!mr_song_is_solo_active(&s_f.song));
    CHECK_EQ(s_f.stats.post_failed, 0);
}

static void test_fm1_song_locks(void)
{
    setup(NULL);
    const param_desc_t *oct = param_by_key("part.octave");
    uint16_t id = (uint16_t)(oct->id + MR_FM1_PAD_1);
    uint8_t base = mr_fm1_param_get(&s_f, id);
    song_chord(0, 60);
    mr_song_lock_drum_mute(&s_f.song, 0, true, 0x005);
    /* Live P-lock armed on pattern 1: the knob writes a lock, the Base Rig stays. */
    mr_song_plock_arm(&s_f.song, true, 0);
    mr_fm1_param_set(&s_f, id, (uint8_t)(base + 1));
    CHECK_EQ(app_get_param(&s_f.app, id), base);
    CHECK_EQ(mr_fm1_param_get(&s_f, id), base + 1); /* what the knob turns */
    mr_fm1_param_set(&s_f, id, (uint8_t)(mr_fm1_param_get(&s_f, id) + 1));
    CHECK_EQ(s_f.song.bank.pats[0].locks[0].value, base + 2);
    mr_song_plock_arm(&s_f.song, false, 0);
    /* Playing: the lock is on the engine and the drums are muted; saving keeps the base. */
    song_play();
    run_ms(10);
    CHECK_EQ(app_get_param(&s_f.app, id), base + 2);
    CHECK(s_fake.drums_on);
    CHECK_EQ(s_fake.drums_mask, 0x005);
    static app_config_t saved;
    mr_fm1_base_config(&s_f, &saved);
    uint8_t inst = 0;
    const param_desc_t *d = param_find(id, &inst); /* sets inst: before param_get reads it */
    CHECK_EQ(param_get(d, &saved, inst), base);
    /* Editing the Base Rig while locked: the lock stays audible, the base moves. */
    mr_fm1_param_set(&s_f, id, (uint8_t)(base - 1));
    run_ms(5);
    CHECK_EQ(app_get_param(&s_f.app, id), base + 2);
    mr_fm1_base_config(&s_f, &saved);
    CHECK_EQ(param_get(d, &saved, inst), base - 1);
    /* Loading settings re-sends the locks on top. */
    mr_fm1_apply_settings(&s_f, &saved);
    run_ms(5);
    CHECK_EQ(app_get_param(&s_f.app, id), base + 2);
    /* Stopping puts the base back and the mixer's drum mutes. */
    mr_song_set_mode(&s_f.song, MR_SONG_OFF);
    run_ms(5);
    CHECK_EQ(app_get_param(&s_f.app, id), base - 1);
    CHECK(!s_fake.drums_on);
    /* UI-driven edits never record a lock. */
    mr_song_plock_arm(&s_f.song, true, 1);
    mr_fm1_param_set_base(&s_f, id, base);
    CHECK_EQ(s_f.song.bank.pats[1].lock_count, 0);
    CHECK_EQ(app_get_param(&s_f.app, id), base);
    CHECK(s_f.song.plock_armed);
}

static void test_fm1_song_sysex_ignored(void)
{
    static mr_song_bank_t bank;
    static uint8_t dump[MR_SONG_SYSEX_DUMP_MAX];
    setup(NULL); /* build it with the song's own editor, then start over */
    song_chord(0, 60);
    song_chord(3, 65);
    mr_song_chain_add(&s_f.song, 0, 2);
    mr_song_chain_add(&s_f.song, 3, 1);
    bank = s_f.song.bank;
    size_t n = mr_song_to_sysex(&bank, dump, sizeof dump);
    CHECK(n > 0);
    setup(NULL);
    CHECK_EQ(s_f.song.bank.chain_len, 0);
    for (size_t i = 0; i < n;) {
        size_t j = i;
        while (dump[j] != 0xF7) j++;
        CHECK(j + 1 - i <= MR_FM1_SYSEX_MAX);
        CHECK(mr_fm1_sysex(&s_f, dump + i, j + 1 - i));
        run_ms(1);
        i = j + 1;
    }
    /* Songs are made on the FM-1 only (flash): song SysEx is taken and dropped. */
    CHECK_EQ(s_f.song.bank.chain_len, 0);
    CHECK_EQ(s_f.song.bank.pats[3].event_count, 0);
    CHECK_EQ(s_f.stats.sysex_busy, 0);
    CHECK_EQ(s_fake.n, 0); /* nothing reached the core */
}

void run_fm1_tests(void)
{
    RUN_TEST(test_fm1_outboard_ports);
    RUN_TEST(test_fm1_bypass);
    RUN_TEST(test_fm1_panel_params);
    RUN_TEST(test_fm1_keys_play_the_ensemble);
    RUN_TEST(test_fm1_play_runs_the_drums);
    RUN_TEST(test_fm1_routing_task_queue);
    RUN_TEST(test_fm1_conductor_channel);
    RUN_TEST(test_fm1_rejects_malformed);
    RUN_TEST(test_fm1_settings_sysex);
    RUN_TEST(test_fm1_all_notes_off);
    RUN_TEST(test_fm1_song_solo_voice);
    RUN_TEST(test_fm1_song_locks);
    RUN_TEST(test_fm1_song_sysex_ignored);
}
