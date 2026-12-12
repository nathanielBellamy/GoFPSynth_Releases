/* mr_fm1.c - see mr_fm1.h. */
#include "mr_fm1.h"

#include <string.h>

#include "midi.h"
#include "params.h"
#include "strbuf.h"

_Static_assert((MR_FM1_QUEUE & (MR_FM1_QUEUE - 1u)) == 0, "queue size must be a power of two");
_Static_assert(MR_FM1_SYSEX_MAX <= UINT16_MAX, "sysex_len is 16-bit");

static uint8_t fm1_port_caps(void *ctx, uint8_t port)
{
    (void)ctx;
    return port == MR_FM1_IN_PORT ? HAL_PORT_CAN_IN : port <= MR_FM1_OUT_PORTS ? HAL_PORT_CAN_OUT : 0;
}

/* The MIDI link (MR_FM1_SRC_*) of an outboard port. */
static uint8_t fm1_port_link(uint8_t port) { return port == MR_FM1_PORT_USB ? MR_FM1_SRC_USB : MR_FM1_SRC_BLE; }

static uint32_t fm1_now_us(void *ctx)
{
    mr_fm1_t *f = ctx;
    return f->board.now_us(f->board.ctx);
}

static void track_note(mr_fm1_t *f, uint8_t port, const uint8_t *msg)
{
    uint8_t type = midi_type(msg[0]), ch = midi_channel(msg[0]), note = msg[1] & 0x7Fu;
    uint8_t bit = (uint8_t)(1u << (note & 7u)), *b = &f->sounding[port - 1u][ch][note >> 3];
    if (type == MIDI_NOTE_ON && msg[2] != 0) {
        *b |= bit;
    } else if (type == MIDI_NOTE_OFF || type == MIDI_NOTE_ON) {
        *b &= (uint8_t)~bit;
    }
}

/* USB / BLE: a channel lost a message (a note-off maybe): all-notes-off it later
 * (fm1_recover). Its notes are forgotten: that will end them. */
static void fm1_lost(mr_fm1_t *f, uint8_t port, uint8_t ch)
{
    f->recover[port - 1u] |= (uint16_t)(1u << ch);
    memset(f->sounding[port - 1u][ch], 0, sizeof f->sounding[0][0]);
}

static int fm1_send(mr_fm1_t *f, uint8_t port, const uint8_t *msg, uint8_t len)
{
    return f->board.send ? f->board.send(f->board.ctx, fm1_port_link(port), msg, len) : -1;
}

/* hal_t.port_write: the core's output. The destination set the channel; on the
 * Internal port it picks the FM-1 track. */
static bool fm1_port_write(void *ctx, uint8_t port, const uint8_t *data, uint8_t len)
{
    mr_fm1_t *f = ctx;
    if (port == MR_FM1_IN_PORT || port > MR_FM1_OUT_PORTS || len == 0 || len > 3) {
        return false;
    }
    bool channel = midi_is_channel_msg(data[0]);
    if (port == MR_FM1_PORT_INTERNAL ? !channel : !midi_is_status(data[0]) || data[0] == 0xF0u || data[0] == 0xF7u) {
        /* Internal: clock / transport / SysEx: nothing on the FM-1 listens yet. USB /
         * BLE: SysEx (it comes a byte at a time; the links take whole messages).
         * Take it (so the core doesn't count a failure) and count it here. */
        f->stats.not_posted++;
        return true;
    }
    if (port == MR_FM1_PORT_INTERNAL) {
        if (!f->board.post(f->board.ctx, data, len)) {
            f->stats.post_failed++;
            return false;
        }
    } else {
        int r = fm1_send(f, port, data, len);
        if (r != 0) {
            f->stats.send_failed++;
            if (channel) fm1_lost(f, port, midi_channel(data[0]));
            return r == -1; /* offline: nothing to retry */
        }
    }
    if (channel && len == 3) {
        track_note(f, port, data);
    }
    return true;
}

/* USB / BLE: a link that went away loses its notes; channels that lost messages get
 * an all-notes-off (CC 123) once their link can take it. */
static void fm1_recover(mr_fm1_t *f)
{
    unsigned ready = f->board.ready ? f->board.ready(f->board.ctx) : 0;
    for (uint8_t port = MR_FM1_PORT_USB; port <= MR_FM1_OUT_PORTS; port++) {
        unsigned bit = 1u << fm1_port_link(port);
        uint16_t *rc = &f->recover[port - 1u];
        if ((f->ready & bit) && !(ready & bit)) {
            for (uint8_t ch = 0; ch < 16; ch++) {
                for (uint8_t i = 0; i < 16; i++) {
                    if (f->sounding[port - 1u][ch][i]) fm1_lost(f, port, ch);
                }
            }
        }
        while (*rc && (ready & bit)) {
            uint8_t ch = (uint8_t)__builtin_ctz(*rc);
            uint8_t m[3] = {(uint8_t)(MIDI_CONTROL_CHANGE | ch), 123, 0};
            if (fm1_send(f, port, m, 3) != 0) break;
            *rc &= (uint16_t)~(1u << ch);
        }
    }
    f->ready = ready;
}

/*
 * The FM-1 synth ensemble: 2 bass, 2 pad, an arp lead and a pluck on Synth Voices 1..6.
 * Voice 7 is the Live Solo voice (the song plays the ensemble, the keys play it), track
 * 8 (channel 10) the FM-1's 11-voice 808 drum machine with its own sequencer. About 11
 * synth voices at most, well under the FM-1's ~20-voice budget.
 */
void mr_fm1_default_config(app_config_t *cfg)
{
    hal_t h = {0};
    h.port_caps = fm1_port_caps;
    app_default_config(&h, cfg); /* port 0 IN, chords on */
    cfg->clock_mode = CLOCK_INTERNAL; /* the FM-1's PLAY / STOP start it (mr_fm1_key) */
    cfg->clock_out_mask = 0;
    cfg->tempo_us_per_quarter = 500000; /* 120 BPM until the glue reports the FM-1's tempo */
    cfg->route[MR_FM1_IN_PORT].out_mask = (app_mask_t)((1u << CHORD_MAX_PARTS) - 1u); /* all 16 parts */
    /* Parts 1..6 -> Synth Voices 1..6 (channels 1..6); 7..16: no destination yet (USB/BLE). */
    cfg->dest_count = MR_FM1_PARTS;
    for (uint8_t t = 0; t < MR_FM1_PARTS; t++) {
        cfg->dest[t] = (app_dest_t){t, MR_FM1_PORT_INTERNAL, t, 0};
    }

    /* 1 Bass 1, 2 Bass 2, 3 Pad 1, 4 Pad 2, 5 Arp Lead, 6 Pluck. */
    static const struct {
        uint8_t tones, max_voices, low, high, rhythm, rate, gate, span, strum_ms;
        int8_t octave;
    } defs[MR_FM1_PARTS] = {
        {CHORD_TONE_ROOT, 1, 28, 51, CHORD_RHYTHM_HOLD, CHORD_RATE_DEFAULT, 50, 1, 0, -2},
        {CHORD_TONE_ROOT | CHORD_TONE_FIFTH, 2, 36, 59, CHORD_RHYTHM_UP, CHORD_RATE_1_8, 60, 2, 0, 0},
        {CHORD_TONES_ALL, 3, 52, 76, CHORD_RHYTHM_HOLD, CHORD_RATE_DEFAULT, 50, 1, 0, 0},
        {CHORD_TONE_THIRD | CHORD_TONE_FIFTH | CHORD_TONE_SEVENTH, 3, 64, 88, CHORD_RHYTHM_CHORD, CHORD_RATE_1_2, 90, 1, 25, 0},
        {CHORD_TONES_ALL, CHORD_MAX_VOICES, 72, 96, CHORD_RHYTHM_UP, CHORD_RATE_1_16, 45, 2, 0, 0},
        {CHORD_TONE_ROOT | CHORD_TONE_THIRD | CHORD_TONE_SEVENTH, 1, 60, 84, CHORD_RHYTHM_DOWN, CHORD_RATE_1_8, 50, 1, 0, 0},
    };
    for (uint8_t i = 0; i < MR_FM1_PARTS; i++) {
        chord_part_t *p = &cfg->chord.parts[i];
        p->tones = defs[i].tones;
        p->max_voices = defs[i].max_voices;
        p->octave = defs[i].octave;
        p->low = defs[i].low;
        p->high = defs[i].high;
        p->rhythm = defs[i].rhythm;
        p->rate = defs[i].rate;
        p->gate = defs[i].gate;
        p->span = defs[i].span;
        p->strum_ms = defs[i].strum_ms;
        p->level = 70;
    }
}

/* ---- Song host (plan/05): called only from mr_song_tick, in mr_fm1_poll ---- */

static void fm1_song_harmony(void *ctx, const chord_harmony_t *h)
{
    mr_fm1_t *f = ctx;
    app_set_song_harmony(&f->app, h);
}

static void fm1_song_release(void *ctx)
{
    mr_fm1_t *f = ctx;
    app_release_song(&f->app);
}

static uint8_t fm1_song_get(void *ctx, uint16_t id)
{
    mr_fm1_t *f = ctx;
    return app_get_param(&f->app, id);
}

/* A lock goes to the engine only; mr_fm1_base_config puts the Base Rig back for saving. */
static void fm1_song_set(void *ctx, uint16_t id, uint8_t val)
{
    mr_fm1_t *f = ctx;
    if (app_get_param(&f->app, id) != val) app_set_param(&f->app, id, val);
}

static void fm1_song_drums(void *ctx, bool on, uint16_t mask)
{
    mr_fm1_t *f = ctx;
    if (f->board.drum_mute) f->board.drum_mute(f->board.ctx, on, mask);
}

void mr_fm1_init(mr_fm1_t *f, const mr_fm1_board_t *board, const app_config_t *cfg)
{
    memset(f, 0, sizeof *f);
    f->board = *board;
    f->conductor_channel = MR_FM1_OMNI;
    f->hal.ctx = f;
    f->hal.port_caps = fm1_port_caps;
    f->hal.now_us = fm1_now_us;
    f->hal.port_write = fm1_port_write;
    app_config_t def;
    if (cfg == NULL) {
        mr_fm1_default_config(&def);
        cfg = &def;
    }
    app_init(&f->app, &f->hal, cfg);
    const mr_song_host_t sh = {f, fm1_song_harmony, fm1_song_release, fm1_song_get, fm1_song_set, fm1_song_drums, NULL};
    mr_song_init(&f->song, &sh);
}

void mr_fm1_set_bpm(mr_fm1_t *f, uint16_t bpm)
{
    if (bpm < 20 || bpm > 400 || bpm == f->bpm) return;
    f->bpm = bpm;
    app_set_tempo(&f->app, 60000000u / bpm);
}

static uint8_t msg_len(uint8_t status)
{
    if (status >= 0xF8u) return 1;
    switch (status & 0xF0u) {
    case 0xC0u:
    case 0xD0u: return 2;
    case 0xF0u: return status == 0xF2u ? 3 : (status == 0xF1u || status == 0xF3u) ? 2 : 1;
    default: return 3;
    }
}

/* A complete, well-formed short message (status + 7-bit data, no SysEx)? */
static bool short_msg_ok(const uint8_t *msg, size_t len)
{
    if (!msg || len == 0 || len > 3 || !midi_is_status(msg[0]) || msg[0] == 0xF0u || msg[0] == 0xF7u) {
        return false;
    }
    if (len != msg_len(msg[0])) {
        return false;
    }
    for (size_t i = 1; i < len; i++) {
        if (midi_is_status(msg[i])) return false;
    }
    return true;
}

static bool for_conductor(const mr_fm1_t *f, const uint8_t *msg)
{
    if (!midi_is_channel_msg(msg[0])) {
        return false;
    }
    uint8_t want = f->conductor_channel;
    return want >= MR_FM1_OMNI || midi_channel(msg[0]) == want;
}

/* A key-down / key-up / all-notes-off in a 16 x 128 bitmap row. */
static void held_track(uint8_t row[16], const uint8_t *msg, size_t len)
{
    uint8_t type = midi_type(msg[0]);
    if (len < 3) return;
    uint8_t note = msg[1] & 0x7Fu, bit = (uint8_t)(1u << (note & 7u));
    if (type == MIDI_NOTE_ON && msg[2] != 0) {
        row[note >> 3] |= bit;
    } else if (type == MIDI_NOTE_OFF || type == MIDI_NOTE_ON) {
        row[note >> 3] &= (uint8_t)~bit;
    } else if (type == MIDI_CONTROL_CHANGE && (msg[1] == MIDI_CC_ALL_NOTES_OFF || msg[1] == MIDI_CC_ALL_SOUND_OFF)) {
        memset(row, 0, 16);
    }
}

/* Every note of a bitmap row off (cleared), through `out`. */
static void held_release(mr_fm1_t *f, uint8_t row[16], uint8_t ch, void (*out)(mr_fm1_t *, const uint8_t *))
{
    for (uint8_t i = 0; i < 16; i++) {
        for (; row[i]; row[i] &= (uint8_t)(row[i] - 1u)) {
            uint8_t off[3] = {(uint8_t)(MIDI_NOTE_OFF | ch), (uint8_t)(i * 8u + (uint8_t)__builtin_ctz(row[i])), 0};
            out(f, off);
        }
    }
}

static void to_core(mr_fm1_t *f, const uint8_t *msg)
{
    for (uint8_t i = 0; i < 3; i++) app_feed(&f->app, MR_FM1_IN_PORT, msg[i]);
}

static void to_solo(mr_fm1_t *f, const uint8_t *msg)
{
    (void)fm1_port_write(f, f->solo_port, msg, 3);
}

/* While a song plays, the keys play the Solo voice (bank solo_port / solo_ch) instead of
 * the core. Going in, the keys the core holds are let go (or they'd come back as a chord
 * when the song stops); going out, the solo notes end. */
static void solo_sync(mr_fm1_t *f)
{
    bool on = mr_song_is_solo_active(&f->song);
    if (on == f->solo_active) return;
    f->solo_active = on;
    if (on) {
        for (uint8_t ch = 0; ch < 16; ch++) held_release(f, f->in_held[ch], ch, to_core);
    } else {
        held_release(f, f->solo_held, f->solo_ch, to_solo);
    }
}

static void solo_forward(mr_fm1_t *f, const uint8_t *msg, size_t len)
{
    uint8_t port = f->song.bank.solo_port, ch = f->song.bank.solo_ch & 0x0Fu;
    if (port != f->solo_port || ch != f->solo_ch) {
        held_release(f, f->solo_held, f->solo_ch, to_solo); /* the Solo voice moved */
        f->solo_port = port;
        f->solo_ch = ch;
    }
    if (port < MR_FM1_PORT_INTERNAL || port > MR_FM1_OUT_PORTS) return; /* Solo Off */
    uint8_t m[3] = {(uint8_t)((msg[0] & 0xF0u) | ch), len > 1 ? msg[1] : 0u, len > 2 ? msg[2] : 0u};
    held_track(f->solo_held, m, len);
    (void)fm1_port_write(f, port, m, (uint8_t)len);
}

/* After the core ran: a live take records the chord it heard. */
static void song_observe(mr_fm1_t *f)
{
    if (f->song.rec_state == MR_SONG_REC_IDLE) return;
    mr_song_rec_observe(&f->song, app_harmony(&f->app), app_harmony_rev(&f->app), app_harmony_at_us(&f->app),
                        app_transport(&f->app), f->hal.now_us(f));
}

static void feed(mr_fm1_t *f, const uint8_t *msg, size_t len)
{
    f->stats.in_messages++;
    if (len <= 3 && midi_is_channel_msg(msg[0])) {
        solo_sync(f);
        if (f->solo_active) {
            solo_forward(f, msg, len);
            return;
        }
        held_track(f->in_held[midi_channel(msg[0])], msg, len);
    }
    for (size_t i = 0; i < len; i++) {
        app_feed(&f->app, MR_FM1_IN_PORT, msg[i]);
    }
    /* Run the core at the input's own time: a Start's downbeat (tick 0) is due
     * now, and a later poll would find the transport past it. */
    app_tick(&f->app);
    song_observe(f);
}

bool mr_fm1_midi_in(mr_fm1_t *f, uint8_t source, const uint8_t *msg, size_t len)
{
    (void)source; /* every source merges into port 0 (per-source routing: later) */
    if (f->bypass || !short_msg_ok(msg, len)) {
        return false;
    }
    bool realtime = midi_is_realtime(msg[0]);
    if (!realtime && !for_conductor(f, msg)) {
        f->stats.passed++;
        return false;
    }
    uint32_t w = f->queue.write;
    if ((uint32_t)(w - f->queue.read) >= MR_FM1_QUEUE) {
        f->stats.queue_full++;
        return !realtime; /* a lost conductor note must not leak to the FM-1 either */
    }
    uint32_t packed = msg[0] | (len > 1 ? (uint32_t)msg[1] << 8 : 0u) |
                      (len > 2 ? (uint32_t)msg[2] << 16 : 0u) | (uint32_t)len << 24;
    f->queue.data[w & (MR_FM1_QUEUE - 1u)] = packed;
    MR_FM1_BARRIER();
    f->queue.write = w + 1u;
    return !realtime;
}

bool mr_fm1_key(mr_fm1_t *f, const uint8_t *msg, size_t len)
{
    if (f->bypass || !short_msg_ok(msg, len)) {
        return false;
    }
    feed(f, msg, len);
    /* PLAY / STOP (FA FB FC): the core's transport follows, and so does the FM-1. */
    return midi_is_channel_msg(msg[0]);
}

bool mr_fm1_sysex(mr_fm1_t *f, const uint8_t *msg, size_t len)
{
    /* Ours: F0 7D 'M' 'R' (settings R4, patterns M13). */
    if (!msg || len < 6 || msg[0] != 0xF0u || msg[len - 1] != 0xF7u || msg[1] != 0x7Du ||
        msg[2] != 'M' || msg[3] != 'R') {
        return false;
    }
    /* Song patterns / chain (cmd 05 / 06): songs are made on the FM-1 only (flash). Taken,
     * dropped. */
    if (msg[4] == MR_SONG_SYSEX_PAT || msg[4] == MR_SONG_SYSEX_CHAIN) {
        return true;
    }
    if (len > MR_FM1_SYSEX_MAX || f->sysex_len != 0) {
        f->stats.sysex_busy++;
        return true;
    }
    memcpy(f->sysex, msg, len);
    f->sysex_len = (uint16_t)len;
    return true;
}

void mr_fm1_poll(mr_fm1_t *f)
{
    uint32_t r = f->queue.read, w = f->queue.write;
    MR_FM1_BARRIER();
    while (r != w) {
        uint32_t packed = f->queue.data[r & (MR_FM1_QUEUE - 1u)];
        uint8_t msg[3] = {(uint8_t)packed, (uint8_t)(packed >> 8), (uint8_t)(packed >> 16)};
        feed(f, msg, (uint8_t)(packed >> 24));
        r++;
    }
    MR_FM1_BARRIER();
    f->queue.read = r;

    fm1_recover(f);
    if (f->sysex_len) {
        feed(f, f->sysex, f->sysex_len);
        /* New settings replaced the engine's config: the song's locks with it. */
        if (f->song.playing_active) mr_song_engine_reset(&f->song);
        f->sysex_len = 0;
    }
    mr_song_tick(&f->song, app_transport(&f->app), f->hal.now_us(f));
    solo_sync(f);
    app_tick(&f->app);
    song_observe(f);
}

void mr_fm1_set_bypass(mr_fm1_t *f, bool on)
{
    if (f->bypass == on) return;
    f->bypass = on;
    if (on) mr_song_set_mode(&f->song, MR_SONG_OFF); /* or it would play on through the core */
    mr_fm1_panic(f);
}

void mr_fm1_panic(mr_fm1_t *f)
{
    /* Whatever is queued for the conductor is stale. */
    f->queue.read = f->queue.write;
    mr_song_stop(&f->song); /* its locks go back at the next poll (the restart keeps them) */
    app_config_t cfg = *app_config(&f->app);
    app_restart(&f->app, &f->hal, &cfg);
    memset(f->in_held, 0, sizeof f->in_held);
    memset(f->solo_held, 0, sizeof f->solo_held);
    f->solo_active = false;
    mr_fm1_all_notes_off(f);
}

uint8_t mr_fm1_param_get(const mr_fm1_t *f, uint16_t id)
{
    uint8_t inst = 0;
    const param_desc_t *d = param_find(id, &inst);
    if (!d) return 0;
    if (d->apply != PARAM_APPLY_PLATFORM) {
        /* Recording P-locks: the knob turns the armed pattern's lock, wherever it plays. */
        if (f->song.plock_armed && f->song.plock_pat < MR_SONG_MAX_PATTERNS) {
            const mr_song_pat_t *p = &f->song.bank.pats[f->song.plock_pat];
            int l = mr_song_lock_find(p, id);
            if (l >= 0) return p->locks[l].value;
        }
        return app_get_param(&f->app, id);
    }
    (void)inst;
    if (d->id == PARAM_ID_EDIT_PART) return f->edit_part;
    if (d->id == PARAM_ID_BYPASS) return f->bypass;
    return 0;
}

void mr_fm1_param_set(mr_fm1_t *f, uint16_t id, uint8_t index)
{
    uint8_t inst = 0;
    const param_desc_t *d = param_find(id, &inst);
    if (!d || index >= d->count) return;
    if (d->apply != PARAM_APPLY_PLATFORM) {
        /* Armed: a lock on the pattern. Else the Base Rig (a lock on it comes back on top). */
        if (!mr_song_plock_intercept(&f->song, id, index)) app_set_param(&f->app, id, index);
    } else if (d->id == PARAM_ID_EDIT_PART) {
        f->edit_part = index < CHORD_MAX_PARTS ? index : 0;
    } else if (d->id == PARAM_ID_BYPASS) {
        mr_fm1_set_bypass(f, index != 0);
    }
}

void mr_fm1_param_set_base(mr_fm1_t *f, uint16_t id, uint8_t index)
{
    bool armed = f->song.plock_armed;
    f->song.plock_armed = false;
    mr_fm1_param_set(f, id, index);
    f->song.plock_armed = armed;
}

void mr_fm1_base_config(const mr_fm1_t *f, app_config_t *out)
{
    *out = *app_config(&f->app);
    for (uint8_t i = 0; i < f->song.active_lock_count; i++) {
        uint8_t inst = 0;
        const param_desc_t *d = param_find(f->song.active_locks[i].param_id, &inst);
        if (d) param_set(d, out, inst, f->song.active_locks[i].base_val);
    }
}

void mr_fm1_apply_settings(mr_fm1_t *f, const app_config_t *cfg)
{
    app_apply_settings(&f->app, cfg);
    if (f->song.playing_active) mr_song_engine_reset(&f->song);
}

void mr_fm1_all_notes_off(mr_fm1_t *f)
{
    for (uint8_t port = MR_FM1_PORT_INTERNAL; port <= MR_FM1_OUT_PORTS; port++) {
        for (uint8_t ch = 0; ch < 16; ch++) {
            for (uint8_t i = 0; i < 16; i++) {
                uint8_t *b = &f->sounding[port - 1u][ch][i];
                while (*b) {
                    uint8_t bit = (uint8_t)__builtin_ctz(*b);
                    uint8_t off[3] = {(uint8_t)(MIDI_NOTE_OFF | ch), (uint8_t)(i * 8u + bit), 0};
                    if (port != MR_FM1_PORT_INTERNAL) {
                        if (fm1_send(f, port, off, 3) != 0) {
                            fm1_lost(f, port, ch); /* all-notes-off when the link can */
                            break;
                        }
                    } else if (!f->board.post(f->board.ctx, off, 3)) {
                        return; /* engine queue full: the rest goes on the next call */
                    }
                    *b &= (uint8_t)~(1u << bit);
                }
            }
        }
    }
}

/* A destination list being edited (control task only): off the small stack. */
static app_dest_t fm1_dest_edit[APP_MAX_DESTS];

static void fm1_dests_edit(mr_fm1_t *f, uint8_t part, uint8_t port, uint8_t ch, int delta, bool toggle)
{
    const app_config_t *c = app_config(&f->app);
    uint8_t n = c->dest_count;
    memcpy(fm1_dest_edit, c->dest, n * sizeof *fm1_dest_edit);
    if (toggle) app_dest_toggle(fm1_dest_edit, &n, part, port, ch);
    else if (!app_dest_octave(fm1_dest_edit, n, part, port, ch, delta)) return;
    app_set_dests(&f->app, fm1_dest_edit, n);
}

void mr_fm1_dest_toggle(mr_fm1_t *f, uint8_t part, uint8_t port, uint8_t channel)
{
    fm1_dests_edit(f, part, port, channel, 0, true);
}

void mr_fm1_dest_octave(mr_fm1_t *f, uint8_t part, uint8_t port, uint8_t channel, int delta)
{
    fm1_dests_edit(f, part, port, channel, delta, false);
}

size_t mr_fm1_port_name(uint8_t port, char *buf, size_t cap)
{
    static const char *const names[MR_FM1_OUT_PORTS] = {"Internal", "USB", "BLE"};
    if (port == MR_FM1_IN_PORT || port > MR_FM1_OUT_PORTS || !cap) return 0;
    strbuf_t s = sb_init(buf, cap);
    sb_str(&s, names[port - 1u]);
    return s.len;
}
