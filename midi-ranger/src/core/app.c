#include "app.h"

#include <string.h>

#include "hal.h"
#include "settings.h"

#define NO_OWNER 0xFFu

_Static_assert(CHORD_MAX_PARTS <= 16, "a route's part mask is 16 bits");

#define HAL_WRITE(app, port, data, len) ((app)->hal.port_write((app)->hal.ctx, (port), (data), (len)))
/* Recording (M13e) reads its state through this. Nothing on the FM-1 arms a recording yet, so
 * its build (stage.sh) defines MR_NO_RECORDING and the recorder compiles out: flash. */
#ifdef MR_NO_RECORDING
#define REC_STATE(app) ((void)(app), (uint8_t)APP_REC_IDLE)
#else
#define REC_STATE(app) ((app)->rec.state)
#endif
#define HAL_NOW(app) ((app)->hal.now_us((app)->hal.ctx))

/* ---- deferral queue -------------------------------------------------------- */

static void defer_remove(app_output_t *o, uint8_t i)
{
    o->defer_count--;
    memmove(&o->defer[i], &o->defer[i + 1], (size_t)(o->defer_count - i) * sizeof o->defer[0]);
}

/*
 * Queue a message. When full, protect note-offs so nothing is left stuck:
 *   1. a note-off whose note-on is still queued cancels that note-on
 *      (the note never sounds, so neither message is needed);
 *   2. otherwise the oldest message that isn't a note-off is evicted;
 *   3. a queue holding nothing but note-offs loses the new one (counted).
 * Anything else arriving at a full queue is dropped.
 */
static void defer_push(app_t *app, app_output_t *o, const midi_msg_t *m)
{
    if (o->defer_count < APP_DEFER_DEPTH) {
        o->defer[o->defer_count++] = *m;
        return;
    }
    if (!midi_is_note_off(m)) {
        app->stats.tx_dropped++;
        return;
    }
    uint8_t ch = midi_channel(m->status);
    for (uint8_t i = o->defer_count; i-- > 0;) {
        const midi_msg_t *q = &o->defer[i];
        if (midi_is_note_on(q) && midi_channel(q->status) == ch && q->data1 == m->data1) {
            defer_remove(o, i);
            return;
        }
    }
    for (uint8_t i = 0; i < o->defer_count; i++) {
        if (!midi_is_note_off(&o->defer[i])) {
            defer_remove(o, i);
            app->stats.tx_dropped++;
            o->defer[o->defer_count++] = *m;
            return;
        }
    }
    app->stats.tx_dropped++;
    app->stats.note_offs_lost++;
}

/* Send as much of the queue as the port will take. */
static void defer_flush(app_t *app, uint8_t port)
{
    app_output_t *o = &app->out[port];
    while (o->defer_count > 0) {
        uint8_t buf[3];
        uint8_t len = midi_msg_serialize(&o->defer[0], buf);
        if (len && !HAL_WRITE(app, port, buf, len)) {
            return; /* TX queue full: try again next tick */
        }
        app->stats.deferred++;
        defer_remove(o, 0);
    }
}

/* ---- output ------------------------------------------------------------ */

static void deliver_msg(app_t *app, uint8_t src, uint8_t port, const midi_msg_t *m)
{
    app_output_t *o = &app->out[port];
    uint8_t buf[3];
    uint8_t len = midi_msg_serialize(m, buf);
    if (!len) {
        return;
    }
    bool blocked = o->defer_count > 0 || (o->sysex_owner != NO_OWNER && o->sysex_owner != src);
    if (blocked && !midi_is_realtime(m->status)) {
        defer_push(app, o, m);
        return;
    }
    if (!HAL_WRITE(app, port, buf, len)) {
        app->stats.tx_dropped++;
    }
}

static void deliver_sysex(app_t *app, uint8_t src, uint8_t port, uint8_t byte)
{
    app_output_t *o = &app->out[port];
    app_mask_t bit = (app_mask_t)(1u << src);

    if (byte == MIDI_SYSEX_START) {
        o->sysex_reject &= (app_mask_t)~bit;
        if (o->sysex_owner != NO_OWNER || o->defer_count > 0 || !HAL_WRITE(app, port, &byte, 1)) {
            o->sysex_reject |= bit; /* collides or no room: drop this SysEx whole */
            app->stats.sysex_dropped++;
            return;
        }
        o->sysex_owner = src;
        o->sysex_last_us = HAL_NOW(app);
        return;
    }
    if (o->sysex_reject & bit) {
        if (byte == MIDI_SYSEX_END) {
            o->sysex_reject &= (app_mask_t)~bit;
        }
        return;
    }
    if (o->sysex_owner != src) {
        return;
    }
    if (!HAL_WRITE(app, port, &byte, 1)) {
        app->stats.tx_dropped++;
    }
    o->sysex_last_us = HAL_NOW(app);
    if (byte == MIDI_SYSEX_END) {
        o->sysex_owner = NO_OWNER; /* deferred messages flush on the next tick */
    }
}

static void send_msg(app_t *app, uint8_t src, app_mask_t mask, const midi_msg_t *m)
{
    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        if ((mask >> p) & 1u) {
            deliver_msg(app, src, p, m);
        }
    }
}

static void send_sysex(app_t *app, uint8_t src, app_mask_t mask, uint8_t byte)
{
    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        if ((mask >> p) & 1u) {
            deliver_sysex(app, src, p, byte);
        }
    }
}

/* SysEx from `src` ended without F7 (cut off by a status byte). */
static void release_sysex(app_t *app, uint8_t src)
{
    app_mask_t bit = (app_mask_t)(1u << src);
    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        if (app->out[p].sysex_owner == src) {
            app->out[p].sysex_owner = NO_OWNER;
        }
        app->out[p].sysex_reject &= (app_mask_t)~bit;
    }
}

/* ---- destinations (plan/04) ------------------------------------------------- */

/* Does another destination on (port, ch) still hold `note`? Then its note-off waits. */
static bool held_elsewhere(const app_t *app, uint8_t d, uint8_t port, uint8_t ch, uint8_t note)
{
    for (uint8_t e = 0; e < app->cfg.dest_count; e++) {
        if (e != d && app->cfg.dest[e].port == port && app->dest_ch[e] == ch &&
            (app->dest_held[e][note >> 3] >> (note & 7u) & 1u)) {
            return true;
        }
    }
    return false;
}

uint16_t app_audible_parts(const app_config_t *cfg)
{
    uint16_t mute = 0, solo = 0;
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        if (cfg->chord.parts[p].mute) mute |= (uint16_t)(1u << p);
        if (cfg->chord.parts[p].solo) solo |= (uint16_t)(1u << p);
    }
    return (uint16_t)((solo ? solo : 0xFFFFu) & ~mute);
}

/* A part's message to each of its destinations: their channel, their octave. The part mixer
 * acts here: a silent part's note-ons go nowhere (so its note-offs find nothing held), and
 * gain scales the velocity. */
static void dest_deliver(app_t *app, uint8_t src, uint8_t part, const midi_msg_t *m)
{
    bool on = midi_is_note_on(m), off = midi_is_note_off(m);
    midi_msg_t g = *m;
    if (on) {
        app->part_vel[part] = m->data2;
        uint32_t v = (uint32_t)m->data2 * app->cfg.chord.parts[part].gain / 100u;
        if (v == 0 || !((app->audible >> part) & 1u)) return;
        g.data2 = (uint8_t)(v > 127u ? 127u : v);
        m = &g;
    }
    for (uint8_t d = 0; d < app->cfg.dest_count; d++) {
        const app_dest_t *x = &app->cfg.dest[d];
        if (x->part != part) continue;
        midi_msg_t o = *m;
        uint8_t ch = x->channel != APP_DEST_CH_PART ? x->channel : midi_channel(m->status);
        if (on || off) {
            int n = m->data1 + 12 * x->octave;
            if (n < 0 || n >= MIDI_NOTE_COUNT) continue;
            uint8_t note = (uint8_t)n, bit = (uint8_t)(1u << (note & 7u));
            o.data1 = note;
            if (on) {
                app->dest_held[d][note >> 3] |= bit;
                app->dest_ch[d] = ch;
            } else {
                if (!(app->dest_held[d][note >> 3] & bit)) continue; /* never on here */
                ch = app->dest_ch[d];
                app->dest_held[d][note >> 3] &= (uint8_t)~bit;
                if (held_elsewhere(app, d, x->port, ch, note)) continue;
            }
        }
        if (midi_is_channel_msg(o.status)) o.status = (uint8_t)(midi_type(o.status) | (ch & 0x0Fu));
        deliver_msg(app, src, x->port, &o);
    }
}

/* The channel a part plays on for input channel `in_ch` (as the chord engine picks it). */
static uint8_t part_channel_for(const app_t *app, uint8_t part, uint8_t in_ch)
{
    const chord_part_t *pt = &app->cfg.chord.parts[part];
    uint8_t ch = pt->channel != CHORD_CHANNEL_SAME            ? pt->channel
                 : app->cfg.chord.out_channel != CHORD_CHANNEL_SAME ? app->cfg.chord.out_channel
                                                                     : in_ch;
    return ch & 0x0Fu;
}

/* The player's own messages (controllers, aftertouch...) on a chord route: to every
 * destination of every routed part, once per (port, channel). */
static void send_to_parts(app_t *app, uint8_t src, app_mask_t parts, const midi_msg_t *m)
{
    uint16_t done[APP_MAX_PORTS] = {0}; /* bit ch: sent on (port, ch) already */
    for (uint8_t d = 0; d < app->cfg.dest_count; d++) {
        const app_dest_t *x = &app->cfg.dest[d];
        if (!((parts >> x->part) & 1u)) continue;
        midi_msg_t o = *m;
        if (midi_is_channel_msg(m->status)) {
            uint8_t ch = x->channel != APP_DEST_CH_PART ? x->channel
                                                         : part_channel_for(app, x->part, midi_channel(m->status));
            if ((done[x->port] >> ch) & 1u) continue;
            done[x->port] |= (uint16_t)(1u << ch);
            o.status = (uint8_t)(midi_type(m->status) | ch);
        } else if (done[x->port] & 0x8000u) {
            continue; /* not a channel message: once per port */
        } else {
            done[x->port] |= 0x8000u;
        }
        deliver_msg(app, src, x->port, &o);
    }
}

/* The ports a route sends to: thru = its out_mask; chord = its parts' destinations. */
static app_mask_t route_ports(const app_t *app, const app_route_t *r)
{
    if (!r->chord_enabled) return r->out_mask;
    app_mask_t ports = 0;
    for (uint8_t d = 0; d < app->cfg.dest_count; d++) {
        if ((r->out_mask >> app->cfg.dest[d].part) & 1u) ports |= (app_mask_t)(1u << app->cfg.dest[d].port);
    }
    return ports;
}

void app_default_dests(app_config_t *cfg)
{
    cfg->dest_count = 0;
    for (uint8_t p = 0; p < APP_MAX_PORTS && p < CHORD_MAX_PARTS; p++) {
        if (cfg->dir[p] != PORT_OUT) continue;
        app_dest_t *d = &cfg->dest[cfg->dest_count++];
        d->part = p;
        d->port = p;
        d->channel = APP_DEST_CH_PART;
        d->octave = 0;
    }
}

int app_dest_find(const app_dest_t *dests, uint8_t count, uint8_t part, uint8_t port, uint8_t channel)
{
    for (uint8_t d = 0; d < count; d++) {
        if (dests[d].part == part && dests[d].port == port && dests[d].channel == channel) return d;
    }
    return -1;
}

bool app_dest_toggle(app_dest_t *dests, uint8_t *count, uint8_t part, uint8_t port, uint8_t channel)
{
    int d = app_dest_find(dests, *count, part, port, channel);
    if (d >= 0) {
        memmove(&dests[d], &dests[d + 1], (size_t)(*count - d - 1) * sizeof *dests);
        (*count)--;
        return false;
    }
    if (*count >= APP_MAX_DESTS) return false;
    dests[(*count)++] = (app_dest_t){part, port, channel, 0};
    return true;
}

bool app_dest_octave(app_dest_t *dests, uint8_t count, uint8_t part, uint8_t port, uint8_t channel, int delta)
{
    int d = app_dest_find(dests, count, part, port, channel);
    if (d < 0) return false;
    int o = dests[d].octave + delta;
    dests[d].octave = (int8_t)(o < -APP_DEST_OCTAVE_MAX ? -APP_DEST_OCTAVE_MAX : o > APP_DEST_OCTAVE_MAX ? APP_DEST_OCTAVE_MAX : o);
    return true;
}

/* ---- pitch bend + vintage drift (M15), per Part ------------------------------- */

/* Drift periods (a new random target every ...) per CHORD_DRIFT_*. */
static const uint32_t k_drift_period_us[CHORD_NUM_DRIFTS] = {4000000u, 1000000u, 250000u};

static uint32_t bend_xorshift(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *s = x;
}

/* The part's drift stream, made from (part, its seed); never 0. */
static uint32_t *bend_rng(app_t *app, uint8_t part)
{
    app_bend_t *b = &app->part_bend[part];
    uint8_t seed = (uint8_t)(app->cfg.chord.parts[part].seed % 100u);
    if (b->seeded != seed + 1u) {
        uint32_t x = (uint32_t)(part + 1u) * 0xC2B2AE35u ^ (uint32_t)(seed + 1u) * 0x27D4EB2Fu;
        x ^= x >> 15;
        x *= 0x2C1B3C6Du;
        x ^= x >> 12;
        b->rng = x ? x : 0x1B873593u;
        b->seeded = (uint8_t)(seed + 1u);
    }
    return &b->rng;
}

/* A random Q15 value in [-span, span]. */
static int32_t bend_random(app_t *app, uint8_t part, int32_t span)
{
    return (int32_t)(bend_xorshift(bend_rng(app, part)) % (uint32_t)(2 * span + 1)) - span;
}

/* The drift's full depth in bend units: vintage % of 30 cents, at the synth's bend
 * range (at +-2 st, a cent is ~41 of 8192). */
static int32_t drift_depth(const chord_part_t *part)
{
    uint32_t v = part->vintage > 100 ? 100u : part->vintage;
    uint32_t range = part->bend_range < 1 ? 1u : part->bend_range > CHORD_BEND_RANGE_MAX ? CHORD_BEND_RANGE_MAX
                                                                                         : part->bend_range;
    return (int32_t)(v * CHORD_VINTAGE_MAX_CENTS * APP_BEND_CENTRE / (100u * 100u * range));
}

/* What the part's bend should be now: the player's + the drift, clamped to 14 bits. */
static uint16_t bend_value(const app_t *app, uint8_t part)
{
    const app_bend_t *b = &app->part_bend[part];
    int32_t v = (int32_t)b->player + b->pos * drift_depth(&app->cfg.chord.parts[part]) / 32768;
    return (uint16_t)(v < 0 ? 0 : v > 16383 ? 16383 : v);
}

static void dest_bend_send(app_t *app, uint8_t src, uint8_t d, uint8_t ch, uint16_t v)
{
    midi_msg_t m = {(uint8_t)(MIDI_PITCH_BEND | (ch & 0x0Fu)), (uint8_t)(v & 0x7Fu), (uint8_t)(v >> 7)};
    deliver_msg(app, src, app->cfg.dest[d].port, &m);
    if (ch == app->dest_bend_ch[d]) app->dest_bend[d] = v;
}

/* Send the part's bend to its destinations if it changed (or always, `force`: the
 * player's bends). A destination whose channel moved gives the old one back (centre). */
static void bend_update(app_t *app, uint8_t src, uint8_t part, bool force)
{
    uint16_t v = bend_value(app, part);
    for (uint8_t d = 0; d < app->cfg.dest_count; d++) {
        const app_dest_t *x = &app->cfg.dest[d];
        if (x->part != part) continue;
        uint8_t ch = x->channel != APP_DEST_CH_PART ? x->channel : app->part_bend[part].ch;
        if (ch == APP_BEND_NO_CHANNEL) continue;
        if (app->dest_bend_ch[d] != ch) {
            if (app->dest_bend_ch[d] != APP_BEND_NO_CHANNEL && app->dest_bend[d] != APP_BEND_CENTRE) {
                dest_bend_send(app, src, d, app->dest_bend_ch[d], APP_BEND_CENTRE);
            }
            app->dest_bend_ch[d] = ch;
            app->dest_bend[d] = APP_BEND_CENTRE; /* what a synth we haven't bent sits at */
        }
        if (force || v != app->dest_bend[d]) dest_bend_send(app, src, d, ch, v);
    }
}

/* Drift runs while vintage is on and the part has chord notes sounding. */
static bool drift_active(const app_t *app, uint8_t part)
{
    return app->cfg.chord.parts[part].vintage > 0 && app->part_bend[part].notes > 0;
}

static uint32_t drift_period(const chord_part_t *part)
{
    return k_drift_period_us[part->drift < CHORD_NUM_DRIFTS ? part->drift : CHORD_DRIFT_MEDIUM];
}

/* One glide step: maybe a new target, then 2 x (update / period) of the way to it. */
static void drift_step(app_t *app, uint8_t part, uint32_t now)
{
    app_bend_t *b = &app->part_bend[part];
    uint32_t period = drift_period(&app->cfg.chord.parts[part]);
    if ((int32_t)(now - b->target_us) >= 0) {
        b->target = bend_random(app, part, 32767);
        b->target_us = now + period;
    }
    int64_t k = (int64_t)65536 * 2 * APP_VINTAGE_UPDATE_US / period; /* Q16 */
    b->pos += (int32_t)((int64_t)(b->target - b->pos) * k / 65536);
    b->next_us = now + APP_VINTAGE_UPDATE_US;
}

static void drift_tick(app_t *app, uint32_t now)
{
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        app_bend_t *b = &app->part_bend[p];
        if (!drift_active(app, p)) {
            b->armed = false; /* silent (or vintage off): frozen, no traffic */
            continue;
        }
        if (!b->armed) {
            b->armed = true;
            b->next_us = b->target_us = now;
        }
        if ((int32_t)(now - b->next_us) >= 0) {
            drift_step(app, p, now);
            bend_update(app, NO_OWNER, p, false);
        }
    }
}

/* A chord note-on is about to go out on the part's channel `ch`: the bend goes there
 * first, and a note from silence nudges the drift (an oscillator that's a bit off
 * each time), sent before the note so it starts at its pitch. */
static void bend_note_on(app_t *app, uint8_t src, uint8_t part, uint8_t ch)
{
    app_bend_t *b = &app->part_bend[part];
    b->ch = ch;
    if (b->notes == 0 && app->cfg.chord.parts[part].vintage > 0) {
        int32_t pos = b->pos + bend_random(app, part, 32767 / 4);
        b->pos = pos > 32767 ? 32767 : pos < -32767 ? -32767 : pos;
        b->armed = true;
        b->next_us = HAL_NOW(app) + APP_VINTAGE_UPDATE_US; /* the rate limit holds */
        b->target_us = b->next_us;                        /* and a new target then */
    }
    bend_update(app, src, part, false);
    if (b->notes < 255) b->notes++;
}

/* The player's bend on a chord route: to every routed part's destinations, with drift. */
static void bend_from_player(app_t *app, uint8_t src, app_mask_t parts, const midi_msg_t *m)
{
    uint16_t v = (uint16_t)((m->data2 & 0x7Fu) << 7 | (m->data1 & 0x7Fu));
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        if (!((parts >> p) & 1u)) continue;
        app->part_bend[p].player = v;
        app->part_bend[p].ch = part_channel_for(app, p, midi_channel(m->status));
        bend_update(app, src, p, true);
    }
}

/* Back to the player's bend (centre if `forget_player`) for these parts: panic, new
 * settings. The drift itself is kept (frozen) for the next note. */
static void bend_release(app_t *app, app_mask_t parts, bool forget_player)
{
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        app_bend_t *b = &app->part_bend[p];
        if (!((parts >> p) & 1u)) continue;
        if (forget_player) b->player = APP_BEND_CENTRE;
        b->armed = false;
        for (uint8_t d = 0; d < app->cfg.dest_count; d++) {
            if (app->cfg.dest[d].part == p && app->dest_bend_ch[d] != APP_BEND_NO_CHANNEL &&
                app->dest_bend[d] != b->player) {
                dest_bend_send(app, NO_OWNER, d, app->dest_bend_ch[d], b->player);
            }
        }
    }
}

static void bend_reset(app_bend_t *b)
{
    memset(b, 0, sizeof *b);
    b->player = APP_BEND_CENTRE;
    b->ch = APP_BEND_NO_CHANNEL;
}

#ifndef MR_NO_PART_PATTERNS
static void rec_freeze(app_t *app, const app_input_t *in, uint8_t part, const midi_msg_t *m);
#endif

/* The chord engine renders the parts in the route's out_mask (see app_init); each goes to
 * its destinations. */
static void chord_emit(void *ctx, uint8_t part, const midi_msg_t *m)
{
    const app_input_t *in = ctx;
    app_t *app = in->app;
    if (part >= CHORD_MAX_PARTS) return;
    if (midi_is_note_on(m)) {
        bend_note_on(app, in->port, part, midi_channel(m->status));
    } else if (midi_is_note_off(m) && app->part_bend[part].notes > 0) {
        app->part_bend[part].notes--;
    }
    dest_deliver(app, in->port, part, m);
#ifndef MR_NO_PART_PATTERNS
    if (REC_STATE(app) != APP_REC_IDLE) rec_freeze(app, in, part, m);
#endif
}

/* ---- MIDI clock (M3) ------------------------------------------------------- */

static bool is_clock_msg(uint8_t status)
{
    return status == MIDI_CLOCK || status == MIDI_START || status == MIDI_CONTINUE ||
           status == MIDI_STOP || status == MIDI_SONG_POSITION;
}

static uint32_t spp_ticks(const midi_msg_t *m)
{
    return ((uint32_t)(m->data2 & 0x7Fu) << 7 | (m->data1 & 0x7Fu)) * CLOCK_TICKS_PER_SPP;
}

#define CLOCK_INTERVAL_MIN_US (TRANSPORT_US_PER_QUARTER_MIN / 24u) /* 2500 us = 1000 BPM */
#define CLOCK_INTERVAL_MAX_US (TRANSPORT_US_PER_QUARTER_MAX / 24u) /* 250000 us = 10 BPM */

/* Incoming clock/transport. Returns true if consumed (not passed through). */
static bool clock_input(app_t *app, uint8_t port, const midi_msg_t *m)
{
    transport_t *tr = &app->transport;
    uint32_t now = HAL_NOW(app);
    if (app->cfg.clock_mode == CLOCK_INTERNAL) {
        /* We're the master: incoming clock would double ours; the controller's
         * transport buttons drive our transport (our tick sends the result on). */
        switch (m->status) {
        case MIDI_START: transport_locate(tr, now, 0, 0, true); break;
        case MIDI_CONTINUE: transport_set_playing(tr, true); break;
        case MIDI_STOP: transport_set_playing(tr, false); break;
        case MIDI_SONG_POSITION: transport_locate(tr, now, spp_ticks(m), 0, tr->playing); break;
        default: break;
        }
        return true;
    }
    if (app->cfg.clock_mode != CLOCK_FOLLOW || port != app->cfg.clock_in_port) {
        return false;
    }
    switch (m->status) {
    case MIDI_CLOCK:
        if (app->clock.count > 0) {
            uint32_t dt = now - app->clock.last_us;
            if (dt > CLOCK_INTERVAL_MAX_US) {
                /* Pause / disconnected clock: don't pollute the smoother or overflow. */
                app->clock.count = 0;
            } else {
                if (dt < CLOCK_INTERVAL_MIN_US) dt = CLOCK_INTERVAL_MIN_US;
                /* Smooth the jitter of a DIN clock: 1/8 of each new interval (rounded). */
                app->clock.interval_us = app->clock.count == 1 ? dt
                                         : (app->clock.interval_us * 7u + dt + 4u) / 8u;
                transport_set_tempo(tr, now, app->clock.interval_us * 24u);
            }
        }
        if (app->clock.count < 255) app->clock.count++;
        app->clock.last_us = now;
        transport_locate(tr, now, app->clock.pos, 0, tr->playing); /* each clock = the truth */
        app->clock.pos += CLOCK_TICKS_PER_CLOCK;
        break;
    case MIDI_START: /* the next clock is the downbeat */
        app->clock.pos = 0;
        app->clock.count = 0;
        transport_locate(tr, now, 0, 0, true);
        break;
    case MIDI_CONTINUE:
        app->clock.count = 0;
        transport_set_playing(tr, true);
        break;
    case MIDI_STOP:
        app->clock.count = 0;
        transport_set_playing(tr, false);
        break;
    case MIDI_SONG_POSITION:
        app->clock.pos = spp_ticks(m);
        transport_locate(tr, now, app->clock.pos, 0, tr->playing);
        break;
    default: break;
    }
    return false; /* the master's clock goes on through to the clock outputs */
}

static void clock_send(app_t *app, const midi_msg_t *m)
{
    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        if ((app->cfg.clock_out_mask >> p) & 1u) {
            deliver_msg(app, NO_OWNER, p, m); /* real-time: never deferred */
        }
    }
}

/* Internal master: Start / Continue / Stop on transport changes, 0xF8 every 40 ticks. */
static void clock_tick(app_t *app, uint32_t now)
{
    transport_t *tr = &app->transport;
    uint32_t ticks = transport_ticks(tr, now);
    if (tr->playing && !app->clock.was_playing) {
        if (ticks < CLOCK_TICKS_PER_CLOCK) {
            clock_send(app, &(midi_msg_t){MIDI_START, 0, 0});
        } else {
            uint32_t spp = ticks / CLOCK_TICKS_PER_SPP;
            clock_send(app, &(midi_msg_t){MIDI_SONG_POSITION, (uint8_t)(spp & 0x7Fu), (uint8_t)((spp >> 7) & 0x7Fu)});
            clock_send(app, &(midi_msg_t){MIDI_CONTINUE, 0, 0});
        }
        app->clock.next_tick = (ticks + CLOCK_TICKS_PER_CLOCK - 1u) / CLOCK_TICKS_PER_CLOCK * CLOCK_TICKS_PER_CLOCK;
    } else if (!tr->playing && app->clock.was_playing) {
        clock_send(app, &(midi_msg_t){MIDI_STOP, 0, 0});
    }
    app->clock.was_playing = tr->playing;
    if (tr->playing && (int32_t)(ticks - app->clock.next_tick) >= 0) {
        clock_send(app, &(midi_msg_t){MIDI_CLOCK, 0, 0});
        app->clock.next_tick += CLOCK_TICKS_PER_CLOCK;
        if ((int32_t)(ticks - app->clock.next_tick) >= 0) { /* fell behind: don't burst */
            app->clock.next_tick = (ticks / CLOCK_TICKS_PER_CLOCK + 1u) * CLOCK_TICKS_PER_CLOCK;
        }
    }
}

/* ---- settings by SysEx (R4) ------------------------------------------------- */

#ifndef MR_NO_PART_PATTERNS
/* One chunk of a pattern transfer (M13c): chunks arrive in order, 0..count-1, for one
 * OUT port; the last one applies the pattern. Anything else abandons the transfer. */
static void pattern_rx(app_t *app, const uint8_t *msg, size_t len)
{
    uint8_t port, chunk, count, data[SETTINGS_PATTERN_CHUNK];
    size_t n = 0;
    bool ok = settings_pattern_chunk(msg, len, &port, &chunk, &count, data, &n) &&
              port < CHORD_MAX_PARTS; /* `port`: the part (plan/04: part 0 is real) */
    if (ok && chunk == 0) {
        app->pattern_rx.len = 0;
        app->pattern_rx.port = port;
    } else if (ok) {
        ok = app->pattern_rx.next == chunk && app->pattern_rx.port == port;
    }
    ok = ok && app->pattern_rx.len + n <= sizeof app->pattern_rx.buf;
    if (!ok) {
        app->pattern_rx.next = 0;
        app->stats.patterns_dropped++;
        return;
    }
    memcpy(app->pattern_rx.buf + app->pattern_rx.len, data, n);
    app->pattern_rx.len = (uint16_t)(app->pattern_rx.len + n);
    app->pattern_rx.next = (uint8_t)(chunk + 1u);
    if (app->pattern_rx.next < count) return; /* more to come */
    app->pattern_rx.next = 0;
    chord_pattern_t pat;
    if (!settings_read_pattern(&pat, app->pattern_rx.buf, app->pattern_rx.len)) {
        app->stats.patterns_dropped++;
        return;
    }
    app_set_pattern(app, port, &pat); /* the part picks it up at its next step */
    app->patterns_applied++;
}
#endif

/* A settings chunk (plan/04): chunks come in order; the last one applies them all. */
static void settings_rx(app_t *app, const uint8_t *msg, size_t len)
{
    uint8_t chunk, count;
    size_t n = 0;
    uint8_t data[SETTINGS_CHUNK];
    bool ok = settings_chunk(msg, len, &chunk, &count, data, &n);
    if (ok && chunk == 0) { /* a new transfer (even in the middle of another) */
        app->settings_rx.next = 0;
        app->settings_rx.len = 0;
    }
    if (!ok || chunk != app->settings_rx.next || app->settings_rx.len + n > sizeof app->settings_rx.buf) {
        app->settings_rx.next = 0; /* corrupt or out of order: drop the transfer */
        app->settings_rx.len = 0;
        return;
    }
    memcpy(app->settings_rx.buf + app->settings_rx.len, data, n);
    app->settings_rx.len = (uint16_t)(app->settings_rx.len + n);
    app->settings_rx.next = (uint8_t)(chunk + 1u);
    if (app->settings_rx.next < count) return;
    app->settings_rx.next = 0;
    app_config_t cfg = app->cfg;
    if (settings_read(&cfg, app->settings_rx.buf, app->settings_rx.len)) {
        app_apply_settings(app, &cfg);
        app->settings_applied++;
    }
}

/* Collect a SysEx that looks like ours (F0 7D 'M' 'R' ...); apply it at F7. It's
 * also passed through like any SysEx, so a chain of boxes can share settings. */
static void sysex_capture(app_t *app, uint8_t port, uint8_t byte)
{
    static const uint8_t k_head[4] = {MIDI_SYSEX_START, SETTINGS_SYSEX_ID, 'M', 'R'};
    if (byte == MIDI_SYSEX_START) {
        if (!app->sysex_in.active || app->sysex_in.port == port) {
            app->sysex_in.active = true;
            app->sysex_in.port = port;
            app->sysex_in.len = 0;
        }
    }
    if (!app->sysex_in.active || app->sysex_in.port != port) {
        return;
    }
    uint16_t n = app->sysex_in.len;
    if (n >= sizeof app->sysex_in.buf || (n < 4 && byte != k_head[n])) {
        app->sysex_in.active = false; /* not ours, or too long to be */
        return;
    }
    app->sysex_in.buf[app->sysex_in.len++] = byte;
    if (byte == MIDI_SYSEX_END) {
        app->sysex_in.active = false;
        if (app->sysex_in.len > 5 && app->sysex_in.buf[4] == SETTINGS_SYSEX_PATTERN) {
#ifndef MR_NO_PART_PATTERNS
            pattern_rx(app, app->sysex_in.buf, app->sysex_in.len);
#endif
            return;
        }
        if (app->sysex_in.len > 5 && app->sysex_in.buf[4] == SETTINGS_SYSEX_CHUNK) {
            settings_rx(app, app->sysex_in.buf, app->sysex_in.len);
            return;
        }
        app_config_t cfg = app->cfg;
        if (settings_from_sysex(&cfg, app->sysex_in.buf, app->sysex_in.len)) {
            app_apply_settings(app, &cfg);
            app->settings_applied++;
        }
    }
}

/* ---- config ------------------------------------------------------------- */

void app_default_config(const hal_t *hal, app_config_t *cfg)
{
    app_mask_t outs = 0;
    bool have_in = false;

    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        uint8_t caps = hal->port_caps(hal->ctx, p);
        cfg->route[p].out_mask = 0;
        cfg->route[p].chord_enabled = false;
        if (!have_in && (caps & HAL_PORT_CAN_IN)) {
            cfg->dir[p] = PORT_IN;
            cfg->route[p].chord_enabled = true;
            have_in = true;
        } else if (caps & HAL_PORT_CAN_OUT) {
            cfg->dir[p] = PORT_OUT;
            outs |= (app_mask_t)(1u << p);
        } else {
            cfg->dir[p] = PORT_OFF;
        }
    }
    cfg->clock_mode = CLOCK_THRU;
    cfg->clock_in_port = 0;
    cfg->clock_out_mask = outs;
    cfg->tempo_us_per_quarter = TRANSPORT_DEFAULT_US_PER_QUARTER;
    cfg->rec_source = APP_REC_KEYS;
    cfg->rec_split = APP_REC_SPLIT_DEFAULT;
    cfg->rec_auto = 0;
    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        if (cfg->dir[p] == PORT_IN) {
            /* A chord route's mask is Parts, not ports: drive all of them (the
             * destinations decide where each one sounds). */
            cfg->route[p].out_mask = (app_mask_t)((1u << CHORD_MAX_PARTS) - 1u);
        }
    }
    chord_default_config(&cfg->chord);
    app_default_dests(cfg);
}

/* Everything but the patterns (R9) and the armed port. */
static void init_runtime(app_t *app, const hal_t *hal, const app_config_t *cfg)
{
    app->hal = *hal;
    app->cfg = *cfg;
    transport_init(&app->transport, HAL_NOW(app));
    memset(&app->stats, 0, sizeof app->stats);
    app->in_count = 0;

    app_mask_t outs = 0;
    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        app->port_input[p] = -1;
        memset(&app->out[p], 0, sizeof app->out[p]);
        app->out[p].sysex_owner = NO_OWNER;

        uint8_t caps = app->hal.port_caps(app->hal.ctx, p);
        uint8_t dir = app->cfg.dir[p];
        bool ok = (dir == PORT_OFF) ||
                  (dir == PORT_IN && (caps & HAL_PORT_CAN_IN)) ||
                  (dir == PORT_OUT && (caps & HAL_PORT_CAN_OUT));
        if (ok && dir == PORT_IN && app->in_count == APP_MAX_INPUTS) {
            ok = false;
        }
        if (!ok) {
            app->stats.config_errors++;
            dir = PORT_OFF;
        }
        app->cfg.dir[p] = dir;

        if (dir == PORT_IN) {
            app_input_t *in = &app->in[app->in_count];
            in->app = app;
            in->port = p;
            midi_parser_init(&in->parser);
            app->port_input[p] = (int8_t)app->in_count++;
        } else if (dir == PORT_OUT) {
            outs |= (app_mask_t)(1u << p);
        }
    }

    /* Thru routes may only point at OUT ports (never at inputs, never at themselves);
     * a chord route's mask is parts. */
    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        app_route_t *r = &app->cfg.route[p];
        if (app->cfg.dir[p] != PORT_IN) {
            r->out_mask = 0;
            r->chord_enabled = false;
        } else if (!r->chord_enabled && (r->out_mask & (app_mask_t)~outs)) {
            app->stats.config_errors++;
            r->out_mask &= outs;
        }
    }

    /* Destinations: a real part, an OUT port, a channel, an octave in range. */
    uint8_t kept = 0;
    if (app->cfg.dest_count > APP_MAX_DESTS) {
        app->stats.config_errors++;
        app->cfg.dest_count = APP_MAX_DESTS;
    }
    for (uint8_t d = 0; d < app->cfg.dest_count; d++) {
        app_dest_t x = app->cfg.dest[d];
        if (x.part >= CHORD_MAX_PARTS || x.port >= APP_MAX_PORTS || !((outs >> x.port) & 1u) ||
            (x.channel > 15 && x.channel != APP_DEST_CH_PART) || x.octave < -APP_DEST_OCTAVE_MAX ||
            x.octave > APP_DEST_OCTAVE_MAX) {
            app->stats.config_errors++;
            continue;
        }
        app->cfg.dest[kept++] = x;
    }
    app->cfg.dest_count = kept;
    memset(app->dest_held, 0, sizeof app->dest_held);
    app->audible = app_audible_parts(&app->cfg);
    memset(app->part_vel, 100, sizeof app->part_vel);
    for (uint8_t d = 0; d < APP_MAX_DESTS; d++) {
        app->dest_ch[d] = 0;
        app->dest_bend[d] = APP_BEND_CENTRE;
        app->dest_bend_ch[d] = APP_BEND_NO_CHANNEL;
    }
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) bend_reset(&app->part_bend[p]);

    app->cfg.clock_out_mask &= outs;
    memset(&app->clock, 0, sizeof app->clock);
    app->sysex_in.active = false;
    if (app->cfg.tempo_us_per_quarter == 0) {
        app->cfg.tempo_us_per_quarter = TRANSPORT_DEFAULT_US_PER_QUARTER;
    }
    transport_set_tempo(&app->transport, HAL_NOW(app), app->cfg.tempo_us_per_quarter);

    /* Chord engines render one part per routed output port. */
    for (uint8_t i = 0; i < app->in_count; i++) {
        app_input_t *in = &app->in[i];
        chord_init(&in->chord, &app->cfg.chord, &app->transport, app->cfg.route[in->port].out_mask,
                   chord_emit, in);
#ifndef MR_NO_PART_PATTERNS
        chord_set_patterns(&in->chord, app->patterns);
#endif
    }
#ifndef MR_NO_PART_PATTERNS
    app->rec.state = APP_REC_IDLE; /* a recording in progress just ends */
    app->rec.scratch = false;
    app->rec.open_count = 0;
    if (app->rec.port >= CHORD_MAX_PARTS) app->rec.port = APP_NO_PART;
#endif
}

void app_init(app_t *app, const hal_t *hal, const app_config_t *cfg)
{
#ifndef MR_NO_PART_PATTERNS
    memset(app->patterns, 0, sizeof app->patterns);
    app->undo_port = APP_NO_PART;
    app->pattern_rev = 0;
    memset(&app->rec, 0, sizeof app->rec);
    app->rec.port = APP_NO_PART;
    app->pattern_rx.next = 0;
#endif
    app->settings_rx.next = 0;
    app->settings_rx.len = 0;
    app->patterns_applied = 0;
    init_runtime(app, hal, cfg);
}

void app_restart(app_t *app, const hal_t *hal, const app_config_t *cfg)
{
    app_config_t next = *cfg; /* `cfg` may point into app */
    transport_t tr = app->transport;
    init_runtime(app, hal, &next);
    app->transport = tr;
}

static void refresh_chords(app_t *app)
{
    for (uint8_t i = 0; i < app->in_count; i++) {
        app_input_t *in = &app->in[i];
        /* Mid-SysEx on this input: the next chord change picks the change up. */
        if (app->cfg.route[in->port].chord_enabled && !in->parser.in_sysex) {
            chord_refresh(&in->chord, HAL_NOW(app));
        }
    }
}

void app_set_ensemble(app_t *app, const chord_ensemble_t *ens)
{
    app->cfg.chord.ensemble = *ens;
    refresh_chords(app);
}

void app_set_part(app_t *app, uint8_t part_index, const chord_part_t *part)
{
    if (part_index >= CHORD_MAX_PARTS) {
        return;
    }
    app->cfg.chord.parts[part_index] = *part;
    refresh_chords(app);
    bend_update(app, NO_OWNER, part_index, false); /* vintage off: back to the player's bend */
}

void app_set_dests(app_t *app, const app_dest_t *dests, uint8_t count)
{
    app_config_t next = app->cfg;
    next.dest_count = count > APP_MAX_DESTS ? APP_MAX_DESTS : count;
    memcpy(next.dest, dests, next.dest_count * sizeof *dests);
    app_apply_settings(app, &next);
}

const app_config_t *app_config(const app_t *app) { return &app->cfg; }

void app_apply_settings(app_t *app, const app_config_t *cfg)
{
    app_config_t next = *cfg; /* `cfg` may point into app (app_init copies it) */
    for (uint8_t i = 0; i < app->in_count; i++) {
        chord_panic(&app->in[i].chord); /* note-offs for everything we're sounding */
    }
    bend_release(app, (app_mask_t)~0u, false); /* no drift left behind: the player's bend */
    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        /* Note-offs queued behind someone's SysEx: send now, app_init clears the queues. */
        app->out[p].sysex_owner = NO_OWNER;
        defer_flush(app, p);
    }
    uint16_t players[CHORD_MAX_PARTS];
    uint8_t chs[CHORD_MAX_PARTS];
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        players[p] = app->part_bend[p].player;
        chs[p] = app->part_bend[p].ch;
    }
    /* Same destinations: what each synth's bend is at carries over. */
    bool same_dests = next.dest_count == app->cfg.dest_count &&
                      memcmp(next.dest, app->cfg.dest, next.dest_count * sizeof next.dest[0]) == 0;
    uint16_t dest_bend[APP_MAX_DESTS];
    uint8_t dest_bend_ch[APP_MAX_DESTS];
    memcpy(dest_bend, app->dest_bend, sizeof dest_bend);
    memcpy(dest_bend_ch, app->dest_bend_ch, sizeof dest_bend_ch);
    transport_t tr = app->transport;
    app_clock_state_t clk = app->clock;
    uint8_t old_clock_mode = app->cfg.clock_mode;
    uint8_t old_clock_in = app->cfg.clock_in_port;
    uint32_t old_tempo = app->cfg.tempo_us_per_quarter;
    chord_shape_t memory = *app_memory(app);
    uint8_t applied = app->settings_applied;
    init_runtime(app, &app->hal, &next); /* patterns stay (R9) */
    app->transport = tr;
    if (app->cfg.clock_mode == old_clock_mode && app->cfg.clock_in_port == old_clock_in) {
        app->clock = clk;
    } else {
        uint32_t now = HAL_NOW(app);
        uint32_t ticks = transport_ticks(&app->transport, now);
        app->clock.was_playing = app->transport.playing;
        app->clock.next_tick = (ticks / CLOCK_TICKS_PER_CLOCK + 1u) * CLOCK_TICKS_PER_CLOCK;
        app->clock.pos = ticks;
    }
    bool apply_tempo = app->cfg.clock_mode == CLOCK_FOLLOW
                           ? (app->cfg.tempo_us_per_quarter != old_tempo && app->clock.count == 0)
                           : (app->cfg.tempo_us_per_quarter != old_tempo || old_clock_mode == CLOCK_FOLLOW);
    if (apply_tempo) {
        transport_set_tempo(&app->transport, HAL_NOW(app), app->cfg.tempo_us_per_quarter);
    }
    app_set_memory(app, &memory);
    app->settings_applied = applied;
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        /* The player's bend carries over; the drift restarts. */
        app->part_bend[p].player = players[p];
        app->part_bend[p].ch = chs[p];
    }
    if (same_dests) {
        memcpy(app->dest_bend, dest_bend, sizeof dest_bend);
        memcpy(app->dest_bend_ch, dest_bend_ch, sizeof dest_bend_ch);
    }
}

/* ---- runtime -------------------------------------------------------------- */

/* A channel message the chord engine listens to (its input channel filter). */
static bool chord_takes_channel(const app_t *app, const midi_msg_t *m)
{
    return midi_is_channel_msg(m->status) && (app->cfg.chord.in_channel == CHORD_CHANNEL_OMNI ||
                                              midi_channel(m->status) == app->cfg.chord.in_channel);
}

/* ---- patterns + recording (M13a) ------------------------------------------------ */
#ifndef MR_NO_PART_PATTERNS

#define BAR_TICKS (4u * TRANSPORT_PPQ)

static uint32_t now_tick(const app_t *app) { return transport_ticks(&app->transport, HAL_NOW(app)); }

static uint32_t part_rate(const chord_part_t *part)
{
    return chord_rate_ticks[part->rate < CHORD_NUM_RATES ? part->rate : CHORD_RATE_DEFAULT];
}

static uint32_t part_len(const chord_part_t *part)
{
    return part->pat_length < 1 ? 1u : part->pat_length > CHORD_PAT_MAX_STEPS ? CHORD_PAT_MAX_STEPS : part->pat_length;
}

static void patterns_changed(app_t *app, uint8_t port)
{
    app->pattern_rev++;
    for (uint8_t i = 0; i < app->in_count; i++) {
        chord_pattern_changed(&app->in[i].chord, port);
    }
}

static bool pattern_empty(const chord_pattern_t *pat)
{
    for (uint8_t i = 0; i < CHORD_PAT_MAX_STEPS; i++) {
        if (pat->steps[i].flags & CHORD_PAT_TRIG) return false;
    }
    return true;
}

static void hold_all(app_t *app, bool on)
{
    for (uint8_t i = 0; i < app->in_count; i++) {
        if (app->cfg.route[app->in[i].port].chord_enabled) chord_set_hold(&app->in[i].chord, on);
    }
}

static void save_undo(app_t *app, uint8_t port)
{
    app->undo = app->patterns[port];
    app->undo_port = port;
}

/* The chord engine recording looks at: the first chord input that feeds the armed port. */
static chord_engine_t *rec_engine(app_t *app)
{
    for (uint8_t i = 0; i < app->in_count; i++) {
        const app_route_t *r = &app->cfg.route[app->in[i].port];
        if (r->chord_enabled && app->rec.port < CHORD_MAX_PARTS && ((r->out_mask >> app->rec.port) & 1u)) {
            return &app->in[i].chord;
        }
    }
    return &app->in[0].chord;
}

static int32_t step_of(int64_t rel, int64_t rate)
{
    return (int32_t)(rel >= -rate / 2 ? (rel + rate / 2) / rate : -((-rel + rate / 2) / rate));
}

static bool rec_auto(const app_t *app) { return app->rec.autolen && app->rec.source != APP_REC_PART; }

/* Where the notes go: a scratch pattern (auto length, freeze: copied in at the end), else
 * the armed part's own. */
static chord_pattern_t *rec_target(app_t *app)
{
    return app->rec.scratch ? &app->rec.buf : &app->patterns[app->rec.port];
}

/* Steps the recording wraps at: the part's length, or (auto length) the most there are. */
static uint32_t rec_len(const app_t *app)
{
    return app->rec.scratch && rec_auto(app) ? CHORD_PAT_MAX_STEPS : part_len(&app->cfg.chord.parts[app->rec.port]);
}

/* Recording starts at `tick`: the pattern is replaced (freeze: at the end of the pass). */
static void rec_begin(app_t *app, uint32_t tick)
{
    uint8_t port = app->rec.port;
    bool freeze = app->rec.source == APP_REC_PART;
    app->rec.scratch = freeze || rec_auto(app);
    memset(&app->rec.buf, 0, sizeof app->rec.buf);
    if (!freeze) {
        /* (freeze: the part goes on playing what it has while its output is captured) */
        save_undo(app, port);
        memset(&app->patterns[port], 0, sizeof app->patterns[port]);
    }
    if (rec_auto(app)) {
        int64_t rate = part_rate(&app->cfg.chord.parts[port]);
        app->rec.first_k = step_of((int32_t)(tick - chord_part_origin(rec_engine(app), port)), rate);
    }
    app->rec.state = APP_REC_RECORDING;
    app->rec.start_tick = tick;
    for (uint8_t i = 0; i < app->in_count; i++) chord_set_phase_lock(&app->in[i].chord, true);
    patterns_changed(app, port);
}

/* A key's length (ticks) goes to its note in a sequence step, or to a rhythm trig. */
static void rec_set_len(chord_pat_step_t *s, uint8_t note, uint32_t len)
{
    uint16_t l = (uint16_t)(len < 1 ? 1 : len > 0xFFFFu ? 0xFFFFu : len);
    if (!(s->flags & CHORD_PAT_TRIG)) return;
    if (s->count == 0) {
        s->len = l;
        return;
    }
    for (uint8_t k = 0; k < s->count; k++) {
        if (s->notes[k].note == note) s->notes[k].len = l;
    }
}

/* Keys still held: their trigs get the length so far (never past the loop). */
static void rec_close_open(app_t *app, uint32_t tick)
{
    uint8_t port = app->rec.port;
    const chord_part_t *part = &app->cfg.chord.parts[port];
    uint32_t loop = part_rate(part) * rec_len(app);
    bool freeze = app->rec.source == APP_REC_PART;
    for (uint8_t i = 0; i < app->rec.open_count; i++) {
        uint32_t len = tick - app->rec.open[i].tick;
        rec_set_len(&rec_target(app)->steps[app->rec.open[i].step], app->rec.open[i].stored, len > loop ? loop : len);
        if (freeze) continue; /* the part's own notes: it ends them itself */
        chord_engine_t *e = &app->in[app->rec.open[i].in].chord;
        if (part->rhythm == CHORD_RHYTHM_SEQ) {
            chord_live_note_off(e, port, app->rec.open[i].note);
        } else {
            chord_live_release(e, port);
        }
    }
    app->rec.open_count = 0;
}

/* The end of a first pass recorded aside: auto length (rounded to bars, rotated so the
 * pass starts where it started) or freeze (the part becomes a Sequence of what it played). */
static void rec_finish_scratch(app_t *app, uint32_t tick)
{
    uint8_t port = app->rec.port;
    chord_part_t part = app->cfg.chord.parts[port];
    chord_pattern_t *pat = &app->patterns[port];
    app->rec.scratch = false;
    if (app->rec.source == APP_REC_PART) {
        save_undo(app, port);
        *pat = app->rec.buf;
        if (part.rhythm != CHORD_RHYTHM_SEQ) {
            part.rhythm = CHORD_RHYTHM_SEQ; /* it plays what it played, following the chords */
            app_set_part(app, port, &part);
            app->cfg_rev++;
        }
        return;
    }
    uint32_t rate = part_rate(&part);
    uint32_t bars = ((tick - app->rec.start_tick) + BAR_TICKS / 2u) / BAR_TICKS;
    uint32_t len = ((bars < 1u ? 1u : bars) * BAR_TICKS + rate / 2u) / rate;
    len = len < 1u ? 1u : len > CHORD_PAT_MAX_STEPS ? CHORD_PAT_MAX_STEPS : len;
    memset(pat->steps, 0, sizeof pat->steps);
    for (uint32_t i = 0; i < len; i++) {
        int32_t at = (int32_t)(((int64_t)app->rec.first_k + i) % (int64_t)len);
        pat->steps[at < 0 ? at + (int32_t)len : at] = app->rec.buf.steps[i];
    }
    pat->has_ref = app->rec.buf.has_ref;
    pat->ref_note = app->rec.buf.ref_note;
    pat->ref_key = app->rec.buf.ref_key;
    pat->ref_scale = app->rec.buf.ref_scale;
    if (part.pat_length != len) {
        app->cfg.chord.parts[port].pat_length = (uint8_t)len; /* the engines read it through the config */
        app->cfg_rev++;
    }
}

static void rec_stop(app_t *app, uint32_t tick)
{
    if (REC_STATE(app) == APP_REC_RECORDING || REC_STATE(app) == APP_REC_OVERDUB) {
        rec_close_open(app, tick);
        if (REC_STATE(app) == APP_REC_RECORDING && app->rec.scratch) rec_finish_scratch(app, tick);
        patterns_changed(app, app->rec.port);
    }
    app->rec.scratch = false;
    app->rec.state = APP_REC_IDLE;
    hold_all(app, false);
    for (uint8_t i = 0; i < app->in_count; i++) chord_set_phase_lock(&app->in[i].chord, false);
}

/* A note for the recorder (input index `in`): `key` as played, at tick t. `live`: the
 * armed part plays it now (a key); freeze captures the part's own notes (not live). */
static void rec_add(app_t *app, uint8_t in, uint8_t key, uint8_t vel, bool on, bool live, bool seq)
{
    uint8_t port = app->rec.port;
    const chord_part_t *part = &app->cfg.chord.parts[port];
    chord_engine_t *e = &app->in[in].chord;
    uint32_t t = now_tick(app);
    if (on) {
        if (REC_STATE(app) == APP_REC_CUED) {
            if (app->transport.playing) return; /* waiting for the bar */
            if (live) {
                for (uint8_t i = 0; i < app->in_count; i++) chord_resync(&app->in[i].chord, t); /* step 1 = this key */
            }
            rec_begin(app, t);
        }
        if (!live && (uint32_t)(t - app->rec.start_tick) >= part_rate(part) * rec_len(app)) {
            return; /* freeze: a note on the pass's end belongs to the next pass */
        }
        chord_pattern_t *pat = rec_target(app);
        uint32_t origin = chord_part_origin(e, port);
        int64_t rate = part_rate(part), len = rec_len(app);
        int64_t rel = (int32_t)(t - origin);
        int64_t k = step_of(rel, rate);
        uint8_t q = part->quantize > 100 ? 100 : part->quantize;
        int64_t micro = (rel - k * rate - (int64_t)chord_pat_swing(part, k)) * 128 / rate * (100 - q) / 100; /* vs the swung grid */
        micro = micro < CHORD_PAT_MICRO_MIN ? CHORD_PAT_MICRO_MIN : micro > CHORD_PAT_MICRO_MAX ? CHORD_PAT_MICRO_MAX : micro;
        int64_t idx = app->rec.scratch && rec_auto(app) ? k - app->rec.first_k : k;
        if (app->rec.scratch && rec_auto(app) && (idx < 0 || idx >= len)) idx = idx < 0 ? 0 : len - 1;
        uint8_t pos = (uint8_t)(((idx % len) + len) % len);
        chord_pat_step_t *s = &pat->steps[pos];
        uint8_t stored = key;
        if (!seq) {
            memset(s, 0, sizeof *s); /* rhythm: a trig replaces the step's */
            s->flags = CHORD_PAT_TRIG;
            s->vel = vel;
            s->micro = (int8_t)micro;
        } else {
            /* sequence: the note joins the step (the first one sets its timing); the
             * same pitch replaces itself; a full step drops it */
            if (!(s->flags & CHORD_PAT_TRIG)) {
                memset(s, 0, sizeof *s);
                s->flags = CHORD_PAT_TRIG;
                s->vel = CHORD_PAT_VEL_DEFAULT;
                s->micro = (int8_t)micro;
            }
            micro = s->micro;
            uint8_t root;
            bool have_root = chord_seq_root(e, &root);
            if (!pat->has_ref) {
                /* recorded against the harmony that's sounding, else the key's tonic at or
                 * below the note */
                if (!have_root) root = (uint8_t)(key - (key + 12u - app->cfg.chord.key % 12u) % 12u);
                pat->has_ref = 1;
                pat->ref_note = root;
                pat->ref_key = app->cfg.chord.key % 12u;
                pat->ref_scale = app->cfg.chord.scale;
            } else if (have_root && root != pat->ref_note &&
                       (part->seq_mode == CHORD_SEQ_CHROMATIC || part->seq_mode == CHORD_SEQ_IN_KEY)) {
                /* played over another chord (split, freeze): stored as it would be over the
                 * reference, so it follows the harmony like the rest (M13e) */
                int16_t back = chord_seq_transpose(part->seq_mode, key, root, app->cfg.chord.key % 12u,
                                                   app->cfg.chord.scale, pat->ref_note, pat->ref_key, pat->ref_scale);
                if (back >= 0) stored = (uint8_t)back;
            }
            uint8_t i = 0;
            while (i < s->count && s->notes[i].note != stored) i++;
            if (i == s->count) {
                if (s->count >= CHORD_MAX_VOICES) {
                    app->stats.rec_notes_dropped++;
                    return;
                }
                s->count++;
            }
            s->notes[i] = (chord_pat_note_t){stored, vel, 0};
        }
        if (app->rec.open_count < APP_REC_OPEN_MAX) {
            app->rec.open[app->rec.open_count].note = key;
            app->rec.open[app->rec.open_count].stored = stored;
            app->rec.open[app->rec.open_count].in = in;
            app->rec.open[app->rec.open_count].step = pos;
            app->rec.open[app->rec.open_count].tick = t;
            app->rec.open_count++;
        }
        if (live) {
            /* the armed part plays it now; its own replay of this trig is skipped this pass */
            uint32_t skip = origin + (uint32_t)(k * rate + micro * rate / 128);
            if (seq) {
                chord_live_note(e, port, key, vel, skip);
            } else {
                chord_live_trig(e, port, s->vel, skip);
            }
        }
        if (!app->rec.scratch) patterns_changed(app, port);
        return;
    }
    for (uint8_t i = 0; i < app->rec.open_count; i++) {
        if (app->rec.open[i].note != key || app->rec.open[i].in != in) continue;
        uint32_t loop = part_rate(part) * rec_len(app);
        uint32_t len = t - app->rec.open[i].tick;
        if (len > loop) len = loop;
        rec_set_len(&rec_target(app)->steps[app->rec.open[i].step], app->rec.open[i].stored, len);
        app->rec.open[i] = app->rec.open[--app->rec.open_count];
        if (live && seq) {
            chord_live_note_off(e, port, key);
        } else if (live) {
            chord_live_release(e, port);
        }
        if (!app->rec.scratch) patterns_changed(app, port);
        return;
    }
}

/* A key while cued / recording / overdubbing. */
static void rec_note(app_t *app, uint8_t in, const midi_msg_t *m)
{
    bool seq = app->cfg.chord.parts[app->rec.port].rhythm == CHORD_RHYTHM_SEQ;
    rec_add(app, in, m->data1, m->data2 ? m->data2 : 1, midi_is_note_on(m), true, seq);
}

static bool rec_taken(const app_t *app, uint8_t key)
{
    return (app->rec.taken[(key & 0x7Fu) >> 3] >> (key & 7u)) & 1u;
}

/* Is `key` (from input `in`) a key the recorder took (and so its key-up too)? */
static bool rec_has_open(const app_t *app, uint8_t in, uint8_t key)
{
    for (uint8_t i = 0; i < app->rec.open_count; i++) {
        if (app->rec.open[i].note == key && app->rec.open[i].in == in) return true;
    }
    return false;
}

/* Freeze (M13e): the armed part's own notes, as it plays them, go to the recorder (its
 * octave taken off: the Sequence it becomes puts it back). */
static void rec_freeze(app_t *app, const app_input_t *in, uint8_t part, const midi_msg_t *m)
{
    if (part != app->rec.port || app->rec.source != APP_REC_PART ||
        (REC_STATE(app) != APP_REC_CUED && REC_STATE(app) != APP_REC_RECORDING) ||
        !(midi_is_note_on(m) || midi_is_note_off(m))) {
        return;
    }
    int note = m->data1 - 12 * app->cfg.chord.parts[part].octave;
    if (note < 0 || note > MIDI_NOTE_COUNT - 1) return;
    rec_add(app, (uint8_t)(in - app->in), (uint8_t)note, m->data2 ? m->data2 : 1, midi_is_note_on(m), false, true);
}

static bool rec_listening(const app_t *app)
{
    return app->rec.port < CHORD_MAX_PARTS && REC_STATE(app) != APP_REC_IDLE;
}

/* Cued for the next bar, or the end of the first pass. */
static bool rec_due(const app_t *app, uint32_t *tick)
{
    if (REC_STATE(app) == APP_REC_CUED && app->transport.playing) {
        *tick = app->rec.start_tick;
        return true;
    }
    if (REC_STATE(app) == APP_REC_RECORDING) {
        const chord_part_t *part = &app->cfg.chord.parts[app->rec.port];
        *tick = app->rec.start_tick + part_rate(part) * rec_len(app); /* auto length: at most 64 steps */
        return true;
    }
    return false;
}

static void rec_tick(app_t *app)
{
    uint32_t t = now_tick(app), due;
    if (REC_STATE(app) == APP_REC_CUED && app->transport.playing &&
        (int32_t)(app->rec.start_tick - t) > (int32_t)BAR_TICKS) {
        app->rec.start_tick = (t + BAR_TICKS - 1u) / BAR_TICKS * BAR_TICKS; /* the transport jumped */
    }
    if (!rec_due(app, &due) || (int32_t)(t - due) < 0) return;
    if (REC_STATE(app) == APP_REC_CUED) {
        rec_begin(app, due);
    } else {
        rec_stop(app, due); /* one pass recorded: it plays from here */
    }
}

const chord_pattern_t *app_pattern(const app_t *app, uint8_t port)
{
    return &app->patterns[port < CHORD_MAX_PARTS ? port : 0];
}

void app_set_pattern(app_t *app, uint8_t port, const chord_pattern_t *pat)
{
    if (port >= CHORD_MAX_PARTS) return;
    app->patterns[port] = *pat;
    for (uint8_t i = 0; i < CHORD_PAT_MAX_STEPS; i++) {
        chord_pat_step_t *s = &app->patterns[port].steps[i];
        if (s->count > CHORD_MAX_VOICES) s->count = CHORD_MAX_VOICES;
        if (s->micro < CHORD_PAT_MICRO_MIN) s->micro = CHORD_PAT_MICRO_MIN;
        if (s->micro > CHORD_PAT_MICRO_MAX) s->micro = CHORD_PAT_MICRO_MAX;
    }
    patterns_changed(app, port);
}

void app_toggle_step(app_t *app, uint8_t port, uint8_t step)
{
    if (port >= CHORD_MAX_PARTS || step >= CHORD_PAT_MAX_STEPS) return;
    chord_pat_step_t *s = &app->patterns[port].steps[step];
    bool on = !(s->flags & CHORD_PAT_TRIG);
    memset(s, 0, sizeof *s);
    if (on) {
        s->flags = CHORD_PAT_TRIG;
        s->vel = CHORD_PAT_VEL_DEFAULT;
        if (app->cfg.chord.parts[port].rhythm == CHORD_RHYTHM_SEQ) {
            /* a sequence step: the reference note (the root, transposed with the harmony) */
            chord_pattern_t *pat = &app->patterns[port];
            if (!pat->has_ref) {
                pat->has_ref = 1;
                pat->ref_key = app->cfg.chord.key % 12u;
                pat->ref_scale = app->cfg.chord.scale;
                pat->ref_note = (uint8_t)(48u + pat->ref_key); /* the tonic from C3 up */
            }
            s->count = 1;
            s->notes[0] = (chord_pat_note_t){pat->ref_note, 100, 0};
        }
    }
    patterns_changed(app, port);
}

bool app_pattern_pos(const app_t *app, uint8_t port, uint8_t *step)
{
    for (uint8_t i = 0; i < app->in_count; i++) {
        if (app->cfg.route[app->in[i].port].chord_enabled && chord_pattern_pos(&app->in[i].chord, port, step)) {
            return true;
        }
    }
    return false;
}

uint32_t app_pattern_rev(const app_t *app) { return app->pattern_rev; }

void app_rec_arm(app_t *app, uint8_t port)
{
    if (port >= CHORD_MAX_PARTS) port = APP_NO_PART;
    if (port == app->rec.port) return;
    if (REC_STATE(app) != APP_REC_IDLE) rec_stop(app, now_tick(app));
    app->rec.port = port;
}

void app_rec_press(app_t *app)
{
    uint32_t t = now_tick(app);
    switch (REC_STATE(app)) {
    case APP_REC_IDLE:
        if (app->rec.port >= CHORD_MAX_PARTS) return;
        app->rec.source = app->cfg.rec_source < APP_REC_NUM_SOURCES ? app->cfg.rec_source : APP_REC_KEYS;
        app->rec.autolen = app->cfg.rec_auto != 0; /* both stay as they were until this take ends */
        if (app->rec.source == APP_REC_KEYS) hold_all(app, true); /* split, freeze: chords stay live */
        if (!pattern_empty(&app->patterns[app->rec.port])) {
            save_undo(app, app->rec.port);
            app->rec.state = APP_REC_OVERDUB; /* merges, right away */
        } else {
            app->rec.state = APP_REC_CUED;
            app->rec.start_tick = (t + BAR_TICKS - 1u) / BAR_TICKS * BAR_TICKS; /* next bar (if playing) */
            if (app->transport.playing && t % BAR_TICKS == 0) rec_begin(app, t);
        }
        break;
    case APP_REC_CUED:
        rec_stop(app, t); /* cancel */
        break;
    default:
        rec_stop(app, t);
        break;
    }
}

void app_rec_undo(app_t *app)
{
    if (app->undo_port >= CHORD_MAX_PARTS) return;
    if (REC_STATE(app) != APP_REC_IDLE) rec_stop(app, now_tick(app));
    chord_pattern_t tmp = app->patterns[app->undo_port];
    app->patterns[app->undo_port] = app->undo;
    app->undo = tmp; /* undo again = redo */
    patterns_changed(app, app->undo_port);
}

void app_rec_clear(app_t *app)
{
    uint8_t port = app->rec.port;
    if (port >= CHORD_MAX_PARTS) return;
    if (REC_STATE(app) != APP_REC_IDLE) rec_stop(app, now_tick(app));
    save_undo(app, port);
    memset(&app->patterns[port], 0, sizeof app->patterns[port]);
    patterns_changed(app, port);
}

app_rec_state_t app_rec_state(const app_t *app, uint8_t *armed_port)
{
    if (armed_port) *armed_port = app->rec.port;
    return (app_rec_state_t)REC_STATE(app);
}
#endif /* MR_NO_PART_PATTERNS */

void app_feed(app_t *app, uint8_t port, uint8_t byte)
{
    if (port >= APP_MAX_PORTS || app->port_input[port] < 0) {
        return;
    }
    app_input_t *in = &app->in[app->port_input[port]];
    const app_route_t *r = &app->cfg.route[port];
    bool was_in_sysex = in->parser.in_sysex;
    app->stats.rx_bytes++;

    midi_msg_t msg;
    switch (midi_parser_feed(&in->parser, byte, &msg)) {
    case MIDI_PARSE_MSG:
        if (is_clock_msg(msg.status)) {
            /* Clock / transport / song position: may drive our transport; passes
             * through (immediately, real-time) only to ports that want clock. */
            if (!clock_input(app, port, &msg)) {
                send_msg(app, port, (app_mask_t)(route_ports(app, r) & app->cfg.clock_out_mask), &msg);
            }
            break;
        }
#ifndef MR_NO_PART_PATTERNS
        if (r->chord_enabled && midi_is_note_off(&msg) && rec_taken(app, msg.data1)) {
            /* a key above the split went only to the recorder: so does its key-up, even
             * after the take ended (the chord engine never saw it go down) */
            app->rec.taken[msg.data1 >> 3] &= (uint8_t)~(1u << (msg.data1 & 7u));
            if (rec_listening(app) && rec_has_open(app, (uint8_t)app->port_input[port], msg.data1)) {
                rec_note(app, (uint8_t)app->port_input[port], &msg);
            }
            break;
        }
        if (r->chord_enabled && rec_listening(app) && ((r->out_mask >> app->rec.port) & 1u) &&
            (midi_is_note_on(&msg) || midi_is_note_off(&msg)) && chord_takes_channel(app, &msg)) {
            uint8_t idx = (uint8_t)app->port_input[port];
            if (app->rec.source == APP_REC_KEYS) {
                rec_note(app, idx, &msg); /* a trig; the engine holds its chord */
            } else if (app->rec.source == APP_REC_SPLIT && midi_is_note_on(&msg) && msg.data1 >= app->cfg.rec_split) {
                app->rec.taken[msg.data1 >> 3] |= (uint8_t)(1u << (msg.data1 & 7u));
                rec_note(app, idx, &msg); /* above the split: only the recorder hears it */
                break;
            }
        }
#endif
        if (r->chord_enabled && !midi_is_realtime(msg.status) &&
            chord_handle(&in->chord, &msg, HAL_NOW(app))) {
            break;
        }
        if (r->chord_enabled && chord_takes_channel(app, &msg)) {
            if (midi_type(msg.status) == MIDI_PITCH_BEND) {
                bend_from_player(app, port, r->out_mask, &msg); /* on the part channels, + drift */
                break;
            }
            if (midi_type(msg.status) == MIDI_CONTROL_CHANGE &&
                (msg.data1 == MIDI_CC_ALL_NOTES_OFF || msg.data1 == MIDI_CC_ALL_SOUND_OFF)) {
                send_to_parts(app, port, r->out_mask, &msg);
                bend_release(app, r->out_mask, true); /* panic: bends back to centre */
                break;
            }
        }
        if (r->chord_enabled) {
            send_to_parts(app, port, r->out_mask, &msg); /* every destination, once per (port, ch) */
        } else {
            send_msg(app, port, r->out_mask, &msg);
        }
        break;
    case MIDI_PARSE_SYSEX:
        send_sysex(app, port, route_ports(app, r), msg.status);
        sysex_capture(app, port, msg.status);
        break;
    case MIDI_PARSE_NONE:
        break;
    }

    if (was_in_sysex && !in->parser.in_sysex) {
        release_sysex(app, port);
    }
}

/* The part mixer changed (mute / solo, any way: a param, settings, the panel): parts that went
 * silent let go of what they hold at once; Hold parts that came back sound their chord again
 * (stepped ones come in on their next step). */
static void mix_tick(app_t *app)
{
    uint16_t now = app_audible_parts(&app->cfg), gone = app->audible & ~now, back = now & ~app->audible;
    if (!(gone | back)) return;
    for (uint8_t d = 0; d < app->cfg.dest_count; d++) {
        const app_dest_t *x = &app->cfg.dest[d];
        if (!((gone >> x->part) & 1u)) continue;
        for (uint8_t n = 0; n < MIDI_NOTE_COUNT; n++) {
            uint8_t bit = (uint8_t)(1u << (n & 7u));
            if (!(app->dest_held[d][n >> 3] & bit)) continue;
            app->dest_held[d][n >> 3] &= (uint8_t)~bit;
            if (held_elsewhere(app, d, x->port, app->dest_ch[d], n)) continue;
            midi_msg_t off = midi_note_off(app->dest_ch[d], n, 0);
            deliver_msg(app, NO_OWNER, x->port, &off);
        }
    }
    app->audible = now;
    for (uint8_t i = 0; i < app->in_count; i++) {
        const app_input_t *in = &app->in[i];
        if (!app->cfg.route[in->port].chord_enabled) continue;
        for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
            const chord_part_state_t *st = &in->chord.parts[p];
            if (!((back >> p) & 1u) || app->cfg.chord.parts[p].rhythm != CHORD_RHYTHM_HOLD) continue;
            for (uint8_t k = 0; k < st->count; k++) {
                midi_msg_t on = midi_note_on(st->channel, st->notes[k], app->part_vel[p]);
                dest_deliver(app, in->port, p, &on);
            }
        }
    }
}

void app_tick(app_t *app)
{
    uint32_t now = HAL_NOW(app);

    transport_tick(&app->transport, now);
    if (app->cfg.clock_mode == CLOCK_INTERNAL) {
        clock_tick(app, now);
    }

    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        app_output_t *o = &app->out[p];
        if (o->sysex_owner != NO_OWNER &&
            (uint32_t)(now - o->sysex_last_us) >= APP_SYSEX_TIMEOUT_MS * 1000u) {
            /* Stalled SysEx (cable pulled?): close it, ignore the rest of it. */
            uint8_t eox = MIDI_SYSEX_END;
            (void)HAL_WRITE(app, p, &eox, 1);
            o->sysex_reject |= (app_mask_t)(1u << o->sysex_owner);
            o->sysex_owner = NO_OWNER;
            app->stats.sysex_timeouts++;
        }
        if (o->sysex_owner == NO_OWNER && o->defer_count > 0) {
            defer_flush(app, p);
        }
    }

    for (uint8_t i = 0; i < app->in_count; i++) {
        app_input_t *in = &app->in[i];
        /* Our own SysEx in flight: injecting notes would corrupt it. Others'
         * SysEx is fine - chord output just gets deferred like anything else. */
        if (app->cfg.route[in->port].chord_enabled && !in->parser.in_sysex) {
            chord_tick(&in->chord, now);
        }
    }
    mix_tick(app);
    drift_tick(app, now);
#ifndef MR_NO_PART_PATTERNS
    rec_tick(app);
#endif
}

const app_stats_t *app_stats(const app_t *app) { return &app->stats; }

/* ---- time ------------------------------------------------------------------ */

static void note_earliest(bool *have, uint32_t *best, uint32_t now, uint32_t t)
{
    /* Compare relative to now so the µs wrap can't reorder deadlines. */
    if (!*have || (int32_t)(t - now) < (int32_t)(*best - now)) {
        *best = t;
        *have = true;
    }
}

bool app_next_due(const app_t *app, uint32_t *due_us)
{
    uint32_t now = HAL_NOW(app);
    bool have = false;
    uint32_t best = now;
    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        const app_output_t *o = &app->out[p];
        if (o->sysex_owner != NO_OWNER) {
            note_earliest(&have, &best, now, o->sysex_last_us + APP_SYSEX_TIMEOUT_MS * 1000u);
        } else if (o->defer_count > 0) {
            note_earliest(&have, &best, now, now); /* flush as soon as possible */
        }
    }
    for (uint8_t i = 0; i < app->in_count; i++) {
        const app_input_t *in = &app->in[i];
        uint32_t t;
        if (app->cfg.route[in->port].chord_enabled && chord_next_due(&in->chord, &t)) {
            note_earliest(&have, &best, now, t);
        }
    }
#ifndef MR_NO_PART_PATTERNS
    uint32_t rec_at;
    if (rec_due(app, &rec_at)) {
        note_earliest(&have, &best, now, transport_time_of(&app->transport, rec_at));
    }
#endif
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        if (drift_active(app, p)) {
            const app_bend_t *b = &app->part_bend[p];
            note_earliest(&have, &best, now, b->armed ? b->next_us : now);
        }
    }
    if (app->cfg.clock_mode == CLOCK_INTERNAL) {
        const transport_t *tr = &app->transport;
        if (tr->playing != app->clock.was_playing) {
            note_earliest(&have, &best, now, now); /* Start/Stop to send */
        } else if (tr->playing) {
            note_earliest(&have, &best, now, transport_time_of(tr, app->clock.next_tick));
        }
    }
    *due_us = best;
    return have;
}

void app_set_tempo(app_t *app, uint32_t us_per_quarter)
{
    transport_set_tempo(&app->transport, HAL_NOW(app), us_per_quarter);
}

void app_locate(app_t *app, uint32_t ticks, uint16_t frac16, bool playing)
{
    transport_locate(&app->transport, HAL_NOW(app), ticks, frac16, playing);
}

uint32_t app_tap_tempo(app_t *app)
{
    uint32_t now = HAL_NOW(app);
    uint8_t *n = &app->clock.tap_count;
    if (*n > 0 && (uint32_t)(now - app->clock.taps[*n - 1]) > 2000000u) {
        *n = 0; /* long gap: a new count-in */
    }
    if (*n == 4) {
        memmove(&app->clock.taps[0], &app->clock.taps[1], 3 * sizeof app->clock.taps[0]);
        *n = 3;
    }
    app->clock.taps[(*n)++] = now;
    if (*n >= 2) {
        uint32_t avg = (uint32_t)(now - app->clock.taps[0]) / (uint32_t)(*n - 1u);
        app->cfg.tempo_us_per_quarter = avg;
        transport_set_tempo(&app->transport, now, avg);
        app->cfg.tempo_us_per_quarter = app->transport.us_per_quarter; /* clamped */
    }
    return app->cfg.tempo_us_per_quarter;
}

const chord_harmony_t *app_harmony(const app_t *app) { return &app->in[0].chord.harmony; }
uint32_t app_harmony_rev(const app_t *app) { return app->in[0].chord.harmony_rev; }
uint32_t app_harmony_at_us(const app_t *app) { return app->in[0].chord.harmony_at_us; }

void app_set_song_harmony(app_t *app, const chord_harmony_t *h)
{
    uint32_t now = HAL_NOW(app);
    for (uint8_t i = 0; i < app->in_count; i++) {
        app_input_t *in = &app->in[i];
        if (app->cfg.route[in->port].chord_enabled) {
            chord_set_song_harmony(&in->chord, h, now);
        }
    }
    mix_tick(app);
}

void app_release_song(app_t *app)
{
    uint32_t now = HAL_NOW(app);
    for (uint8_t i = 0; i < app->in_count; i++) {
        app_input_t *in = &app->in[i];
        if (app->cfg.route[in->port].chord_enabled) {
            chord_release_song(&in->chord, now);
        }
    }
    mix_tick(app);
}

const chord_shape_t *app_memory(const app_t *app)
{
    return chord_memory(&app->in[0].chord);
}

void app_set_memory(app_t *app, const chord_shape_t *shape)
{
    for (uint8_t i = 0; i < app->in_count; i++) {
        chord_set_memory(&app->in[i].chord, shape);
    }
}

void app_set_fill(app_t *app, bool on)
{
    for (uint8_t i = 0; i < app->in_count; i++) {
        chord_set_fill(&app->in[i].chord, on);
    }
}

void app_set_playing(app_t *app, bool playing)
{
    transport_set_playing(&app->transport, playing);
}

const transport_t *app_transport(const app_t *app) { return &app->transport; }
