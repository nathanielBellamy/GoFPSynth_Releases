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
    mr_plugin_set_param(&sp->plug[sp->edit_side], id, index);
    if (shared_slot(sp)) mr_plugin_set_param(&sp->plug[sp->edit_side ^ 1u], id, index);
    autosave_side(sp, sp->edit_side);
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
    mr_plugin_panic(&sp->plug[0]);
    mr_plugin_panic(&sp->plug[1]);
    sp->flush_mask = 0x03u;
    sp->retrigger = 0;
    memset(sp->in_held, 0, sizeof sp->in_held);
}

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

    /* Run both scenes locked to the same input and transport. If a scene was reloaded
     * while keys were held, replay held keys at offset 0 so the new scene speaks immediately. */
    uint32_t n_out[2];
    for (uint8_t side = 0; side < 2; side++) {
        const mr_plugin_event_t *pin = in;
        uint32_t pn = n_in;
        if ((sp->retrigger >> side) & 1u) {
            uint32_t k = 0;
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
            if (k > 0) {
                for (uint32_t i = 0; i < n_in && k < MR_SCENE_PLUG_EVENTS; i++) {
                    sp->rein[k++] = in[i];
                }
                pin = sp->rein;
                pn = k;
            }
        }
        n_out[side] = mr_plugin_process(&sp->plug[side], pin, pn, n_samples, sp->tmp[side], MR_SCENE_PLUG_EVENTS);
    }
    sp->retrigger = 0;

    /* Update held input key tracker from this block's input events. */
    for (uint32_t i = 0; i < n_in; i++) {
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

    uint32_t n0 = n_out[0], n1 = n_out[1];

    /* Merge sorted by offset through the ref-counted voice/probability splitter. */
    uint32_t i0 = 0, i1 = 0;
    while (i0 < n0 || i1 < n1) {
        uint8_t side;
        if (i1 >= n1 || (i0 < n0 && sp->tmp[0][i0].offset <= sp->tmp[1][i1].offset)) {
            side = 0;
        } else {
            side = 1;
        }
        const mr_plugin_event_t *ev = &sp->tmp[side][side == 0 ? i0++ : i1++];
        if (mr_scene_mix_filter(&sp->mix, side, ev->port, ev->data, ev->len)) {
            if (fc.count < fc.max_out) fc.out[fc.count++] = *ev;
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
    return mr_scene_mix_sounding(&sp->mix);
}
