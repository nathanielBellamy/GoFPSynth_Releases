#include "mr_plugin.h"

#include <string.h>

/* ---- the core's view of the plugin (hal_t) ------------------------------ */

static uint8_t plug_caps(void *ctx, uint8_t port)
{
    (void)ctx;
    return port == 0 ? HAL_PORT_CAN_IN : port <= MR_PLUGIN_OUTS ? HAL_PORT_CAN_OUT : 0;
}

static uint32_t plug_now_us(void *ctx)
{
    return ((const mr_plugin_t *)ctx)->now_us;
}

static bool is_sounding(const mr_plugin_t *p, uint8_t out, uint8_t status, uint8_t note)
{
    return (p->sounding[out][midi_channel(status)][(note & 0x7Fu) >> 3] >> (note & 7u)) & 1u;
}

static void track(mr_plugin_t *p, uint8_t out, uint8_t status, uint8_t note, uint8_t vel)
{
    uint8_t ch = midi_channel(status);
    uint8_t bit = (uint8_t)(1u << (note & 7u));
    uint8_t *slot = &p->sounding[out][ch][(note & 0x7Fu) >> 3];
    if (midi_type(status) == MIDI_NOTE_ON && vel > 0) {
        *slot |= bit;
    } else if (midi_type(status) == MIDI_NOTE_ON || midi_type(status) == MIDI_NOTE_OFF) {
        *slot &= (uint8_t)~bit;
    }
}

static bool emit(mr_plugin_t *p, uint8_t out, const uint8_t *data, uint8_t len)
{
    if (p->out_count >= p->out_max) {
        p->stats.out_overflow++;
        return false;
    }
    mr_plugin_event_t *e = &p->out[p->out_count++];
    e->offset = p->cur_offset;
    e->len = len;
    e->port = out;
    memset(e->data, 0, sizeof e->data);
    memcpy(e->data, data, len);
    p->stats.events_out++;
    return true;
}

static bool plug_write(void *ctx, uint8_t port, const uint8_t *data, uint8_t len)
{
    mr_plugin_t *p = ctx;
    if (port == 0 || port > MR_PLUGIN_OUTS || len == 0 || len > 3) {
        return false;
    }
    uint8_t out = (uint8_t)(port - 1u);
    if (!midi_is_channel_msg(data[0])) {
        /* SysEx bytes, clock, transport: a VST3 MIDI output can't carry them.
         * Accept (so the core doesn't stall or retry) and count. */
        p->stats.dropped_system++;
        return true;
    }
    uint8_t msg[3] = {0, 0, 0};
    memcpy(msg, data, len); /* the destination set its channel */
    bool is_off = midi_type(msg[0]) == MIDI_NOTE_OFF || (midi_type(msg[0]) == MIDI_NOTE_ON && msg[2] == 0);
    if (is_off && !is_sounding(p, out, msg[0], msg[1])) {
        /* Only ever turn off what we turned on (e.g. a key released after a
         * panic already silenced it). */
        p->stats.stray_note_offs++;
        return true;
    }
    if (!emit(p, out, msg, len)) {
        return false;
    }
    track(p, out, msg[0], msg[1], msg[2]);
    if (midi_type(msg[0]) == MIDI_PITCH_BEND) {
        uint16_t bit = (uint16_t)(1u << midi_channel(msg[0]));
        bool centre = msg[1] == (APP_BEND_CENTRE & 0x7Fu) && msg[2] == (APP_BEND_CENTRE >> 7);
        p->bent[out] = (uint16_t)(centre ? p->bent[out] & ~bit : p->bent[out] | bit);
    }
    return true;
}

static hal_t plug_hal(mr_plugin_t *p)
{
    hal_t h = {p, plug_caps, plug_now_us, plug_write};
    return h;
}

/* ---- config ------------------------------------------------------------- */

/* Recording follows the part being edited. */
static void rec_arm_edit_part(mr_plugin_t *p) { app_rec_arm(&p->app, p->edit_part); }

static void reconfigure(mr_plugin_t *p)
{
    hal_t h = plug_hal(p);
    app_restart(&p->app, &h, &p->cfg); /* recorded patterns stay */
    rec_arm_edit_part(p);
}

void mr_plugin_default_dests(app_config_t *cfg)
{
    /* Part 1 -> Out 1 ch 1, Part 2 -> Out 1 ch 2. Not all 16: a synth listening on every
     * channel would get 16 stacked chords. More come from the destination grid. */
    cfg->dest_count = MR_PLUGIN_DEFAULT_DESTS;
    for (uint8_t i = 0; i < MR_PLUGIN_DEFAULT_DESTS; i++) {
        cfg->dest[i] = (app_dest_t){i, 1, i, 0};
    }
}

/* The plug-in's config: port 0 IN drives all 16 parts; the defaults' destinations. */
static void plugin_config(const hal_t *h, app_config_t *cfg)
{
    app_default_config(h, cfg); /* chords on, ports 1..8 OUT */
    cfg->route[0].out_mask = (app_mask_t)((1u << PARAM_PARTS) - 1u);
    mr_plugin_default_dests(cfg);
}

void mr_plugin_init(mr_plugin_t *p, uint32_t sample_rate)
{
    memset(p, 0, sizeof *p);
    p->sample_rate = sample_rate >= 1000u ? sample_rate : 1000u;
    hal_t h = plug_hal(p);
    plugin_config(&h, &p->cfg);
    app_init(&p->app, &h, &p->cfg);
    rec_arm_edit_part(p); /* editing part 1 */
}

void mr_plugin_set_sample_rate(mr_plugin_t *p, uint32_t sample_rate)
{
    if (sample_rate < 1000u) {
        sample_rate = 1000u;
    }
    if (sample_rate == p->sample_rate) {
        return;
    }
    /* Keep the core's µs clock continuous across the change. */
    uint64_t us = p->sample_pos * 1000000u / p->sample_rate;
    p->sample_rate = sample_rate;
    p->sample_pos = (us * sample_rate + 999999u) / 1000000u;
}

void mr_plugin_panic(mr_plugin_t *p)
{
    p->panic_pending = true;
    hal_t h = plug_hal(p);
    app_restart(&p->app, &h, &p->cfg); /* forget held keys and chord state (patterns stay) */
}

void mr_plugin_set_chords(mr_plugin_t *p, bool enabled)
{
    if (p->cfg.route[0].chord_enabled == enabled) {
        return;
    }
    mr_plugin_panic(p);
    p->cfg.route[0].chord_enabled = enabled;
    reconfigure(p);
}

void mr_plugin_set_dests(mr_plugin_t *p, const app_dest_t *dests, uint8_t count)
{
    if (count > APP_MAX_DESTS) count = APP_MAX_DESTS;
    if (count == p->cfg.dest_count && memcmp(p->cfg.dest, dests, count * sizeof *dests) == 0) {
        return;
    }
    p->cfg.dest_count = count;
    memcpy(p->cfg.dest, dests, count * sizeof *dests);
    p->dests_dirty = true; /* releases notes: emits, so next block */
}

const app_dest_t *mr_plugin_dests(const mr_plugin_t *p, uint8_t *count)
{
    if (count) *count = p->cfg.dest_count;
    return p->cfg.dest;
}

void mr_plugin_set_settle_ms(mr_plugin_t *p, uint8_t settle_ms)
{
    /* Safe to change live: the chord engines read it through a pointer into
     * the core's in-effect config, so held keys aren't disturbed. */
    p->cfg.chord.settle_ms = settle_ms;
    p->app.cfg.chord.settle_ms = settle_ms;
}

void mr_plugin_set_part(mr_plugin_t *p, uint8_t part_index, const chord_part_t *part)
{
    if (part_index >= PARAM_PARTS || memcmp(&p->cfg.chord.parts[part_index], part, sizeof *part) == 0) {
        return;
    }
    /* Re-voicing emits notes, which needs process()'s output buffer: apply at
     * the start of the next block (offset 0). */
    p->cfg.chord.parts[part_index] = *part;
    p->parts_dirty |= (app_mask_t)(1u << part_index);
}

void mr_plugin_set_ensemble(mr_plugin_t *p, const chord_ensemble_t *ens)
{
    if (memcmp(&p->cfg.chord.ensemble, ens, sizeof *ens) == 0) {
        return;
    }
    p->cfg.chord.ensemble = *ens;
    p->ensemble_dirty = true;
}

const chord_shape_t *mr_plugin_memory(const mr_plugin_t *p)
{
    return app_memory(&p->app);
}

void mr_plugin_set_memory(mr_plugin_t *p, const chord_shape_t *shape)
{
    p->memory_in = *shape;
    p->memory_dirty = true;
}

void mr_plugin_set_latch(mr_plugin_t *p, bool latch)
{
    /* Live, like settle: the engines read the in-effect config. Turning it off
     * releases a latched chord on the next tick. */
    p->cfg.chord.latch = p->app.cfg.chord.latch = latch ? 1u : 0u;
}

const chord_ensemble_t *mr_plugin_ensemble(const mr_plugin_t *p)
{
    return &p->cfg.chord.ensemble;
}

const chord_part_t *mr_plugin_part(const mr_plugin_t *p, uint8_t part_index)
{
    return &p->cfg.chord.parts[part_index < PARAM_PARTS ? part_index : 0];
}

void mr_plugin_set_detection(mr_plugin_t *p, uint8_t mode, uint8_t key, uint8_t scale)
{
    /* Like settle: the engines read the in-effect config through a pointer. */
    p->cfg.chord.mode = p->app.cfg.chord.mode = mode < CHORD_NUM_MODES ? mode : CHORD_MODE_CASIO;
    p->cfg.chord.key = p->app.cfg.chord.key = (uint8_t)(key % 12u);
    p->cfg.chord.scale = p->app.cfg.chord.scale = scale < CHORD_NUM_SCALES ? scale : CHORD_SCALE_MAJOR;
}

void mr_plugin_set_reach(mr_plugin_t *p, uint8_t reach)
{
    p->cfg.chord.reach = p->app.cfg.chord.reach = reach < CHORD_NUM_REACHES ? reach : CHORD_REACH_OFF;
}

void mr_plugin_set_param(mr_plugin_t *p, uint16_t id, uint8_t index)
{
    uint8_t inst = 0;
    const param_desc_t *d = param_find(id, &inst);
    if (!d) {
        return;
    }
    if (index >= d->count) {
        index = (uint8_t)(d->count - 1u);
    }
    switch (d->apply) {
    case PARAM_APPLY_PLATFORM:
        if (d == param_by_key("fill")) {
            app_set_fill(&p->app, index != 0);
        } else if (d == param_by_key("edit.part")) {
            /* Recording follows the part being edited (a recording in progress on
             * another part stops). */
            p->edit_part = index;
            p->rec_arm_dirty = true;
        } else {
            uint8_t bit = d == param_by_key("rec") ? 1u : d == param_by_key("rec.undo") ? 2u
                        : d == param_by_key("rec.clear") ? 4u : 0u;
            if (bit && index && !(p->rec_buttons & bit)) p->rec_actions |= bit; /* pressed */
            p->rec_buttons = (uint8_t)(index ? p->rec_buttons | bit : p->rec_buttons & ~bit);
        }
        break; /* bypass, panic: the shell's */
    case PARAM_APPLY_LIVE:
        /* The engines read the in-effect config through a pointer: set both copies. */
        param_set(d, &p->cfg, inst, index);
        param_set(d, &p->app.cfg, inst, index);
        break;
    case PARAM_APPLY_PART: {
        app_config_t next = p->cfg;
        param_set(d, &next, inst, index);
        mr_plugin_set_part(p, inst, &next.chord.parts[inst]);
        break;
    }
    case PARAM_APPLY_ENSEMBLE: {
        app_config_t next = p->cfg;
        param_set(d, &next, inst, index);
        mr_plugin_set_ensemble(p, &next.chord.ensemble);
        break;
    }
    default: { /* routing: release everything, then restart */
        app_config_t next = p->cfg;
        param_set(d, &next, inst, index);
        if (memcmp(&next, &p->cfg, sizeof next) != 0) {
            mr_plugin_panic(p);
            p->cfg = next;
            reconfigure(p);
        }
        break;
    }
    }
}

uint8_t mr_plugin_get_param(const mr_plugin_t *p, uint16_t id)
{
    uint8_t inst = 0;
    const param_desc_t *d = param_find(id, &inst);
    if (!d) {
        return 0;
    }
    if (d->apply != PARAM_APPLY_PLATFORM) {
        return param_get(d, &p->cfg, inst);
    }
    if (d == param_by_key("edit.part")) {
        return p->edit_part;
    }
    return 0;
}

void mr_plugin_board_config(app_config_t *cfg, const uint8_t *values, size_t n, const app_dest_t *dests,
                            uint8_t dest_count)
{
    hal_t h = {NULL, plug_caps, NULL, NULL}; /* the board: port 0 IN, DIN outs 1..8 */
    memset(cfg, 0, sizeof *cfg);
    plugin_config(&h, cfg);
    cfg->clock_mode = CLOCK_FOLLOW; /* hardware follows external MIDI clock on port 0 */
    cfg->clock_in_port = 0;
    for (size_t i = 0; i < param_count(); i++) {
        const param_desc_t *d = param_at(i);
        if (d->apply == PARAM_APPLY_PLATFORM) continue;
        for (uint8_t inst = 0; inst < param_instances(d); inst++) {
            uint16_t id = (uint16_t)(d->id + inst);
            param_set(d, cfg, inst, id < n ? values[id] : param_default(d, inst));
        }
    }
    cfg->dest_count = dest_count > APP_MAX_DESTS ? APP_MAX_DESTS : dest_count;
    memcpy(cfg->dest, dests, cfg->dest_count * sizeof *dests);
}

uint32_t mr_plugin_sounding_count(const mr_plugin_t *p)
{
    uint32_t n = 0;
    for (int o = 0; o < MR_PLUGIN_OUTS; o++) {
        for (int ch = 0; ch < 16; ch++) {
            for (int i = 0; i < MIDI_NOTE_COUNT / 8; i++) {
                for (uint8_t b = p->sounding[o][ch][i]; b; b &= (uint8_t)(b - 1u)) {
                    n++;
                }
            }
        }
    }
    return n;
}

/* ---- processing --------------------------------------------------------- */

/* Note-offs for everything we're sounding. Leaves the rest pending if the
 * host buffer fills up. */
static void flush_panic(mr_plugin_t *p)
{
    for (uint8_t o = 0; o < MR_PLUGIN_OUTS; o++) {
        for (uint8_t ch = 0; ch < 16; ch++) {
            for (uint8_t note = 0; note < MIDI_NOTE_COUNT; note++) {
                uint8_t bit = (uint8_t)(1u << (note & 7u));
                if (!(p->sounding[o][ch][note >> 3] & bit)) {
                    continue;
                }
                const uint8_t off[3] = {(uint8_t)(MIDI_NOTE_OFF | ch), note, 0};
                if (!emit(p, o, off, 3)) {
                    return; /* still pending */
                }
                p->sounding[o][ch][note >> 3] &= (uint8_t)~bit;
            }
        }
        for (uint8_t ch = 0; ch < 16; ch++) {
            if (!((p->bent[o] >> ch) & 1u)) {
                continue;
            }
            const uint8_t centre[3] = {(uint8_t)(MIDI_PITCH_BEND | ch), APP_BEND_CENTRE & 0x7Fu, APP_BEND_CENTRE >> 7};
            if (!emit(p, o, centre, 3)) {
                return;
            }
            p->bent[o] &= (uint16_t)~(1u << ch);
        }
    }
    p->panic_pending = false;
}

static void feed_event(mr_plugin_t *p, const mr_plugin_event_t *e)
{
    p->stats.events_in++;
    uint8_t len = e->len <= 3 ? e->len : 3;
    for (uint8_t i = 0; i < len; i++) {
        app_feed(&p->app, 0, e->data[i]);
    }
}

/* Core time at a sample position: floor(sample * 1e6 / rate), as a wrapping uint32. */
static uint32_t us_at(const mr_plugin_t *p, uint64_t sample)
{
    return (uint32_t)(sample * 1000000u / p->sample_rate);
}

/* First sample (absolute) at which the core's clock reaches `due`. */
static uint64_t sample_at(const mr_plugin_t *p, uint64_t now_sample, uint32_t due)
{
    int32_t ahead = (int32_t)(due - us_at(p, now_sample)); /* wrap-safe */
    if (ahead <= 0) {
        return now_sample;
    }
    uint64_t due64 = now_sample * 1000000u / p->sample_rate + (uint64_t)ahead;
    return (due64 * p->sample_rate + 999999u) / 1000000u; /* ceil */
}

void mr_plugin_set_transport(mr_plugin_t *p, uint32_t us_per_quarter, bool has_position,
                             uint32_t ticks, uint16_t frac16, bool playing)
{
    p->transport_pending = true;
    p->host_us_per_quarter = us_per_quarter;
    p->host_has_position = has_position;
    p->host_ticks = ticks;
    p->host_frac16 = frac16;
    p->host_playing = playing;
}

void mr_plugin_sync_transport(mr_plugin_t *p)
{
    p->now_us = us_at(p, p->sample_pos);
    if (!p->transport_pending) return;
    p->transport_pending = false;
    app_set_tempo(&p->app, p->host_us_per_quarter);
    if (p->host_has_position && p->host_playing) {
        app_locate(&p->app, p->host_ticks, p->host_frac16, true);
    } else {
        app_set_playing(&p->app, p->host_playing && !p->host_has_position);
    }
}

void mr_plugin_bind_out(mr_plugin_t *p, uint32_t offset, mr_plugin_event_t *out, uint32_t count, uint32_t max_out)
{
    p->now_us = us_at(p, p->sample_pos);
    p->cur_offset = offset;
    p->out = out;
    p->out_count = count;
    p->out_max = max_out;
}

uint32_t mr_plugin_unbind_out(mr_plugin_t *p)
{
    uint32_t n = p->out_count;
    p->out = NULL;
    p->out_max = 0;
    return n;
}

uint32_t mr_plugin_now_us(const mr_plugin_t *p)
{
    return us_at(p, p->sample_pos);
}

void mr_plugin_apply_pending(mr_plugin_t *p)
{
    mr_plugin_sync_transport(p);
    if (p->panic_pending) {
        flush_panic(p);
    }
    if (p->memory_dirty) {
        p->memory_dirty = false;
        app_set_memory(&p->app, &p->memory_in);
    }
    if (p->ensemble_dirty) {
        p->ensemble_dirty = false;
        app_set_ensemble(&p->app, &p->cfg.chord.ensemble);
    }
    if (p->dests_dirty) {
        p->dests_dirty = false;
        app_set_dests(&p->app, p->cfg.dest, p->cfg.dest_count); /* releases notes on the old ones */
    }
    for (uint8_t part = 0; p->parts_dirty && part < PARAM_PARTS; part++) {
        if ((p->parts_dirty >> part) & 1u) {
            p->parts_dirty &= (app_mask_t)~(1u << part);
            app_set_part(&p->app, part, &p->cfg.chord.parts[part]);
        }
    }
    if (p->rec_arm_dirty) {
        p->rec_arm_dirty = false;
        rec_arm_edit_part(p);
    }
    if (p->rec_actions) {
        uint8_t a = p->rec_actions;
        p->rec_actions = 0;
        if (a & 1u) app_rec_press(&p->app);
        if (a & 2u) app_rec_undo(&p->app);
        if (a & 4u) app_rec_clear(&p->app);
    }
}

uint32_t mr_plugin_process(mr_plugin_t *p, const mr_plugin_event_t *in, uint32_t n_in,
                           uint32_t n_samples, mr_plugin_event_t *out, uint32_t max_out)
{
    p->out = out;
    p->out_max = max_out;
    p->out_count = 0;
    p->cur_offset = 0;

    const uint64_t start = p->sample_pos;
    const uint32_t last = n_samples ? n_samples - 1u : 0u;
    p->now_us = us_at(p, start);

    mr_plugin_apply_pending(p);

    /* Run the core at each input event and each deadline it reports. */
    uint32_t i = 0;
    uint32_t pos = 0;
    for (;;) {
        p->now_us = us_at(p, start + pos);
        p->cur_offset = pos;
        app_tick(&p->app); /* anything due at or before now */

        while (i < n_in && (in[i].offset <= last ? in[i].offset : last) <= pos) {
            feed_event(p, &in[i++]);
        }

        uint32_t next = n_samples;
        if (i < n_in) {
            uint32_t off = in[i].offset <= last ? in[i].offset : last;
            next = off < next ? off : next;
        }
        uint32_t due;
        if (app_next_due(&p->app, &due)) {
            uint64_t at = sample_at(p, start + pos, due) - start;
            if (at <= pos) {
                at = pos + 1u; /* due now but not cleared by this tick: try the next sample */
            }
            next = at < next ? (uint32_t)at : next;
        }
        if (next >= n_samples) {
            break;
        }
        pos = next;
    }

    if (p->app.cfg_rev != p->cfg_rev_seen) {
        /* settings the core changed itself (M13e): parts are the only ones so far */
        p->cfg_rev_seen = p->app.cfg_rev;
        for (uint8_t part = 0; part < PARAM_PARTS; part++) p->cfg.chord.parts[part] = p->app.cfg.chord.parts[part];
        p->params_changed = true;
    }
    p->sample_pos += n_samples;
    p->now_us = us_at(p, p->sample_pos);
    p->out = NULL;
    p->out_max = 0; /* anything emitted outside process() is refused, not written to NULL */
    return p->out_count;
}

/* ---- patterns (M13) ------------------------------------------------------- */

const chord_pattern_t *mr_plugin_pattern(const mr_plugin_t *p, uint8_t part_index)
{
    return app_pattern(&p->app, part_index);
}

void mr_plugin_set_pattern(mr_plugin_t *p, uint8_t part_index, const chord_pattern_t *pat)
{
    app_set_pattern(&p->app, part_index, pat);
}

void mr_plugin_toggle_step(mr_plugin_t *p, uint8_t part_index, uint8_t step)
{
    app_toggle_step(&p->app, part_index, step);
}

void mr_plugin_set_step_field(mr_plugin_t *p, uint8_t part_index, uint8_t step, uint8_t field, uint8_t index)
{
    app_set_step_field(&p->app, part_index, step, field, index);
}

uint32_t mr_plugin_pattern_rev(const mr_plugin_t *p)
{
    return app_pattern_rev(&p->app);
}

bool mr_plugin_pattern_pos(const mr_plugin_t *p, uint8_t part_index, uint8_t *step)
{
    return app_pattern_pos(&p->app, part_index, step);
}

app_rec_state_t mr_plugin_rec_state(const mr_plugin_t *p, int *armed_part)
{
    uint8_t part = APP_NO_PART;
    app_rec_state_t st = app_rec_state(&p->app, &part);
    if (armed_part) *armed_part = part < PARAM_PARTS ? part : -1;
    return st;
}
