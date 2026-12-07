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
 * The FM-1 synth ensemble: 2 bass, 2 pad, 2 lead, 1 pluck on Synth Voices 1..7.
 * Track 8 (channel 10) is dedicated to the FM-1's 11-voice 808 drum machine and
 * its own sequencer, never driven as a midi-ranger synth part. About 11 synth
 * voices at most, well under the FM-1's ~20-voice budget.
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
    /* Parts 1..7 -> Synth Voices 1..7 (channels 1..7); 8..16: no destination yet (USB/BLE). */
    cfg->dest_count = MR_FM1_SYNTH_VOICES;
    for (uint8_t t = 0; t < MR_FM1_SYNTH_VOICES; t++) {
        cfg->dest[t] = (app_dest_t){t, MR_FM1_PORT_INTERNAL, t, 0};
    }

    chord_part_t *p;
    /* 1 Bass: the root, held, low. */
    p = &cfg->chord.parts[MR_FM1_BASS_1];
    p->tones = CHORD_TONE_ROOT;
    p->max_voices = 1;
    p->octave = -2;
    p->low = 28; /* E1 .. D#3 */
    p->high = 51;
    /* 2 Bass: root and fifth, up over two octaves in 1/8. */
    p = &cfg->chord.parts[MR_FM1_BASS_2];
    p->tones = CHORD_TONE_ROOT | CHORD_TONE_FIFTH;
    p->max_voices = 2;
    p->rhythm = CHORD_RHYTHM_UP;
    p->rate = CHORD_RATE_1_8;
    p->span = 2;
    p->gate = 60;
    p->low = 36; /* C2 .. B3 */
    p->high = 59;
    /* 3 Pad: the chord, held, three voices around middle C. */
    p = &cfg->chord.parts[MR_FM1_PAD_1];
    p->max_voices = 3;
    p->low = 52; /* E3 .. E5 */
    p->high = 76;
    /* 4 Pad: the upper tones, re-struck every half bar, strummed. */
    p = &cfg->chord.parts[MR_FM1_PAD_2];
    p->tones = CHORD_TONE_THIRD | CHORD_TONE_FIFTH | CHORD_TONE_SEVENTH;
    p->max_voices = 3;
    p->rhythm = CHORD_RHYTHM_CHORD;
    p->rate = CHORD_RATE_1_2;
    p->gate = 90;
    p->strum_ms = 25;
    p->low = 64; /* E4 .. E6 */
    p->high = 88;
    /* 5 Lead: a 1/16 arp over two octaves, high. */
    p = &cfg->chord.parts[MR_FM1_LEAD_1];
    p->rhythm = CHORD_RHYTHM_UP;
    p->rate = CHORD_RATE_1_16;
    p->span = 2;
    p->gate = 45;
    p->low = 72; /* C5 .. C7 */
    p->high = 96;
    /* 6 Lead: echoes lead 1 a dotted 1/8 later, an octave up, softer: a canon. */
    p = &cfg->chord.parts[MR_FM1_LEAD_2];
    p->rhythm = CHORD_RHYTHM_ECHO;
    p->follow = MR_FM1_LEAD_1;
    p->delay = 3; /* chord_delay_ticks: 1/8. */
    p->transpose = 12;
    p->level = 70;
    /* 7 Pluck: shell chord tones descending in 1/8, mid-high register. */
    p = &cfg->chord.parts[MR_FM1_PLUCK_1];
    p->tones = CHORD_TONE_ROOT | CHORD_TONE_THIRD | CHORD_TONE_SEVENTH;
    p->max_voices = 1;
    p->rhythm = CHORD_RHYTHM_DOWN;
    p->rate = CHORD_RATE_1_8;
    p->span = 1;
    p->gate = 50;
    p->low = 60; /* C4 .. C6 */
    p->high = 84;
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

static void feed(mr_fm1_t *f, const uint8_t *msg, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        app_feed(&f->app, MR_FM1_IN_PORT, msg[i]);
    }
    f->stats.in_messages++;
    /* Run the core at the input's own time: a Start's downbeat (tick 0) is due
     * now, and a later poll would find the transport past it. */
    app_tick(&f->app);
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

    r = f->seq.read;
    w = f->seq.write;
    MR_FM1_BARRIER();
    for (; r != w; r++) {
        uint16_t e = f->seq.data[r & (MR_FM1_SEQ_QUEUE - 1u)];
        uint8_t note = (uint8_t)e, vel = (uint8_t)(e >> 8);
        if (f->bypass) continue;
        if (note == MR_FM1_SEQ_RELEASE) {
            mr_fm1_seq_release(f);
            continue;
        }
        note &= 0x7Fu;
        uint8_t bit = (uint8_t)(1u << (note & 7u));
        if (vel) f->seq_held[note >> 3] |= bit;
        else f->seq_held[note >> 3] &= (uint8_t)~bit;
        uint8_t m[3] = {vel ? MIDI_NOTE_ON : MIDI_NOTE_OFF, note, (uint8_t)(vel & 0x7Fu)};
        feed(f, m, 3);
    }
    MR_FM1_BARRIER();
    f->seq.read = r;

    fm1_recover(f);
    if (f->sysex_len) {
        feed(f, f->sysex, f->sysex_len);
        f->sysex_len = 0;
    }
    app_tick(&f->app);
}

void mr_fm1_seq_release(mr_fm1_t *f)
{
    for (uint8_t n = 0; n < 128; n++) {
        if (!(f->seq_held[n >> 3] & (1u << (n & 7u)))) continue;
        uint8_t off[3] = {MIDI_NOTE_OFF, n, 0};
        feed(f, off, 3);
    }
    memset(f->seq_held, 0, sizeof f->seq_held);
}

MR_FM1_AUDIO_CODE bool mr_fm1_seq_note(mr_fm1_t *f, uint8_t note, uint8_t velocity)
{
    uint32_t w = f->seq.write;
    if ((uint32_t)(w - f->seq.read) >= MR_FM1_SEQ_QUEUE) {
        f->stats.seq_full++;
        return false;
    }
    f->seq.data[w & (MR_FM1_SEQ_QUEUE - 1u)] = (uint16_t)(note | (uint16_t)velocity << 8);
    MR_FM1_BARRIER();
    f->seq.write = w + 1u;
    return true;
}

void mr_fm1_set_bypass(mr_fm1_t *f, bool on)
{
    if (f->bypass == on) return;
    f->bypass = on;
    mr_fm1_panic(f);
}

void mr_fm1_panic(mr_fm1_t *f)
{
    /* Whatever is queued or held for the conductor is stale. */
    f->queue.read = f->queue.write;
    f->seq.read = f->seq.write;
    memset(f->seq_held, 0, sizeof f->seq_held);
    app_config_t cfg = *app_config(&f->app);
    app_restart(&f->app, &f->hal, &cfg); /* keeps patterns */
    mr_fm1_all_notes_off(f);
}

uint8_t mr_fm1_param_get(const mr_fm1_t *f, uint16_t id)
{
    uint8_t inst = 0;
    const param_desc_t *d = param_find(id, &inst);
    if (!d) return 0;
    if (d->apply != PARAM_APPLY_PLATFORM) return app_get_param(&f->app, id);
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
        app_set_param(&f->app, id, index);
    } else if (d->id == PARAM_ID_EDIT_PART) {
        f->edit_part = index < CHORD_MAX_PARTS ? index : 0;
    } else if (d->id == PARAM_ID_BYPASS) {
        mr_fm1_set_bypass(f, index != 0);
    }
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
