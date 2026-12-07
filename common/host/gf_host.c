#include "gf_host.h"

#include <math.h>
#include <string.h>

#include "gf_midi.h"
#include "params.h" /* midi-ranger's table */


void gf_host_ranger_default_dests(app_config_t *cfg)
{
    cfg->dest_count = 1;
    cfg->dest[0] = (app_dest_t){0, 1, 0, 0}; /* Part 1 -> port 1, channel 1 */
}

uint8_t gf_host_ranger_default(uint16_t mr_id)
{
    uint8_t inst = 0;
    const param_desc_t *d = param_find(mr_id, &inst);
    if (!d) return 0;
    if (d == param_by_key("part.rhythm") && inst == 0) return CHORD_RHYTHM_UP;
    return param_default(d, inst);
}

static void apply_ranger_defaults(gf_host_t *h)
{
    app_config_t c;
    memset(&c, 0, sizeof c);
    gf_host_ranger_default_dests(&c);
    mr_plugin_set_dests(&h->mr, c.dest, c.dest_count);
    const param_desc_t *rhythm = param_by_key("part.rhythm");
    mr_plugin_set_param(&h->mr, rhythm->id, gf_host_ranger_default(rhythm->id));
}

void gf_host_init(gf_host_t *h, const synth_engine_t *eng, void *st, uint32_t sample_rate)
{
    memset(h, 0, sizeof *h);
    h->eng = eng;
    h->st = st;
    h->sample_rate = sample_rate;
    eng->init(st, (float)sample_rate);
    mr_plugin_init(&h->mr, sample_rate);
    apply_ranger_defaults(h);
    for (uint8_t p = 0; p < GF_PARTS; p++) h->channel[p] = p;
    h->on = gf_param_by_key(eng->params, "part.on");
}

void gf_host_set_sample_rate(gf_host_t *h, uint32_t sample_rate)
{
    const gf_param_table_t *t = h->eng->params;
    uint16_t n = t->id_end < GF_HOST_MAX_ENGINE_IDS ? t->id_end : GF_HOST_MAX_ENGINE_IDS;
    for (uint16_t id = 0; id < n; id++) h->carry[id] = h->eng->get_param(h->st, id);
    h->eng->init(h->st, (float)sample_rate);
    for (uint16_t id = 0; id < n; id++) {
        if (gf_param_find(t, id, NULL)) h->eng->set_param(h->st, id, h->carry[id]);
    }
    mr_plugin_set_sample_rate(&h->mr, sample_rate);
    h->sample_rate = sample_rate;
}

void gf_host_audio_in(gf_host_t *h, const float *const *in, uint32_t frames)
{
    if (h->eng->audio_in) h->eng->audio_in(h->st, in, in ? frames : 0);
}

void gf_host_audio_out(gf_host_t *h, float *const *out, uint32_t frames)
{
    if (h->eng->audio_out) h->eng->audio_out(h->st, out, out ? frames : 0);
}

void gf_host_panic(gf_host_t *h, bool hard)
{
    h->eng->all_off(h->st, hard);
    mr_plugin_panic(&h->mr);
}

void gf_host_set_param(gf_host_t *h, uint16_t id, float plain)
{
    uint8_t inst = 0;
    const gf_param_t *d = gf_param_find(&gf_host_params, id, &inst);
    if (!d) return;
    float v = gf_param_clamp(d, plain);
    switch (d->slot) {
    case GF_HOST_EDIT_PART: {
        uint8_t part = (uint8_t)v;
        h->edit_part = part; /* the part being edited (the keys play every enabled part) */
        const param_desc_t *e = param_by_key("edit.part"); /* midi-ranger records the part being edited */
        mr_plugin_set_param(&h->mr, e->id, h->edit_part);
        break;
    }
    case GF_HOST_RANGER:
        if ((v >= 0.5f) != h->ranger) {
            h->ranger = v >= 0.5f;
            gf_host_panic(h, false); /* notes started one way end; nothing hangs */
        }
        break;
    case GF_HOST_INPUT:
        if ((uint8_t)v != h->input) {
            gf_host_panic(h, false); /* notes started one way end */
            memset(h->held, 0, sizeof h->held);
            h->pedal = h->bent = 0;
            h->input = (uint8_t)v;
        }
        break;
    case GF_HOST_CHANNEL:
        if (h->channel[inst] != (uint8_t)v) {
            h->eng->cc(h->st, inst, 123, 0); /* the part's notes came from the old channel */
            h->channel[inst] = (uint8_t)v;
        }
        break;
    default: break;
    }
}

float gf_host_get_param(const gf_host_t *h, uint16_t id)
{
    uint8_t inst = 0;
    const gf_param_t *d = gf_param_find(&gf_host_params, id, &inst);
    if (!d) return 0;
    switch (d->slot) {
    case GF_HOST_EDIT_PART: return h->edit_part;
    case GF_HOST_RANGER: return h->ranger ? 1.f : 0.f;
    case GF_HOST_CHANNEL: return h->channel[inst];
    case GF_HOST_INPUT: return h->input;
    default: return 0;
    }
}

static void to_part(gf_host_t *h, uint8_t p, uint8_t status, uint8_t d1, uint8_t d2)
{
    gf_midi_to_part(h->eng, h->st, p, status, d1, d2);
}

/* One MIDI message to every part listening on its channel. */
static void dispatch(gf_host_t *h, const mr_plugin_event_t *e)
{
    gf_midi_dispatch(h->eng, h->st, h->channel, e->data, e->len);
    h->events_engine++;
}

/* The parts the keys play directly this block: enabled, and (Ranger on) not fed by the arp, i.e.
 * no midi-ranger destination on port 1 (the synth) and the part's channel. */
static uint16_t direct_parts(gf_host_t *h)
{
    uint16_t m = 0;
    for (uint8_t p = 0; p < GF_PARTS; p++)
        if (!h->on || h->eng->get_param(h->st, (uint16_t)(h->on->id + p)) >= 0.5f) m |= (uint16_t)(1u << p);
    if (h->ranger) {
        uint8_t n = 0;
        const app_dest_t *d = mr_plugin_dests(&h->mr, &n);
        for (uint8_t i = 0; i < n; i++) {
            if (d[i].port != 1) continue;
            uint8_t ch = d[i].channel == APP_DEST_CH_PART ? d[i].part : d[i].channel;
            for (uint8_t p = 0; p < GF_PARTS; p++)
                if (h->channel[p] == ch) m &= (uint16_t)~(1u << p);
        }
    }
    return m;
}

/* The direct parts changed: the ones that left let go of the pedal and bend (their held notes
 * keep going: note-offs find them), so nothing on them hangs. */
static void update_direct(gf_host_t *h)
{
    uint16_t now = direct_parts(h), left = (uint16_t)(h->direct & ~now);
    for (uint8_t p = 0; p < GF_PARTS; p++) {
        if (!((left >> p) & 1u)) continue;
        if ((h->pedal >> p) & 1u) h->eng->cc(h->st, p, 64, 0);
        if ((h->bent >> p) & 1u) h->eng->bend(h->st, p, 0);
    }
    h->pedal &= now;
    h->bent &= now;
    h->direct = now;
}

static void each_part(gf_host_t *h, uint16_t parts, uint8_t status, uint8_t d1, uint8_t d2)
{
    for (uint8_t p = 0; p < GF_PARTS; p++)
        if ((parts >> p) & 1u) to_part(h, p, status, d1, d2);
}

/* The keys, to the direct parts (Layer: all of them; Channels: those on the message's channel).
 * Note-offs, pedal-ups and bend-centres also go wherever their note-on / pedal / bend went. */
static void dispatch_keys(gf_host_t *h, const mr_plugin_event_t *e)
{
    if (e->len < 1 || e->data[0] < 0x80 || e->data[0] >= 0xF0) return;
    uint8_t status = e->data[0] & 0xF0, ch = e->data[0] & 0x0F;
    uint8_t d1 = e->len > 1 ? e->data[1] & 0x7F : 0, d2 = e->len > 2 ? e->data[2] & 0x7F : 0;
    if (status == 0x90 && d2 == 0) status = 0x80;
    uint16_t to = h->direct;
    if (h->input == GF_INPUT_CHANNELS)
        for (uint8_t p = 0; p < GF_PARTS; p++)
            if (h->channel[p] != ch) to &= (uint16_t)~(1u << p);
    if (status == 0x90) {
        uint16_t old = (uint16_t)(h->held[ch][d1] & ~to); /* the key again, and a part left since */
        if (old) each_part(h, old, 0x80, d1, 0);
        h->held[ch][d1] = to;
    } else if (status == 0x80) {
        to |= h->held[ch][d1];
        h->held[ch][d1] = 0;
    } else if (status == 0xB0 && d1 == 64) {
        if (d2 >= 64) h->pedal |= to;
        else to |= h->pedal, h->pedal = 0;
    } else if (status == 0xE0) {
        if (((int)d2 << 7 | d1) != 8192) h->bent |= to;
        else to |= h->bent, h->bent = 0;
    } else if (status == 0xB0 && (d1 == 120 || d1 == 123)) {
        memset(h->held, 0, sizeof h->held); /* all notes off: forget them everywhere */
        to = 0xFFFF;
    }
    each_part(h, to, status, d1, d2);
    h->events_engine++;
}

/* midi-ranger's transport (the host's timeline while it plays, free-running at its tempo
 * otherwise) -> the engine's clock, at the start of this block. midi-ranger has run the block,
 * so its time is the block's end: step back by the block's length. */
static void send_clock(gf_host_t *h, uint32_t frames)
{
    const transport_t *t = &h->mr.app.transport;
    if (h->eng->transport) h->eng->transport(h->st, t->playing);
    if (!h->eng->clock || !h->sample_rate) return;
    double qps = 1e6 / (double)(t->us_per_quarter ? t->us_per_quarter : 500000u);
    /* to the microsecond, not the whole tick: a sequencing engine places hits by it */
    uint32_t upq = t->us_per_quarter ? t->us_per_quarter : 500000u;
    double ticks = fmod((double)t->anchor_ticks, GF_BEAT_WRAP * TRANSPORT_PPQ) +
                   ((double)(uint32_t)(h->mr.now_us - t->anchor_us) * TRANSPORT_PPQ + (double)t->frac) / upq;
    double end = fmod(ticks / TRANSPORT_PPQ, GF_BEAT_WRAP);
    double beats = fmod(end - (double)frames / h->sample_rate * qps + GF_BEAT_WRAP, GF_BEAT_WRAP);
    h->eng->clock(h->st, (float)beats, (float)qps);
}

uint32_t gf_host_render_split(gf_host_t *h, const mr_plugin_event_t *mr_ev, uint32_t n_mr,
                              const mr_plugin_event_t *key_ev, uint32_t n_key, float *l, float *r,
                              uint32_t frames, mr_plugin_event_t *out, uint32_t max_out)
{
    uint32_t n_out = 0;
    update_direct(h);
    send_clock(h, frames);
    /* Two streams, merged by offset (at a tie, midi-ranger's first): midi-ranger's output (port 1
     * plays the arp's parts) and the keys (the direct parts: every enabled part with the ranger
     * off, the ones the arp doesn't feed with it on). */
    uint32_t done = 0, i = 0, k = 0;
    while (i < n_mr || k < n_key) {
        bool ranger = k >= n_key || (i < n_mr && mr_ev[i].offset <= key_ev[k].offset);
        const mr_plugin_event_t *e = ranger ? &mr_ev[i++] : &key_ev[k++];
        uint32_t at = e->offset < frames ? e->offset : (frames ? frames - 1 : 0);
        if (at > done) {
            h->eng->render(h->st, l + done, r + done, at - done);
            done = at;
        }
        if (ranger) {
            if (out && n_out < max_out) out[n_out++] = *e;
            if (e->port == 0) dispatch(h, e);
        } else {
            dispatch_keys(h, e);
        }
    }
    if (frames > done) h->eng->render(h->st, l + done, r + done, frames - done);
    if (h->eng->midi_out) { /* the engine's own MIDI (a sequencer's external tracks), by offset */
        uint32_t now = 0, n = h->eng->midi_out(h->st, h->eng_out, GF_HOST_MAX_EVENTS, &now);
        uint32_t start = now - frames;
        for (uint32_t q = 0; q < n && out && n_out < max_out; q++) {
            const gf_engine_midi_t *g = &h->eng_out[q];
            uint32_t at = g->time - start;
            mr_plugin_event_t ev = {at < frames ? at : (frames ? frames - 1 : 0), g->len,
                                    {g->data[0], g->data[1], g->data[2]}, g->port};
            uint32_t j = n_out++;
            for (; j > 0 && out[j - 1].offset > ev.offset; j--) out[j] = out[j - 1]; /* stable */
            out[j] = ev;
        }
    }
    return n_out;
}

uint32_t gf_host_process_midi(gf_host_t *h, const mr_plugin_event_t *in, uint32_t n_in, float *l, float *r,
                              uint32_t frames, mr_plugin_event_t *out, uint32_t max_out)
{
    h->events_in += n_in;
    /* midi-ranger runs either way: it keeps time, and with the ranger off it still sends the
     * note-offs of a panic. Off, it gets no input. */
    uint32_t m = mr_plugin_process(&h->mr, h->ranger ? in : NULL, h->ranger ? n_in : 0, frames, h->mr_out,
                                   GF_HOST_MAX_EVENTS);
    return gf_host_render_split(h, h->mr_out, m, in, n_in, l, r, frames, out, max_out);
}

void gf_host_process(gf_host_t *h, const mr_plugin_event_t *in, uint32_t n_in, float *l, float *r,
                     uint32_t frames)
{
    (void)gf_host_process_midi(h, in, n_in, l, r, frames, NULL, 0);
}
