#include "mr_scene_plugin.h"

#include <string.h>

static void capture_plug(const mr_plugin_t *p, mr_scene_t *dst)
{
    dst->cfg = p->cfg;
    dst->memory = *mr_plugin_memory(p);
    for (uint8_t i = 0; i < CHORD_MAX_PARTS; i++) {
        dst->patterns[i] = *mr_plugin_pattern(p, i);
    }
    dst->used = 1;
}

static void apply_plug(mr_plugin_t *p, const mr_scene_t *src)
{
    /* Keep the plugin's own physical port wiring (port 0 IN, ports 1..8 OUT) and apply all
     * musical settings, destinations, chord memory, and patterns cleanly. mr_plugin_panic
     * restarts p->app with the new p->cfg and flushes old notes at offset 0 of the next block. */
    uint8_t dir[APP_MAX_PORTS];
    app_mask_t out_mask = p->cfg.route[0].out_mask;
    memcpy(dir, p->cfg.dir, sizeof dir);
    p->cfg = src->cfg;
    memcpy(p->cfg.dir, dir, sizeof dir);
    p->cfg.route[0].out_mask = out_mask;
    mr_plugin_panic(p);
    p->parts_dirty = 0;
    p->dests_dirty = false;
    p->ensemble_dirty = false;
    mr_plugin_set_memory(p, &src->memory);
    app_set_memory(&p->app, &src->memory);
    for (uint8_t i = 0; i < CHORD_MAX_PARTS; i++) {
        mr_plugin_set_pattern(p, i, &src->patterns[i]);
    }
    p->cfg_rev_seen = p->app.cfg_rev;
}

static uint8_t side_slot(const mr_scene_plugin_t *sp, uint8_t side)
{
    return side == 0 ? sp->scene_a : sp->scene_b;
}

static void autosave_side(mr_scene_plugin_t *sp, uint8_t side)
{
    capture_plug(&sp->plug[side], &sp->slots[side_slot(sp, side)]);
}

/* ---- Song Engine host callbacks -------------------------------------------- */

static void sp_song_set_harmony(void *ctx, const chord_harmony_t *h)
{
    mr_scene_plugin_t *sp = ctx;
    app_set_song_harmony(&sp->plug[0].app, h);
    app_set_song_harmony(&sp->plug[1].app, h);
}

static void sp_song_release_harmony(void *ctx)
{
    mr_scene_plugin_t *sp = ctx;
    app_release_song(&sp->plug[0].app);
    app_release_song(&sp->plug[1].app);
}

static uint8_t sp_song_get_param(void *ctx, uint16_t id)
{
    mr_scene_plugin_t *sp = ctx;
    return mr_plugin_get_param(&sp->plug[sp->edit_side], id);
}

/* Locks go to both scenes' engines only (app_set_param), never to plug[side].cfg: the
 * plug-in's config stays the Base Rig, which is what gets saved and restored. */
static void sp_song_set_param(void *ctx, uint16_t id, uint8_t val)
{
    mr_scene_plugin_t *sp = ctx;
    for (uint8_t side = 0; side < 2; side++) {
        app_t *app = &sp->plug[side].app;
        if (app_get_param(app, id) != val) app_set_param(app, id, val); /* (re-voices the part) */
    }
}

/* Each scene goes back to its own Base Rig value (Scene A and B may differ). */
static void sp_song_restore_param(void *ctx, uint16_t id, uint8_t base)
{
    mr_scene_plugin_t *sp = ctx;
    (void)base;
    for (uint8_t side = 0; side < 2; side++) {
        app_t *app = &sp->plug[side].app;
        uint8_t v = mr_plugin_get_param(&sp->plug[side], id);
        if (app_get_param(app, id) != v) app_set_param(app, id, v);
    }
}

void mr_scene_plugin_init(mr_scene_plugin_t *sp, mr_scene_t *slots, uint32_t sample_rate)
{
    memset(sp, 0, sizeof *sp);
    sp->slots = slots;
    mr_plugin_init(&sp->plug[0], sample_rate);
    mr_plugin_init(&sp->plug[1], sample_rate);
    mr_scene_mix_init(&sp->mix, false);
    mr_scene_t def;
    capture_plug(&sp->plug[0], &def);
    for (uint8_t i = 0; i < MR_SCENE_COUNT; i++) {
        sp->slots[i] = def;
        sp->slots[i].used = (i == 0);
    }
    sp->scene_a = 0;
    sp->scene_b = 1;
    sp->edit_side = 0;
    sp->xfade = 0;
    sp->pat_rev_seen[0] = mr_plugin_pattern_rev(&sp->plug[0]);
    sp->pat_rev_seen[1] = mr_plugin_pattern_rev(&sp->plug[1]);

    mr_song_host_t sh = {
        .ctx = sp,
        .set_harmony = sp_song_set_harmony,
        .release_harmony = sp_song_release_harmony,
        .get_param = sp_song_get_param,
        .set_param = sp_song_set_param,
        .set_drum_mute = NULL,
        .restore_param = sp_song_restore_param,
    };
    mr_song_init(&sp->song, &sh);
}

void mr_scene_plugin_set_sample_rate(mr_scene_plugin_t *sp, uint32_t sample_rate)
{
    mr_plugin_set_sample_rate(&sp->plug[0], sample_rate);
    mr_plugin_set_sample_rate(&sp->plug[1], sample_rate);
}

void mr_scene_plugin_set_transport(mr_scene_plugin_t *sp, uint32_t us_per_quarter, bool has_position,
                                   uint32_t ticks, uint16_t frac16, bool playing)
{
    mr_plugin_set_transport(&sp->plug[0], us_per_quarter, has_position, ticks, frac16, playing);
    mr_plugin_set_transport(&sp->plug[1], us_per_quarter, has_position, ticks, frac16, playing);
}

void mr_scene_plugin_set_xfade(mr_scene_plugin_t *sp, uint16_t xfade)
{
    if (xfade > MR_SCENE_XFADE_MAX) xfade = MR_SCENE_XFADE_MAX;
    sp->xfade = xfade;
    mr_scene_mix_set_xfade(&sp->mix, xfade);
}

void mr_scene_plugin_select(mr_scene_plugin_t *sp, uint8_t side, uint8_t slot)
{
    if (side > 1u || slot >= MR_SCENE_COUNT) return;
    if (side_slot(sp, side) == slot) return;
    autosave_side(sp, side);
    if (side == 0) sp->scene_a = slot;
    else sp->scene_b = slot;
    sp->flush_mask |= (uint8_t)(1u << side);
    sp->retrigger |= (uint8_t)(1u << side);
    apply_plug(&sp->plug[side], &sp->slots[slot]);
    sp->pat_rev_seen[side] = mr_plugin_pattern_rev(&sp->plug[side]);
    if (sp->song.playing_active) mr_song_engine_reset(&sp->song); /* the scene was rebuilt */
}

void mr_scene_plugin_set_edit(mr_scene_plugin_t *sp, uint8_t side)
{
    side = side ? 1u : 0u;
    if (sp->edit_side == side) return;
    autosave_side(sp, sp->edit_side);
    sp->edit_side = side;
}

void mr_scene_plugin_copy(mr_scene_plugin_t *sp, uint8_t from_side, uint8_t to_side)
{
    from_side = from_side ? 1u : 0u;
    to_side = to_side ? 1u : 0u;
    autosave_side(sp, from_side);
    uint8_t src_slot = side_slot(sp, from_side);
    uint8_t dst_slot = side_slot(sp, to_side);
    sp->slots[dst_slot] = sp->slots[src_slot];
    sp->slots[dst_slot].used = 1;
    if (from_side != to_side) {
        sp->flush_mask |= (uint8_t)(1u << to_side);
        sp->retrigger |= (uint8_t)(1u << to_side);
        apply_plug(&sp->plug[to_side], &sp->slots[dst_slot]);
        sp->pat_rev_seen[to_side] = mr_plugin_pattern_rev(&sp->plug[to_side]);
        if (sp->song.playing_active) mr_song_engine_reset(&sp->song);
    }
}

void mr_scene_plugin_load_slot(mr_scene_plugin_t *sp, uint8_t slot, const mr_scene_t *src)
{
    if (slot >= MR_SCENE_COUNT || !src) return;
    sp->slots[slot] = *src;
    sp->slots[slot].used = 1;
    for (uint8_t side = 0; side < 2; side++) {
        if (side_slot(sp, side) == slot) {
            sp->flush_mask |= (uint8_t)(1u << side);
            sp->retrigger |= (uint8_t)(1u << side);
            apply_plug(&sp->plug[side], &sp->slots[slot]);
            sp->pat_rev_seen[side] = mr_plugin_pattern_rev(&sp->plug[side]);
        }
    }
    if (sp->song.playing_active) mr_song_engine_reset(&sp->song); /* the scene was rebuilt */
}

void mr_scene_plugin_save_slot(mr_scene_plugin_t *sp, uint8_t slot, mr_scene_t *dst)
{
    if (slot >= MR_SCENE_COUNT || !dst) return;
    for (uint8_t side = 0; side < 2; side++) {
        if (side_slot(sp, side) == slot) autosave_side(sp, side);
    }
    *dst = sp->slots[slot];
}

mr_plugin_t *mr_scene_plugin_active(mr_scene_plugin_t *sp) { return &sp->plug[sp->edit_side]; }
const mr_plugin_t *mr_scene_plugin_active_c(const mr_scene_plugin_t *sp) { return &sp->plug[sp->edit_side]; }
uint8_t mr_scene_plugin_active_slot(const mr_scene_plugin_t *sp) { return side_slot(sp, sp->edit_side); }

static bool shared_slot(const mr_scene_plugin_t *sp) { return sp->scene_a == sp->scene_b; }

void mr_scene_plugin_set_param(mr_scene_plugin_t *sp, uint16_t id, uint8_t index)
{
    if (mr_song_plock_intercept(&sp->song, id, index)) {
        return; /* recorded as Live P-Lock without mutating Base Rig / Scene slots */
    }
    mr_plugin_set_param(&sp->plug[sp->edit_side], id, index);
    if (shared_slot(sp)) mr_plugin_set_param(&sp->plug[sp->edit_side ^ 1u], id, index);
    autosave_side(sp, sp->edit_side);
    /* A part / ensemble edit re-applies the whole part from the Base Rig at the next block,
     * wiping any lock on it: send the locks again right after (mr_plugin_apply_pending runs
     * before the song tick in process). */
    mr_song_relock(&sp->song);
}

uint8_t mr_scene_plugin_get_param(const mr_scene_plugin_t *sp, uint16_t id)
{
    return mr_plugin_get_param(&sp->plug[sp->edit_side], id);
}

void mr_scene_plugin_set_dests(mr_scene_plugin_t *sp, const app_dest_t *dests, uint8_t count)
{
    mr_plugin_set_dests(&sp->plug[sp->edit_side], dests, count);
    if (shared_slot(sp)) mr_plugin_set_dests(&sp->plug[sp->edit_side ^ 1u], dests, count);
    autosave_side(sp, sp->edit_side);
}

void mr_scene_plugin_set_memory(mr_scene_plugin_t *sp, const chord_shape_t *shape)
{
    mr_plugin_set_memory(&sp->plug[sp->edit_side], shape);
    if (shared_slot(sp)) mr_plugin_set_memory(&sp->plug[sp->edit_side ^ 1u], shape);
    autosave_side(sp, sp->edit_side);
}

void mr_scene_plugin_set_pattern(mr_scene_plugin_t *sp, uint8_t part_index, const chord_pattern_t *pat)
{
    mr_plugin_set_pattern(&sp->plug[sp->edit_side], part_index, pat);
    if (shared_slot(sp)) mr_plugin_set_pattern(&sp->plug[sp->edit_side ^ 1u], part_index, pat);
    autosave_side(sp, sp->edit_side);
}

void mr_scene_plugin_toggle_step(mr_scene_plugin_t *sp, uint8_t part_index, uint8_t step)
{
    mr_plugin_toggle_step(&sp->plug[sp->edit_side], part_index, step);
    if (shared_slot(sp)) mr_plugin_toggle_step(&sp->plug[sp->edit_side ^ 1u], part_index, step);
    autosave_side(sp, sp->edit_side);
}

void mr_scene_plugin_set_step_field(mr_scene_plugin_t *sp, uint8_t part_index, uint8_t step, uint8_t field,
                                    uint8_t index)
{
    mr_plugin_set_step_field(&sp->plug[sp->edit_side], part_index, step, field, index);
    if (shared_slot(sp)) mr_plugin_set_step_field(&sp->plug[sp->edit_side ^ 1u], part_index, step, field, index);
    autosave_side(sp, sp->edit_side);
}

void mr_scene_plugin_panic(mr_scene_plugin_t *sp)
{
    mr_song_stop(&sp->song);
    mr_plugin_panic(&sp->plug[0]);
    mr_plugin_panic(&sp->plug[1]);
    sp->flush_mask = 0x03u;
    sp->retrigger = 0;
    sp->solo_was_active = false;
    memset(sp->in_held, 0, sizeof sp->in_held);
    memset(sp->solo_held, 0, sizeof sp->solo_held);
}

/* ---- Solo Thru routing & sample-accurate processing ------------------------ */

typedef struct {
    mr_plugin_event_t *out;
    uint32_t max_out;
    uint32_t count;
} flush_ctx_t;

static void flush_emit(void *ctx, uint8_t port, const uint8_t *data, uint8_t len)
{
    flush_ctx_t *f = ctx;
    if (f->count >= f->max_out || len > 3) return;
    mr_plugin_event_t *ev = &f->out[f->count++];
    ev->offset = 0;
    ev->len = len;
    ev->port = port;
    memcpy(ev->data, data, len);
}

static void solo_flush(mr_scene_plugin_t *sp, uint32_t offset, uint32_t *n_solo)
{
    for (uint8_t o = 0; o < MR_PLUGIN_OUTS; o++) {
        for (uint8_t ch = 0; ch < 16; ch++) {
            for (uint8_t note = 0; note < MIDI_NOTE_COUNT; note++) {
                uint8_t bit = (uint8_t)(1u << (note & 7u));
                if (!(sp->solo_held[o][ch][note >> 3] & bit)) continue;
                sp->solo_held[o][ch][note >> 3] &= (uint8_t)~bit;
                if (*n_solo < MR_SCENE_PLUG_EVENTS) {
                    mr_plugin_event_t *ev = &sp->solo_out[(*n_solo)++];
                    ev->offset = offset;
                    ev->len = 3;
                    ev->port = o;
                    ev->data[0] = (uint8_t)(MIDI_NOTE_OFF | ch);
                    ev->data[1] = note;
                    ev->data[2] = 0;
                }
            }
        }
    }
}

static void solo_forward(mr_scene_plugin_t *sp, const mr_plugin_event_t *in_ev, uint32_t offset, uint32_t *n_solo)
{
    uint8_t port = sp->song.bank.solo_port;
    if (port < 1u || port > MR_PLUGIN_OUTS || in_ev->len == 0 || !midi_is_channel_msg(in_ev->data[0])) {
        return;
    }
    uint8_t o = (uint8_t)(port - 1u);
    uint8_t ch = sp->song.bank.solo_ch & 0x0Fu;
    uint8_t st = in_ev->data[0] & 0xF0u;
    if (in_ev->len >= 3) {
        uint8_t note = in_ev->data[1] & 0x7Fu;
        uint8_t bit = (uint8_t)(1u << (note & 7u));
        if (st == MIDI_NOTE_ON && in_ev->data[2] > 0) {
            sp->solo_held[o][ch][note >> 3] |= bit;
        } else if (st == MIDI_NOTE_OFF || (st == MIDI_NOTE_ON && in_ev->data[2] == 0)) {
            sp->solo_held[o][ch][note >> 3] &= (uint8_t)~bit;
        } else if (st == MIDI_CONTROL_CHANGE &&
                   (in_ev->data[1] == MIDI_CC_ALL_NOTES_OFF || in_ev->data[1] == MIDI_CC_ALL_SOUND_OFF)) {
            memset(sp->solo_held[o][ch], 0, sizeof sp->solo_held[o][ch]);
        }
    }
    if (*n_solo < MR_SCENE_PLUG_EVENTS) {
        mr_plugin_event_t *ev = &sp->solo_out[(*n_solo)++];
        ev->offset = offset;
        ev->len = in_ev->len;
        ev->port = o;
        ev->data[0] = (uint8_t)(st | ch);
        ev->data[1] = in_ev->data[1];
        ev->data[2] = in_ev->data[2];
    }
}

static uint32_t sample_of_due(const mr_plugin_t *p, uint32_t slice_start, uint32_t due_us)
{
    uint32_t now = mr_plugin_now_us(p);
    int32_t ahead = (int32_t)(due_us - now);
    if (ahead <= 0) return slice_start;
    uint64_t delta = ((uint64_t)(uint32_t)ahead * p->sample_rate + 999999u) / 1000000u;
    return slice_start + (uint32_t)delta;
}

uint32_t mr_scene_plugin_process(mr_scene_plugin_t *sp, const mr_plugin_event_t *in, uint32_t n_in,
                                 uint32_t n_samples, mr_plugin_event_t *out, uint32_t max_out)
{
    flush_ctx_t fc = {out, max_out, 0};
    for (uint8_t side = 0; side < 2; side++) {
        if ((sp->flush_mask >> side) & 1u) {
            mr_scene_mix_flush_side(&sp->mix, side, flush_emit, &fc);
        }
    }
    sp->flush_mask = 0;

    uint32_t n_out[2] = {0, 0};
    uint32_t n_solo = 0;
    const uint32_t last = n_samples ? n_samples - 1u : 0u;
    uint32_t in_idx = 0;
    uint32_t slice_start = 0;

    do {
        /* Tick Song Engine at slice_start with both sides' output buffers bound. The block's
         * pending edits go first, so locks the song sends are not overwritten by them. */
        mr_plugin_bind_out(&sp->plug[0], slice_start, sp->tmp[0], n_out[0], MR_SCENE_PLUG_EVENTS);
        mr_plugin_bind_out(&sp->plug[1], slice_start, sp->tmp[1], n_out[1], MR_SCENE_PLUG_EVENTS);
        if (slice_start == 0) {
            mr_plugin_apply_pending(&sp->plug[0]);
            mr_plugin_apply_pending(&sp->plug[1]);
        }
        mr_song_tick(&sp->song, app_transport(&sp->plug[0].app), mr_plugin_now_us(&sp->plug[0]));
        n_out[0] = mr_plugin_unbind_out(&sp->plug[0]);
        n_out[1] = mr_plugin_unbind_out(&sp->plug[1]);

        bool solo = mr_song_is_solo_active(&sp->song);
        uint32_t n_release = 0; /* keys the scenes still hold as Solo Thru takes the keyboard */
        if (solo != sp->solo_was_active) {
            if (!solo) {
                solo_flush(sp, slice_start, &n_solo);
            } else {
                /* Release them in the chord engines now: their key-ups go to Solo Thru, and
                 * a key still "down" would come back as a chord when the song stops. */
                for (uint8_t ch = 0; ch < 16; ch++) {
                    for (uint8_t note = 0; note < MIDI_NOTE_COUNT && n_release < MR_SCENE_PLUG_EVENTS; note++) {
                        if (!sp->in_held[ch][note]) continue;
                        mr_plugin_event_t *ev = &sp->rein[n_release++];
                        ev->offset = 0;
                        ev->len = 3;
                        ev->port = 0;
                        ev->data[0] = (uint8_t)(MIDI_NOTE_OFF | ch);
                        ev->data[1] = note;
                        ev->data[2] = 0;
                    }
                }
                memset(sp->in_held, 0, sizeof sp->in_held);
                sp->retrigger = 0;
            }
            sp->solo_was_active = solo;
        }

        uint32_t slice_end = n_samples;
        uint32_t due_us = 0;
        if (n_samples > 0 &&
            mr_song_next_due(&sp->song, app_transport(&sp->plug[0].app), mr_plugin_now_us(&sp->plug[0]), &due_us)) {
            uint32_t at = sample_of_due(&sp->plug[0], slice_start, due_us);
            if (at <= slice_start) at = slice_start + 1u;
            if (at < slice_end) slice_end = at;
        }

        /* Gather input events belonging to [slice_start, slice_end). */
        uint32_t slice_in_start = in_idx;
        while (in_idx < n_in) {
            uint32_t off = in[in_idx].offset <= last ? in[in_idx].offset : last;
            if (n_samples > 0 && off >= slice_end) break;
            in_idx++;
        }
        uint32_t slice_n = in_idx - slice_in_start;
        uint32_t slice_len = slice_end - slice_start;

        if (solo) {
            for (uint32_t i = slice_in_start; i < in_idx; i++) {
                uint32_t off = in[i].offset <= last ? in[i].offset : last;
                solo_forward(sp, &in[i], off, &n_solo);
            }
            for (uint8_t side = 0; side < 2; side++) {
                uint32_t added = mr_plugin_process(&sp->plug[side], n_release ? sp->rein : NULL, n_release, slice_len,
                                                   sp->tmp[side] + n_out[side], MR_SCENE_PLUG_EVENTS - n_out[side]);
                for (uint32_t k = 0; k < added; k++) sp->tmp[side][n_out[side] + k].offset += slice_start;
                n_out[side] += added;
            }
        } else {
            for (uint8_t side = 0; side < 2; side++) {
                uint32_t k = 0;
                if ((sp->retrigger >> side) & 1u) {
                    for (uint8_t ch = 0; ch < 16 && k < MR_SCENE_PLUG_EVENTS; ch++) {
                        for (uint8_t note = 0; note < MIDI_NOTE_COUNT && k < MR_SCENE_PLUG_EVENTS; note++) {
                            if (sp->in_held[ch][note]) {
                                sp->rein[k].offset = 0;
                                sp->rein[k].len = 3;
                                sp->rein[k].port = 0;
                                sp->rein[k].data[0] = (uint8_t)(0x90u | ch);
                                sp->rein[k].data[1] = note;
                                sp->rein[k].data[2] = sp->in_held[ch][note];
                                k++;
                            }
                        }
                    }
                }
                for (uint32_t i = 0; i < slice_n && k < MR_SCENE_PLUG_EVENTS; i++) {
                    mr_plugin_event_t ev = in[slice_in_start + i];
                    uint32_t off = ev.offset <= last ? ev.offset : last;
                    ev.offset = off >= slice_start ? off - slice_start : 0u;
                    sp->rein[k++] = ev;
                }
                uint32_t added = mr_plugin_process(&sp->plug[side], k ? sp->rein : NULL, k, slice_len,
                                                   sp->tmp[side] + n_out[side], MR_SCENE_PLUG_EVENTS - n_out[side]);
                for (uint32_t j = 0; j < added; j++) sp->tmp[side][n_out[side] + j].offset += slice_start;
                n_out[side] += added;
            }
            sp->retrigger = 0;

            for (uint32_t i = slice_in_start; i < in_idx; i++) {
                if (in[i].len >= 3) {
                    uint8_t st = in[i].data[0] & 0xF0u;
                    uint8_t ch = in[i].data[0] & 0x0Fu;
                    uint8_t note = in[i].data[1] & 0x7Fu;
                    if (st == 0x90u && in[i].data[2] > 0) {
                        sp->in_held[ch][note] = in[i].data[2];
                    } else if (st == 0x80u || (st == 0x90u && in[i].data[2] == 0)) {
                        sp->in_held[ch][note] = 0;
                    } else if (st == 0xB0u && (in[i].data[1] == 120u || in[i].data[1] == 123u)) {
                        memset(sp->in_held[ch], 0, sizeof sp->in_held[ch]);
                    }
                }
            }

            if (sp->song.rec_state != MR_SONG_REC_IDLE) {
                const mr_plugin_t *act = mr_scene_plugin_active_c(sp);
                mr_song_rec_observe(&sp->song, app_harmony(&act->app), app_harmony_rev(&act->app),
                                    app_harmony_at_us(&act->app), app_transport(&act->app),
                                    mr_plugin_now_us(act));
            }
        }

        slice_start = slice_end;
    } while (slice_start < n_samples);

    /* Merge Scene A, Scene B (through voice/probability splitter) and Solo Thru sorted by offset. */
    uint32_t i0 = 0, i1 = 0, is = 0;
    while (i0 < n_out[0] || i1 < n_out[1] || is < n_solo) {
        uint32_t o0 = i0 < n_out[0] ? sp->tmp[0][i0].offset : 0xFFFFFFFFu;
        uint32_t o1 = i1 < n_out[1] ? sp->tmp[1][i1].offset : 0xFFFFFFFFu;
        uint32_t os = is < n_solo ? sp->solo_out[is].offset : 0xFFFFFFFFu;
        if (os <= o0 && os <= o1) {
            if (fc.count < fc.max_out) fc.out[fc.count++] = sp->solo_out[is];
            is++;
        } else if (o0 <= o1) {
            const mr_plugin_event_t *ev = &sp->tmp[0][i0++];
            if (mr_scene_mix_filter(&sp->mix, 0, ev->port, ev->data, ev->len)) {
                if (fc.count < fc.max_out) fc.out[fc.count++] = *ev;
            }
        } else {
            const mr_plugin_event_t *ev = &sp->tmp[1][i1++];
            if (mr_scene_mix_filter(&sp->mix, 1, ev->port, ev->data, ev->len)) {
                if (fc.count < fc.max_out) fc.out[fc.count++] = *ev;
            }
        }
    }

    /* Live auto-save any core-driven edits (recording, auto-length, freeze, chord memory). */
    for (uint8_t side = 0; side < 2; side++) {
        uint32_t rev = mr_plugin_pattern_rev(&sp->plug[side]);
        if (rev != sp->pat_rev_seen[side] || sp->plug[side].params_changed) {
            sp->pat_rev_seen[side] = rev;
            autosave_side(sp, side);
        }
    }
    return fc.count;
}

uint32_t mr_scene_plugin_sounding_count(const mr_scene_plugin_t *sp)
{
    uint32_t n = mr_scene_mix_sounding(&sp->mix);
    for (uint8_t o = 0; o < MR_PLUGIN_OUTS; o++) {
        for (uint8_t ch = 0; ch < 16; ch++) {
            for (uint8_t i = 0; i < MIDI_NOTE_COUNT / 8; i++) {
                for (uint8_t b = sp->solo_held[o][ch][i]; b; b &= (uint8_t)(b - 1u)) n++;
            }
        }
    }
    return n;
}

mr_song_t *mr_scene_plugin_song(mr_scene_plugin_t *sp) { return &sp->song; }
const mr_song_t *mr_scene_plugin_song_c(const mr_scene_plugin_t *sp) { return &sp->song; }

void mr_scene_plugin_snapshot_root(const mr_scene_plugin_t *sp, uint8_t root, uint8_t vel, chord_harmony_t *out)
{
    const mr_plugin_t *act = mr_scene_plugin_active_c(sp);
    chord_snapshot_root(&act->cfg.chord, mr_plugin_memory(act), root, vel, out);
}

void mr_scene_plugin_song_rec_start(mr_scene_plugin_t *sp, uint8_t pat)
{
    const mr_plugin_t *act = mr_scene_plugin_active_c(sp);
    mr_song_rec_start(&sp->song, pat, app_transport(&act->app), mr_plugin_now_us(act), app_harmony_rev(&act->app));
}

void mr_scene_plugin_song_rec_stop(mr_scene_plugin_t *sp, bool auto_play)
{
    const mr_plugin_t *act = mr_scene_plugin_active_c(sp);
    mr_song_rec_stop(&sp->song, app_transport(&act->app), mr_plugin_now_us(act), auto_play);
}
