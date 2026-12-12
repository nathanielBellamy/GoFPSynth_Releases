#include "test.h"

#include <string.h>

#include "app.h"
#include "fake_hal.h"
#include "mr_scene_plugin.h"
#include "mr_song.h"
#include "params.h"

typedef struct {
    app_t *app;
    bool drum_override;
    uint16_t drum_mask;
    uint32_t drum_calls;
    uint32_t harmony_calls;
} song_rig_t;

static void rig_set_harmony(void *ctx, const chord_harmony_t *h)
{
    song_rig_t *r = ctx;
    r->harmony_calls++;
    app_set_song_harmony(r->app, h);
}

static void rig_release_harmony(void *ctx)
{
    song_rig_t *r = ctx;
    app_release_song(r->app);
}

static uint8_t rig_get_param(void *ctx, uint16_t id)
{
    song_rig_t *r = ctx;
    return app_get_param(r->app, id);
}

static void rig_set_param(void *ctx, uint16_t id, uint8_t val)
{
    song_rig_t *r = ctx;
    app_set_param(r->app, id, val);
}

static void rig_set_drum_mute(void *ctx, bool on, uint16_t mask)
{
    song_rig_t *r = ctx;
    r->drum_override = on;
    r->drum_mask = mask;
    r->drum_calls++;
}

static void rig_init(song_rig_t *r, mr_song_t *s)
{
    memset(r, 0, sizeof *r);
    fake_reset();
    r->app = &fake_app;
    app_config_t cfg;
    app_default_config(&fake_hal, &cfg);
    cfg.clock_mode = CLOCK_INTERNAL;
    cfg.tempo_us_per_quarter = 500000u; /* 120 BPM: 1 bar = 2000 ms = 3840 tr ticks */
    cfg.dest_count = 1;
    cfg.dest[0] = (app_dest_t){0, 1, 0, 0}; /* Part 1 -> Port 1 Ch 1 */
    app_init(&fake_app, &fake_hal, &cfg);

    mr_song_host_t host = {r, rig_set_harmony, rig_release_harmony, rig_get_param, rig_set_param, rig_set_drum_mute, NULL};
    mr_song_init(s, &host);
}

static void clear_out(void) { memset(fake_out_len, 0, sizeof fake_out_len); }

static bool has_note_on(uint8_t port, uint8_t note)
{
    for (int i = 0; i + 2 < fake_out_len[port]; i += 3) {
        if ((fake_out[port][i] & 0xF0u) == MIDI_NOTE_ON && fake_out[port][i + 1] == note &&
            fake_out[port][i + 2] > 0) {
            return true;
        }
    }
    return false;
}

static bool has_note_off(uint8_t port, uint8_t note)
{
    for (int i = 0; i + 2 < fake_out_len[port]; i += 3) {
        uint8_t st = fake_out[port][i] & 0xF0u;
        if ((st == MIDI_NOTE_OFF || (st == MIDI_NOTE_ON && fake_out[port][i + 2] == 0)) &&
            fake_out[port][i + 1] == note) {
            return true;
        }
    }
    return false;
}

static void feed_note(app_t *app, uint8_t status, uint8_t note, uint8_t vel)
{
    app_feed(app, 0, status);
    app_feed(app, 0, note);
    app_feed(app, 0, vel);
}

static void test_song_snapshot_and_builder(void)
{
    chord_config_t cfg;
    chord_default_config(&cfg);
    chord_harmony_t h;

    /* Casio mode: single root -> major triad */
    chord_snapshot_root(&cfg, NULL, 60, 100, &h);
    CHECK_EQ(h.root, 60);
    CHECK_EQ(h.count, 3);
    CHECK_EQ(h.intervals[1], 4);
    CHECK_EQ(h.intervals[2], 7);

    /* Diatonic C major: D -> Dm (0, 3, 7), E -> Em (0, 3, 7), C -> Cmaj (0, 4, 7) */
    cfg.mode = CHORD_MODE_DIATONIC;
    cfg.key = 0;
    cfg.scale = CHORD_SCALE_MAJOR;
    chord_snapshot_root(&cfg, NULL, 62, 90, &h);
    CHECK_EQ(h.root, 62);
    CHECK_EQ(h.count, 3);
    CHECK_EQ(h.intervals[1], 3);
    CHECK_EQ(h.intervals[2], 7);

    /* Memory mode: custom cluster snapshots verbatim */
    cfg.mode = CHORD_MODE_MEMORY;
    chord_shape_t mem = {4, {0, 2, 5, 11}};
    chord_snapshot_root(&cfg, &mem, 55, 80, &h);
    CHECK_EQ(h.root, 55);
    CHECK_EQ(h.count, 4);
    CHECK_EQ(h.intervals[1], 2);
    CHECK_EQ(h.intervals[2], 5);
    CHECK_EQ(h.intervals[3], 11);

    /* Builder: append, sort, overlap trim, quality edit, delete */
    mr_song_t s;
    mr_song_init(&s, NULL);
    mr_song_pat_set_length(&s, 0, 2u * MR_SONG_BAR_TICKS);

    cfg.mode = CHORD_MODE_CASIO;
    chord_snapshot_root(&cfg, NULL, 60, 100, &h);
    CHECK_EQ(mr_song_pat_append_event(&s, 0, MR_SONG_BAR_TICKS, &h), 0);
    chord_snapshot_root(&cfg, NULL, 65, 100, &h);
    CHECK_EQ(mr_song_pat_append_event(&s, 0, MR_SONG_BAR_TICKS, &h), 1);
    CHECK_EQ(s.bank.pats[0].event_count, 2);
    CHECK_EQ(s.bank.pats[0].events[0].start, 0);
    CHECK_EQ(s.bank.pats[0].events[1].start, MR_SONG_BAR_TICKS);

    /* Insert at beat 2 (96): trims event 0 len from 192 to 96, stays sorted */
    mr_song_event_t mid;
    chord_snapshot_root(&cfg, NULL, 67, 110, &h);
    mr_song_event_from_harmony(&mid, 96, 192, &h);
    mr_song_event_set_quality(&mid, 1); /* Minor */
    CHECK_EQ(mr_song_event_quality(&mid), 1);
    CHECK(strcmp(chord_quality_name(1), "Min") == 0);
    CHECK_EQ(mr_song_pat_add_event(&s, 0, &mid), 1);
    CHECK_EQ(s.bank.pats[0].event_count, 3);
    CHECK_EQ(s.bank.pats[0].events[0].len, 96);
    CHECK_EQ(s.bank.pats[0].events[1].len, 96); /* trimmed before event 2 at 192 */
    CHECK_EQ(s.bank.pats[0].events[1].iv[0], 3);

    CHECK(mr_song_pat_delete_event(&s, 0, 1));
    CHECK_EQ(s.bank.pats[0].event_count, 2);
}

static void test_song_pattern_playback_and_queue(void)
{
    song_rig_t rig;
    mr_song_t s;
    rig_init(&rig, &s);

    /* Pat 0 (2 bars): Bar 1 = Cmaj (60,64,67), Bar 2 beats 1-2 = Am (57,60,64), beats 3-4 = rest */
    mr_song_pat_set_length(&s, 0, 2u * MR_SONG_BAR_TICKS);
    chord_harmony_t cmaj = {3, 60, {0, 4, 7, 0}, 100, 0, 0};
    chord_harmony_t amin = {3, 57, {0, 3, 7, 0}, 100, 0, 0};
    mr_song_event_t e0, e1;
    mr_song_event_from_harmony(&e0, 0, MR_SONG_BAR_TICKS, &cmaj);
    mr_song_event_from_harmony(&e1, MR_SONG_BAR_TICKS, MR_SONG_BAR_TICKS / 2u, &amin);
    CHECK_EQ(mr_song_pat_add_event(&s, 0, &e0), 0);
    CHECK_EQ(mr_song_pat_add_event(&s, 0, &e1), 1);

    /* Pat 1 (1 bar): Fmaj (53, 57, 60) */
    mr_song_pat_set_length(&s, 1, MR_SONG_BAR_TICKS);
    chord_harmony_t fmaj = {3, 53, {0, 4, 7, 0}, 100, 0, 0};
    CHECK_EQ(mr_song_pat_append_event(&s, 1, MR_SONG_BAR_TICKS, &fmaj), 0);

    mr_song_set_mode(&s, MR_SONG_PATTERN);
    mr_song_select_pat(&s, 0);
    CHECK(!mr_song_is_solo_active(&s)); /* stopped */

    /* Start transport at t = 0 */
    app_locate(&fake_app, 0, 0, true);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK(mr_song_is_solo_active(&s));
    CHECK(has_note_on(1, 60));
    CHECK(has_note_on(1, 64));
    CHECK(has_note_on(1, 67));

    /* Queue Pat 1 mid-bar 1: must wait until Pat 0 finishes 2 bars */
    mr_song_select_pat(&s, 1);
    CHECK_EQ(s.active_pat, 0);
    CHECK_EQ(s.queued_pat, 1);

    /* Advance to Bar 2 (2000 ms): Cmaj -> Am diff-voices (G67 off, A57 on; C60 & E64 stay held!) */
    clear_out();
    fake_now = 2000u;
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK(has_note_off(1, 67));
    CHECK(has_note_on(1, 57));
    CHECK(!has_note_off(1, 60));
    CHECK(!has_note_off(1, 64));

    /* Advance to Bar 2 beat 3 (3000 ms): rest silences Am */
    clear_out();
    fake_now = 3000u;
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK(has_note_off(1, 57));
    CHECK(has_note_off(1, 60));
    CHECK(has_note_off(1, 64));

    /* Advance to Bar 3 (4000 ms): queued Pat 1 activates -> Fmaj */
    clear_out();
    fake_now = 4000u;
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(s.active_pat, 1);
    CHECK_EQ(s.queued_pat, MR_SONG_NO_PAT);
    CHECK(has_note_on(1, 53));
    CHECK(has_note_on(1, 57));
    CHECK(has_note_on(1, 60));

    /* Stop transport -> releases notes, solo inactive */
    clear_out();
    app_set_playing(&fake_app, false);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK(!mr_song_is_solo_active(&s));
    CHECK(has_note_off(1, 53));
    CHECK(has_note_off(1, 57));
    CHECK(has_note_off(1, 60));
}

static void test_song_chain_and_seek(void)
{
    song_rig_t rig;
    mr_song_t s;
    rig_init(&rig, &s);

    /* Pat 0 (Intro, 1 bar): Cmaj; Pat 1 (Verse, 2 bars): Dm; Pat 2 (Chorus, 1 bar): Gmaj */
    mr_song_pat_set_length(&s, 0, MR_SONG_BAR_TICKS);
    mr_song_pat_set_length(&s, 1, 2u * MR_SONG_BAR_TICKS);
    mr_song_pat_set_length(&s, 2, MR_SONG_BAR_TICKS);
    chord_harmony_t cmaj = {3, 60, {0, 4, 7, 0}, 100, 0, 0};
    chord_harmony_t dmin = {3, 62, {0, 3, 7, 0}, 100, 0, 0};
    chord_harmony_t gmaj = {3, 67, {0, 4, 7, 0}, 100, 0, 0};
    mr_song_pat_append_event(&s, 0, MR_SONG_BAR_TICKS, &cmaj);
    mr_song_pat_append_event(&s, 1, 2u * MR_SONG_BAR_TICKS, &dmin);
    mr_song_pat_append_event(&s, 2, MR_SONG_BAR_TICKS, &gmaj);

    /* Chain: Intro x1 (bar 0), Verse x2 (bars 1..4), Chorus x1 (bar 5) -> 6 bars total */
    CHECK_EQ(mr_song_chain_add(&s, 0, 1), 0);
    CHECK_EQ(mr_song_chain_add(&s, 1, 2), 1);
    CHECK_EQ(mr_song_chain_add(&s, 2, 1), 2);
    CHECK_EQ(mr_song_chain_total_ticks(&s.bank), 6u * MR_SONG_BAR_TICKS);

    s.bank.chain_loop = 0; /* one-shot first */
    mr_song_set_mode(&s, MR_SONG_CHAIN);

    /* Scrub straight to Bar 5 (Chorus): 5 * 3840 = 19200 tr ticks */
    app_locate(&fake_app, 5u * 4u * TRANSPORT_PPQ, 0, true);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(s.active_pat, 2);
    CHECK_EQ(s.chain_pos, 2);
    CHECK_EQ(app_harmony(&fake_app)->root, 67);

    /* Scrub backwards to Bar 3 (Verse repeat 2) */
    app_locate(&fake_app, 3u * 4u * TRANSPORT_PPQ, 0, true);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(s.active_pat, 1);
    CHECK_EQ(s.chain_pos, 1);
    CHECK_EQ(s.chain_rep, 1);
    CHECK_EQ(app_harmony(&fake_app)->root, 62);

    /* Past end (Bar 6) in one-shot -> chain finishes & silences */
    app_locate(&fake_app, 6u * 4u * TRANSPORT_PPQ, 0, true);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK(s.chain_done);
    CHECK(!mr_song_is_solo_active(&s));
    CHECK_EQ(app_harmony(&fake_app)->count, 0);

    /* Enable loop -> Bar 6 wraps cleanly back to Intro (Pat 0) */
    s.bank.chain_loop = 1;
    s.chain_done = false;
    s.dirty_eval = true;
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK(!s.chain_done);
    CHECK_EQ(s.active_pat, 0);
    CHECK_EQ(app_harmony(&fake_app)->root, 60);
}

static void test_song_live_record(void)
{
    song_rig_t rig;
    mr_song_t s;
    rig_init(&rig, &s);

    /* 1-bar live take while stopped (wait for first key), 1/16 quantize */
    s.bank.rec_bars = 1;
    s.bank.rec_quantize = MR_SONG_Q_1_16;
    mr_song_rec_start(&s, 3, app_transport(&fake_app), fake_now * 1000u, app_harmony_rev(&fake_app));
    CHECK_EQ(s.rec_state, MR_SONG_REC_CUED);

    /* Beat 1 (t = 100 ms): play C4 (Casio major). Settle is 15 ms -> settles at 115 ms. */
    fake_now = 100u;
    feed_note(&fake_app, MIDI_NOTE_ON, 60, 100);
    app_tick(&fake_app);
    fake_now = 115u;
    app_tick(&fake_app);
    mr_song_rec_observe(&s, app_harmony(&fake_app), app_harmony_rev(&fake_app),
                        app_harmony_at_us(&fake_app), app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(s.rec_state, MR_SONG_REC_RECORDING);
    CHECK_EQ(s.bank.pats[3].event_count, 1);
    CHECK_EQ(s.bank.pats[3].events[0].start, 0);
    CHECK_EQ(s.bank.pats[3].events[0].root, 60);

    /* Release C4 at beat 2 (500 ms after start -> 600 ms), then play 2 keys (Dm) at beat 3 (+1000 ms) */
    fake_now = 600u;
    feed_note(&fake_app, MIDI_NOTE_OFF, 60, 0);
    app_tick(&fake_app);
    mr_song_rec_observe(&s, app_harmony(&fake_app), app_harmony_rev(&fake_app),
                        app_harmony_at_us(&fake_app), app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(s.bank.pats[3].events[0].len, 48); /* 1 beat = 48 song ticks */

    /* Beat 3 = +1000 ms -> press D4 + F4 (Casio 2 keys = Dm), settles 15 ms later */
    fake_now = 1100u;
    feed_note(&fake_app, MIDI_NOTE_ON, 62, 110);
    feed_note(&fake_app, MIDI_NOTE_ON, 65, 110);
    app_tick(&fake_app);
    fake_now = 1115u;
    app_tick(&fake_app);
    mr_song_rec_observe(&s, app_harmony(&fake_app), app_harmony_rev(&fake_app),
                        app_harmony_at_us(&fake_app), app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(s.bank.pats[3].event_count, 2);
    CHECK_EQ(s.bank.pats[3].events[1].start, 96); /* exact beat 3 (gesture_us compensated settle_ms!) */
    CHECK_EQ(s.bank.pats[3].events[1].root, 62);
    CHECK_EQ(s.bank.pats[3].events[1].iv[0], 3); /* minor */

    /* Reach end of 1-bar take (+2000 ms -> 2100 ms) -> auto-stops & switches to Pattern 3 */
    fake_now = 2100u;
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(s.rec_state, MR_SONG_REC_IDLE);
    CHECK_EQ(s.mode, MR_SONG_PATTERN);
    CHECK_EQ(s.active_pat, 3);
    CHECK_EQ(s.bank.pats[3].events[1].len, 96); /* beats 3-4 */
}

static void test_song_live_plocks(void)
{
    song_rig_t rig;
    mr_song_t s;
    rig_init(&rig, &s);

    const uint16_t p1_rate = param_by_key("part.rate")->id;
    const uint16_t p1_mute = param_by_key("part.mute")->id;
    const uint16_t bypass_id = param_by_key("bypass")->id;
    const uint16_t chords_id = param_by_key("chords")->id;

    CHECK(mr_song_is_lockable(p1_rate));
    CHECK(mr_song_is_lockable(p1_mute));
    CHECK(!mr_song_is_lockable(bypass_id));
    CHECK(!mr_song_is_lockable(chords_id));
    CHECK(!mr_song_is_lockable(PARAM_ID_LATCH));

    /* Base Rig: Part 1 Rate = 1/16, Mute = 0 */
    app_set_param(&fake_app, p1_rate, CHORD_RATE_1_16);
    app_set_param(&fake_app, p1_mute, 0);

    /* Arm Live P-Lock on Pat 1: lock Rate = 1/8, Mute = 1, plus FM-1 drum mute mask 0x005 */
    mr_song_plock_arm(&s, true, 1);
    CHECK(mr_song_plock_intercept(&s, p1_rate, CHORD_RATE_1_8));
    CHECK(mr_song_plock_intercept(&s, p1_mute, 1));
    mr_song_lock_drum_mute(&s, 1, true, 0x005u);
    mr_song_plock_arm(&s, false, 1);

    /* Base Rig must still be untouched! */
    CHECK_EQ(app_get_param(&fake_app, p1_rate), CHORD_RATE_1_16);
    CHECK_EQ(app_get_param(&fake_app, p1_mute), 0);

    /* Pat 0 (1 bar, no locks), Pat 1 (1 bar, locked), Pat 2 (1 bar, no locks) */
    chord_harmony_t cmaj = {3, 60, {0, 4, 7, 0}, 100, 0, 0};
    for (uint8_t p = 0; p < 3; p++) {
        mr_song_pat_set_length(&s, p, MR_SONG_BAR_TICKS);
        mr_song_pat_append_event(&s, p, MR_SONG_BAR_TICKS, &cmaj);
        mr_song_chain_add(&s, p, 1);
    }
    mr_song_set_mode(&s, MR_SONG_CHAIN);

    /* Bar 0 -> Pat 0: base values active */
    app_locate(&fake_app, 0, 0, true);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(app_get_param(&fake_app, p1_rate), CHORD_RATE_1_16);
    CHECK_EQ(app_get_param(&fake_app, p1_mute), 0);
    CHECK(!rig.drum_override);

    /* Bar 1 -> Pat 1: P-locks apply BEFORE chord fires! */
    app_locate(&fake_app, 4u * TRANSPORT_PPQ, 0, true);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(app_get_param(&fake_app, p1_rate), CHORD_RATE_1_8);
    CHECK_EQ(app_get_param(&fake_app, p1_mute), 1);
    CHECK(rig.drum_override);
    CHECK_EQ(rig.drum_mask, 0x005u);

    /* Live-edit a lock while Pat 1 is actively playing -> on the engine at the next tick
     * (host calls only happen inside mr_song_tick, where the platform's output is bound) */
    mr_song_plock_arm(&s, true, 1);
    CHECK(mr_song_plock_intercept(&s, p1_rate, CHORD_RATE_1_4));
    CHECK_EQ(app_get_param(&fake_app, p1_rate), CHORD_RATE_1_8);
    uint32_t due = 0;
    CHECK(mr_song_next_due(&s, app_transport(&fake_app), fake_now * 1000u, &due));
    CHECK_EQ(due, fake_now * 1000u); /* due now */
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(app_get_param(&fake_app, p1_rate), CHORD_RATE_1_4);
    mr_song_plock_arm(&s, false, 1);

    /* A Base Rig edit of the locked param (not armed): the platform applies it, the lock is
     * sent again at the next tick and stays audible; leaving the pattern restores the NEW base */
    CHECK(!mr_song_plock_intercept(&s, p1_rate, CHORD_RATE_1_2));
    app_set_param(&fake_app, p1_rate, CHORD_RATE_1_2);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(app_get_param(&fake_app, p1_rate), CHORD_RATE_1_4);

    /* Removing a lock on the playing pattern restores just that param */
    CHECK(mr_song_lock_remove(&s, 1, p1_mute));
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(app_get_param(&fake_app, p1_mute), 0);
    CHECK_EQ(app_get_param(&fake_app, p1_rate), CHORD_RATE_1_4);

    /* Bar 2 -> Pat 2: automatically reverts to Base Rig! */
    app_locate(&fake_app, 8u * TRANSPORT_PPQ, 0, true);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(app_get_param(&fake_app, p1_rate), CHORD_RATE_1_2);
    CHECK_EQ(app_get_param(&fake_app, p1_mute), 0);
    CHECK(!rig.drum_override);
}

static void test_song_sysex_and_next_due(void)
{
    mr_song_t a, b;
    mr_song_init(&a, NULL);
    mr_song_init(&b, NULL);

    mr_song_pat_set_length(&a, 0, 2u * MR_SONG_BAR_TICKS);
    chord_harmony_t cmaj = {3, 60, {0, 4, 7, 0}, 105, 0, 1};
    chord_harmony_t am7 = {4, 57, {0, 3, 7, 10}, 95, 0, -1};
    mr_song_pat_append_event(&a, 0, MR_SONG_BAR_TICKS, &cmaj);
    mr_song_pat_append_event(&a, 0, MR_SONG_BAR_TICKS / 2u, &am7);
    mr_song_lock_set(&a, 0, param_by_key("part.rate")->id, CHORD_RATE_1_8);
    mr_song_lock_drum_mute(&a, 0, true, 0x123u);
    mr_song_chain_add(&a, 0, 2);
    mr_song_chain_add(&a, 1, 1);
    a.bank.chain_loop = 0;
    a.bank.solo_port = 2;
    a.bank.solo_ch = 9;
    a.bank.rec_bars = 8;
    a.bank.rec_quantize = MR_SONG_Q_1_8;

    static uint8_t syx[MR_SONG_SYSEX_DUMP_MAX];
    size_t len = mr_song_to_sysex(&a.bank, syx, sizeof syx);
    CHECK(len > 0);

    /* Feed each SysEx message individually and check every message <= 595 bytes (FM-1 1 KB cap). */
    size_t msgs = 0;
    for (size_t i = 0; i < len;) {
        CHECK_EQ(syx[i], MIDI_SYSEX_START);
        size_t e = i + 1;
        while (e < len && syx[e] != MIDI_SYSEX_END) e++;
        CHECK(e < len);
        size_t mlen = e - i + 1;
        CHECK(mlen <= 595u);
        CHECK(mr_song_sysex_rx(&b, syx + i, mlen));
        msgs++;
        i = e + 1;
    }
    CHECK(msgs >= MR_SONG_MAX_PATTERNS + 1u);
    CHECK_EQ(b.bank.pats[0].length, 2u * MR_SONG_BAR_TICKS);
    CHECK_EQ(b.bank.pats[0].event_count, 2);
    CHECK_EQ(b.bank.pats[0].events[1].root, 57);
    CHECK_EQ(b.bank.pats[0].events[1].inv, -1);
    CHECK_EQ(b.bank.pats[0].events[1].iv[2], 10);
    CHECK_EQ(b.bank.pats[0].lock_count, 1);
    CHECK_EQ(b.bank.pats[0].has_drum_mute, 1);
    CHECK_EQ(b.bank.pats[0].drum_mute_mask, 0x123u);
    CHECK_EQ(b.bank.chain_len, 2);
    CHECK_EQ(b.bank.chain[0].repeats, 2);
    CHECK_EQ(b.bank.chain_loop, 0);
    CHECK_EQ(b.bank.solo_port, 2);
    CHECK_EQ(b.bank.solo_ch, 9);
    CHECK_EQ(b.bank.rec_bars, 8);
    CHECK_EQ(b.bank.rec_quantize, MR_SONG_Q_1_8);

    /* Verify next_due points to exact next event start / end */
    transport_t tr;
    transport_init(&tr, 0);
    transport_set_tempo(&tr, 0, 500000u);
    transport_locate(&tr, 0, 0, 0, true);
    mr_song_set_mode(&b, MR_SONG_PATTERN);
    mr_song_select_pat(&b, 0);
    mr_song_tick(&b, &tr, 0);
    uint32_t due = 0;
    CHECK(mr_song_next_due(&b, &tr, 0, &due));
    CHECK_EQ(due, 2000000u); /* Bar 2 start */
    mr_song_tick(&b, &tr, 2000000u);
    CHECK(mr_song_next_due(&b, &tr, 2000000u, &due));
    CHECK_EQ(due, 3000000u); /* Rest at Bar 2 beat 3 */
}

static void test_scene_plugin_song_and_solo_thru(void)
{
    static mr_scene_plugin_t sp;
    static mr_scene_t slots[MR_SCENE_COUNT];
    mr_scene_plugin_init(&sp, slots, 48000u);

    /* Pat 0 (1 bar): Cmaj on beats 1-2, Fmaj on beats 3-4; lock Part 1 Gain = 50% (idx 10) */
    mr_song_t *s = mr_scene_plugin_song(&sp);
    mr_song_pat_set_length(s, 0, MR_SONG_BAR_TICKS);
    chord_harmony_t cmaj = {3, 60, {0, 4, 7, 0}, 100, 0, 0};
    chord_harmony_t fmaj = {3, 53, {0, 4, 7, 0}, 100, 0, 0};
    CHECK_EQ(mr_song_pat_append_event(s, 0, MR_SONG_BAR_TICKS / 2u, &cmaj), 0);
    CHECK_EQ(mr_song_pat_append_event(s, 0, MR_SONG_BAR_TICKS / 2u, &fmaj), 1);
    s->bank.solo_port = 1; /* Out 1 */
    s->bank.solo_ch = 6;   /* Ch 7 */
    mr_song_set_mode(s, MR_SONG_PATTERN);
    mr_song_select_pat(s, 0);

    /* Process 1 block at tick 0 with transport playing AND a live solo key E5 (76) on Ch 1! */
    mr_scene_plugin_set_transport(&sp, 500000u, true, 0, 0, true);
    mr_plugin_event_t in[1] = {{10, 3, {0x90, 76, 110}, 0}};
    static mr_plugin_event_t out[MR_SCENE_PLUG_EVENTS];
    uint32_t n = mr_scene_plugin_process(&sp, in, 1, 512, out, MR_SCENE_PLUG_EVENTS);

    bool got_c_chord = false, got_solo_e5 = false;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t st = out[i].data[0] & 0xF0u, ch = out[i].data[0] & 0x0Fu;
        if (st == 0x90u && ch == 0 && out[i].data[1] == 60) got_c_chord = true;
        if (st == 0x90u && ch == 6 && out[i].port == 0 && out[i].data[1] == 76 && out[i].offset == 10) {
            got_solo_e5 = true;
        }
    }
    CHECK(got_c_chord);
    CHECK(got_solo_e5);
    CHECK(mr_song_is_solo_active(s));

    /* Stop transport -> releases both backing chord AND solo E5 on Ch 7 (zero stuck notes!) */
    mr_scene_plugin_set_transport(&sp, 500000u, true, 100, 0, false);
    n = mr_scene_plugin_process(&sp, NULL, 0, 512, out, MR_SCENE_PLUG_EVENTS);
    bool got_solo_off = false;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t st = out[i].data[0] & 0xF0u, ch = out[i].data[0] & 0x0Fu;
        if (st == 0x80u && ch == 6 && out[i].data[1] == 76) got_solo_off = true;
    }
    CHECK(got_solo_off);
    CHECK_EQ(mr_scene_plugin_sounding_count(&sp), 0);
}

/* Stop / mode Off from outside the tick (a UI command, a panic) release on the next tick, so
 * the platform has its output bound and the note-offs aren't lost. */
static void test_song_deferred_release(void)
{
    song_rig_t rig;
    mr_song_t s;
    rig_init(&rig, &s);
    chord_harmony_t cmaj = {3, 60, {0, 4, 7, 0}, 100, 0, 0};
    mr_song_pat_set_length(&s, 0, MR_SONG_BAR_TICKS);
    mr_song_pat_append_event(&s, 0, MR_SONG_BAR_TICKS, &cmaj);
    mr_song_set_mode(&s, MR_SONG_PATTERN);
    app_locate(&fake_app, 0, 0, true);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK(has_note_on(1, 60));

    clear_out();
    mr_song_set_mode(&s, MR_SONG_OFF);
    CHECK(!has_note_off(1, 60)); /* nothing emitted from the command itself */
    CHECK(!mr_song_is_solo_active(&s)); /* but keys stop going to Solo Thru at once */
    uint32_t due = 0;
    CHECK(mr_song_next_due(&s, app_transport(&fake_app), fake_now * 1000u, &due));
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK(has_note_off(1, 60));
    CHECK(!s.playing_active);

    /* A stop with the mode left on (panic): released, then picked up again by the next tick */
    mr_song_set_mode(&s, MR_SONG_PATTERN);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    clear_out();
    mr_song_stop(&s);
    CHECK(!has_note_off(1, 60));
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK(has_note_off(1, 60));
    CHECK(has_note_on(1, 60));
    CHECK(s.playing_active);
}

/* Editing the bank re-sends the chord only if the one playing now changed (re-sending
 * restarts arps). */
static void test_song_edit_keeps_chord(void)
{
    song_rig_t rig;
    mr_song_t s;
    rig_init(&rig, &s);
    chord_harmony_t cmaj = {3, 60, {0, 4, 7, 0}, 100, 0, 0};
    chord_harmony_t fmaj = {3, 53, {0, 4, 7, 0}, 100, 0, 0};
    mr_song_pat_set_length(&s, 0, MR_SONG_BAR_TICKS);
    mr_song_pat_append_event(&s, 0, MR_SONG_BAR_TICKS / 2u, &cmaj);
    mr_song_pat_append_event(&s, 0, MR_SONG_BAR_TICKS / 2u, &fmaj);
    mr_song_set_mode(&s, MR_SONG_PATTERN);
    app_locate(&fake_app, 0, 0, true);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(rig.harmony_calls, 1u);

    /* edit the event that isn't playing (F -> F minor), a lock, the length: no re-send */
    mr_song_event_t ev = s.bank.pats[0].events[1];
    mr_song_event_set_quality(&ev, 1);
    CHECK(mr_song_pat_update_event(&s, 0, 1, &ev));
    mr_song_lock_set(&s, 0, param_by_key("part.gate")->id, 3);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(rig.harmony_calls, 1u);

    /* edit the one playing (C -> C minor): re-sent */
    ev = s.bank.pats[0].events[0];
    mr_song_event_set_quality(&ev, 1);
    CHECK(mr_song_pat_update_event(&s, 0, 0, &ev));
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(rig.harmony_calls, 2u);
    CHECK_EQ(app_harmony(&fake_app)->intervals[1], 3);
}

/* A take cued while playing: the chord already held at the downbeat is its first event, and
 * when it ends the loop starts from its beat 1 (not wherever pattern-length multiples fall). */
static void test_song_take_held_chord_and_loop_origin(void)
{
    song_rig_t rig;
    mr_song_t s;
    rig_init(&rig, &s);
    s.bank.rec_bars = 2;
    s.bank.rec_quantize = MR_SONG_Q_1_16;
    app_locate(&fake_app, 0, 0, true); /* 1 bar = 2000 ms */

    /* C held from 900 ms (half a bar before the cue: not an "early hit") */
    fake_now = 900u;
    feed_note(&fake_app, MIDI_NOTE_ON, 60, 100);
    app_tick(&fake_app);
    fake_now = 915u;
    app_tick(&fake_app);

    fake_now = 1000u;
    mr_song_rec_start(&s, 2, app_transport(&fake_app), fake_now * 1000u, app_harmony_rev(&fake_app));
    CHECK_EQ(s.rec_state, MR_SONG_REC_CUED);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    mr_song_rec_observe(&s, app_harmony(&fake_app), app_harmony_rev(&fake_app), app_harmony_at_us(&fake_app),
                        app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(s.bank.pats[2].event_count, 0);

    /* Bar 1 (2000 ms): the take starts with C */
    fake_now = 2000u;
    app_tick(&fake_app);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(s.rec_state, MR_SONG_REC_RECORDING);
    mr_song_rec_observe(&s, app_harmony(&fake_app), app_harmony_rev(&fake_app), app_harmony_at_us(&fake_app),
                        app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(s.bank.pats[2].event_count, 1);
    CHECK_EQ(s.bank.pats[2].events[0].start, 0);
    CHECK_EQ(s.bank.pats[2].events[0].root, 60);

    /* Bar 2 (4000 ms): Dm */
    fake_now = 4000u;
    feed_note(&fake_app, MIDI_NOTE_OFF, 60, 0);
    feed_note(&fake_app, MIDI_NOTE_ON, 62, 100);
    feed_note(&fake_app, MIDI_NOTE_ON, 65, 100);
    app_tick(&fake_app);
    fake_now = 4015u;
    app_tick(&fake_app);
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    mr_song_rec_observe(&s, app_harmony(&fake_app), app_harmony_rev(&fake_app), app_harmony_at_us(&fake_app),
                        app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(s.bank.pats[2].event_count, 2);
    CHECK_EQ(s.bank.pats[2].events[1].start, MR_SONG_BAR_TICKS);

    /* Bar 3 (6000 ms): the take ends and loops from ITS beat 1 -> C, not Dm */
    fake_now = 6000u;
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(s.rec_state, MR_SONG_REC_IDLE);
    CHECK_EQ(s.mode, MR_SONG_PATTERN);
    CHECK_EQ(s.active_pat, 2);
    CHECK_EQ(s.play_pos, 0);
    CHECK_EQ(app_harmony(&fake_app)->root, 60);
    fake_now = 8000u;
    mr_song_tick(&s, app_transport(&fake_app), fake_now * 1000u);
    CHECK_EQ(app_harmony(&fake_app)->root, 62);
}

static bool sp_out_has(const mr_plugin_event_t *out, uint32_t n, uint8_t status, uint8_t note)
{
    for (uint32_t i = 0; i < n; i++) {
        uint8_t st = out[i].data[0];
        bool off = (st & 0xF0u) == 0x80u || ((st & 0xF0u) == 0x90u && out[i].data[2] == 0);
        bool match = (status & 0xF0u) == 0x80u ? off && (st & 0x0Fu) == (status & 0x0Fu)
                                               : st == status && out[i].data[2] > 0;
        if (match && out[i].data[1] == note) return true;
    }
    return false;
}

/* The scene plug-in: a mode change between blocks releases in the next block's output; a
 * Base Rig edit on a locked part keeps the lock; keys held when Solo Thru takes over don't
 * come back as a chord when the song stops. */
static void test_scene_plugin_song_edges(void)
{
    static mr_scene_plugin_t sp;
    static mr_scene_t slots[MR_SCENE_COUNT];
    static mr_plugin_event_t out[MR_SCENE_PLUG_EVENTS];
    mr_scene_plugin_init(&sp, slots, 48000u);
    mr_song_t *s = mr_scene_plugin_song(&sp);

    const uint16_t oct = param_by_key("part.octave")->id; /* Part 1 */
    const uint16_t gate = param_by_key("part.gate")->id;
    const param_desc_t *od = param_find(oct, NULL);
    uint8_t base_oct = mr_plugin_get_param(&sp.plug[0], oct);
    uint8_t lock_oct = (uint8_t)(base_oct + 1u < od->count ? base_oct + 1u : base_oct - 1u);

    chord_harmony_t fmaj = {3, 53, {0, 4, 7, 0}, 100, 0, 0};
    mr_song_pat_set_length(s, 0, MR_SONG_BAR_TICKS);
    mr_song_pat_append_event(s, 0, MR_SONG_BAR_TICKS, &fmaj);
    CHECK(mr_song_lock_set(s, 0, oct, lock_oct));
    mr_song_set_mode(s, MR_SONG_PATTERN);

    /* stopped: C4 held conducts the scenes */
    mr_plugin_event_t key_on = {0, 3, {0x90, 60, 100}, 0}, key_off = {0, 3, {0x80, 60, 0}, 0};
    mr_scene_plugin_process(&sp, &key_on, 1, 512, out, MR_SCENE_PLUG_EVENTS);
    mr_scene_plugin_process(&sp, NULL, 0, 512, out, MR_SCENE_PLUG_EVENTS);
    CHECK_EQ(app_harmony(&sp.plug[0].app)->root, 60);

    /* play: the song takes over (locked octave), the key goes to Solo Thru and is released */
    mr_scene_plugin_set_transport(&sp, 500000u, true, 0, 0, true);
    mr_scene_plugin_process(&sp, NULL, 0, 512, out, MR_SCENE_PLUG_EVENTS);
    CHECK(mr_song_is_solo_active(s));
    CHECK_EQ(app_harmony(&sp.plug[0].app)->root, 53);
    CHECK_EQ(app_get_param(&sp.plug[0].app, oct), lock_oct);
    CHECK_EQ(app_get_param(&sp.plug[1].app, oct), lock_oct);
    CHECK_EQ(mr_plugin_get_param(&sp.plug[0], oct), base_oct); /* the Base Rig is untouched */
    mr_scene_plugin_process(&sp, &key_off, 1, 512, out, MR_SCENE_PLUG_EVENTS);

    /* a Base Rig edit on Part 1 re-applies the part from the rig: the lock survives it */
    uint8_t g = (uint8_t)(mr_plugin_get_param(&sp.plug[0], gate) == 3u ? 4u : 3u);
    mr_scene_plugin_set_param(&sp, gate, g);
    mr_scene_plugin_process(&sp, NULL, 0, 512, out, MR_SCENE_PLUG_EVENTS);
    CHECK_EQ(app_get_param(&sp.plug[0].app, gate), g);
    CHECK_EQ(app_get_param(&sp.plug[0].app, oct), lock_oct);

    /* mode Off between blocks: the next block carries the note-offs, the base comes back */
    mr_song_set_mode(s, MR_SONG_OFF);
    uint32_t n = mr_scene_plugin_process(&sp, NULL, 0, 512, out, MR_SCENE_PLUG_EVENTS);
    CHECK(n > 0);
    CHECK(sp_out_has(out, n, 0x80, 53));
    CHECK_EQ(app_get_param(&sp.plug[0].app, oct), base_oct);
    CHECK_EQ(app_get_param(&sp.plug[1].app, oct), base_oct);
    CHECK_EQ(app_harmony(&sp.plug[0].app)->count, 0); /* C4 was let go during the song */
    mr_scene_plugin_process(&sp, NULL, 0, 512, out, MR_SCENE_PLUG_EVENTS);
    CHECK_EQ(mr_scene_plugin_sounding_count(&sp), 0);
}

void run_song_tests(void)
{
    printf("song:\n");
    RUN_TEST(test_song_snapshot_and_builder);
    RUN_TEST(test_song_pattern_playback_and_queue);
    RUN_TEST(test_song_chain_and_seek);
    RUN_TEST(test_song_live_record);
    RUN_TEST(test_song_live_plocks);
    RUN_TEST(test_song_sysex_and_next_due);
    RUN_TEST(test_scene_plugin_song_and_solo_thru);
    RUN_TEST(test_song_deferred_release);
    RUN_TEST(test_song_edit_keeps_chord);
    RUN_TEST(test_song_take_held_chord_and_loop_origin);
    RUN_TEST(test_scene_plugin_song_edges);
}
