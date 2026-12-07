#include "gf_scene_host.h"

#include <math.h>
#include <string.h>

#define IDLE_TAIL_SECONDS 2u

static float clamp01(float x) { return x < 0.f ? 0.f : (x > 1.f ? 1.f : x); }

static bool is_skip_morph(const gf_scene_host_t *sh, uint16_t id)
{
    for (int i = 0; i < 4; i++) {
        if (sh->skip_ids[i] == id) return true;
    }
    return false;
}

static bool ext_get(const uint8_t h[APP_MAX_PORTS][16][MIDI_NOTE_COUNT / 8], uint8_t port, uint8_t ch, uint8_t note)
{
    return (h[port][ch][note >> 3] >> (note & 7u)) & 1u;
}
static void ext_set(uint8_t h[APP_MAX_PORTS][16][MIDI_NOTE_COUNT / 8], uint8_t port, uint8_t ch, uint8_t note)
{
    h[port][ch][note >> 3] |= (uint8_t)(1u << (note & 7u));
}
static void ext_clr(uint8_t h[APP_MAX_PORTS][16][MIDI_NOTE_COUNT / 8], uint8_t port, uint8_t ch, uint8_t note)
{
    h[port][ch][note >> 3] &= (uint8_t)~(1u << (note & 7u));
}

static void morph_init_defaults(gf_scene_host_t *sh)
{
    const gf_param_table_t *t = sh->eng->params;
    memset(sh->morph_valid, 0, sizeof sh->morph_valid);
    for (size_t i = 0; i < t->count; i++) {
        const gf_param_t *p = &t->params[i];
        uint8_t insts = gf_param_instances(p);
        for (uint8_t k = 0; k < insts; k++) {
            uint16_t id = (uint16_t)(p->id + k);
            if (id >= GF_HOST_MAX_ENGINE_IDS) continue;
            float defn = (float)gf_param_to_norm(p, gf_param_default(p, k));
            sh->morph_eng[0][id] = defn;
            sh->morph_eng[1][id] = defn;
            sh->morph_applied[id] = defn;
            sh->morph_valid[id] = 1;
        }
    }
    for (size_t i = 0; i < gf_host_params.count; i++) {
        const gf_param_t *p = &gf_host_params.params[i];
        uint8_t insts = gf_param_instances(p);
        for (uint8_t k = 0; k < insts; k++) {
            uint16_t id = (uint16_t)(p->id + k);
            if (id >= GF_SCENE_HOST_IDS) continue;
            float def = gf_param_default(p, k);
            sh->morph_host[0][id] = def;
            sh->morph_host[1][id] = def;
        }
    }
    for (int i = 0; i < 4; i++) sh->skip_ids[i] = 0xFFFFu;
    static const char *const k_skips[3] = {"seq.play", "seq.rec", "seq.fill"};
    for (int i = 0; i < 3; i++) {
        const gf_param_t *p = gf_param_by_key(t, k_skips[i]);
        if (p) sh->skip_ids[i] = p->id;
    }
    sh->morph_dirty = false;
}

void gf_scene_host_init(gf_scene_host_t *sh, const synth_engine_t *eng, gf_scene_mode_t mode, void *st_a,
                        void *st_b, uint32_t sample_rate)
{
    memset(sh, 0, sizeof *sh);
    sh->mode = mode;
    sh->eng = eng;
    sh->xfade = 0.f;
    gf_host_init(&sh->host[0], eng, st_a, sample_rate);
    if (mode == GF_SCENE_MODE_DUAL_VOICE) {
        gf_host_init(&sh->host[1], eng, st_b, sample_rate);
        mr_scene_mix_init(&sh->mr_mix, true); /* independent synth engines A & B */
    } else {
        morph_init_defaults(sh);
    }
}

void gf_scene_host_set_sample_rate(gf_scene_host_t *sh, uint32_t sample_rate)
{
    gf_host_set_sample_rate(&sh->host[0], sample_rate);
    if (sh->mode == GF_SCENE_MODE_DUAL_VOICE) {
        gf_host_set_sample_rate(&sh->host[1], sample_rate);
    }
}

void gf_scene_host_set_transport(gf_scene_host_t *sh, uint32_t us_per_quarter, bool has_position, uint32_t ticks,
                                 uint16_t frac16, bool playing)
{
    mr_plugin_set_transport(&sh->host[0].mr, us_per_quarter, has_position, ticks, frac16, playing);
    if (sh->mode == GF_SCENE_MODE_DUAL_VOICE) {
        mr_plugin_set_transport(&sh->host[1].mr, us_per_quarter, has_position, ticks, frac16, playing);
    }
}

void gf_scene_host_set_xfade(gf_scene_host_t *sh, float xfade)
{
    float nx = clamp01(xfade);
    if (fabsf(nx - sh->xfade) < 1e-7f) return;
    sh->xfade = nx;
    if (sh->mode == GF_SCENE_MODE_DUAL_VOICE) {
        uint16_t q = (uint16_t)lroundf(nx * (float)MR_SCENE_XFADE_MAX);
        mr_scene_mix_set_xfade(&sh->mr_mix, q);
    } else {
        sh->morph_dirty = true;
    }
}

float gf_scene_host_xfade(const gf_scene_host_t *sh) { return sh->xfade; }

gf_host_t *gf_scene_host_side(gf_scene_host_t *sh, uint8_t side)
{
    if (sh->mode == GF_SCENE_MODE_MORPH) return &sh->host[0];
    return &sh->host[side ? 1u : 0u];
}

const gf_host_t *gf_scene_host_side_c(const gf_scene_host_t *sh, uint8_t side)
{
    if (sh->mode == GF_SCENE_MODE_MORPH) return &sh->host[0];
    return &sh->host[side ? 1u : 0u];
}

void gf_scene_host_flush_side(gf_scene_host_t *sh, uint8_t side)
{
    if (sh->mode != GF_SCENE_MODE_DUAL_VOICE) return;
    side = side ? 1u : 0u;
    /* Release engine voices and midi-ranger notes on `side`, keeping the other side untouched. */
    gf_host_panic(&sh->host[side], false);
    sh->flush_mr_mask |= (uint8_t)(1u << side);
    sh->retrigger_mr_mask |= (uint8_t)(1u << side);
    /* Any held direct notes currently owned by `side` are re-triggered cleanly on the next block
     * once the new scene is loaded (mark them as needing re-trigger on `side` or simply keep them
     * in held[]? Wait: if we release them on `side` via all_off, we must re-send Note-On on the
     * next block after the caller finishes applying the new scene's params!). */
    for (uint8_t i = 0; i < sh->n_held; i++) {
        if (sh->held[i].side == side) {
            /* Mark bit 7 so migrate_held knows to re-trigger this note cleanly on next block. */
            sh->held[i].side = (uint8_t)(side | 0x80u);
        }
    }
    sh->idle_frames[side] = 0;
}

void gf_scene_host_panic(gf_scene_host_t *sh, bool hard)
{
    gf_host_panic(&sh->host[0], hard);
    if (sh->mode == GF_SCENE_MODE_DUAL_VOICE) {
        gf_host_panic(&sh->host[1], hard);
        sh->n_held = 0;
        sh->mono_err = 0.f;
        sh->flush_mr_mask = 0x03u;
        sh->retrigger_mr_mask = 0;
        memset(sh->mr_in_held, 0, sizeof sh->mr_in_held);
        sh->idle_frames[0] = 0;
        sh->idle_frames[1] = 0;
    }
}

void gf_scene_host_audio_in(gf_scene_host_t *sh, const float *const *in, uint32_t frames)
{
    if (sh->mode == GF_SCENE_MODE_MORPH) {
        gf_host_audio_in(&sh->host[0], in, frames);
        return;
    }
    if (!in || frames == 0) {
        memset(sh->aux_in, 0, sizeof sh->aux_in);
        sh->aux_in_frames = 0;
        gf_host_audio_in(&sh->host[0], NULL, 0);
        gf_host_audio_in(&sh->host[1], NULL, 0);
    } else {
        for (int i = 0; i < 2 * GF_MOD_INS; i++) sh->aux_in[i] = in[i];
        sh->aux_in_frames = frames;
    }
}

void gf_scene_host_audio_out(gf_scene_host_t *sh, float *const *out, uint32_t frames)
{
    if (sh->mode == GF_SCENE_MODE_MORPH) {
        gf_host_audio_out(&sh->host[0], out, frames);
        return;
    }
    if (!out || frames == 0) {
        memset(sh->aux_out, 0, sizeof sh->aux_out);
        sh->aux_out_frames = 0;
        gf_host_audio_out(&sh->host[0], NULL, 0);
        gf_host_audio_out(&sh->host[1], NULL, 0);
    } else {
        for (int i = 0; i < 2 * GF_AUX_OUTS; i++) sh->aux_out[i] = out[i];
        sh->aux_out_frames = frames;
    }
}

/* ---- MORPH mode ---------------------------------------------------------------------------- */

void gf_scene_host_morph_set(gf_scene_host_t *sh, uint8_t side, uint16_t eng_id, float norm)
{
    if (sh->mode != GF_SCENE_MODE_MORPH || eng_id >= GF_HOST_MAX_ENGINE_IDS) return;
    side = side ? 1u : 0u;
    float v = clamp01(norm);
    if (fabsf(sh->morph_eng[side][eng_id] - v) > 1e-7f) {
        sh->morph_eng[side][eng_id] = v;
        sh->morph_dirty = true;
    }
}

void gf_scene_host_morph_set_host(gf_scene_host_t *sh, uint8_t side, uint16_t host_id, float plain)
{
    if (sh->mode != GF_SCENE_MODE_MORPH || host_id >= GF_SCENE_HOST_IDS) return;
    side = side ? 1u : 0u;
    if (fabsf(sh->morph_host[side][host_id] - plain) > 1e-7f) {
        sh->morph_host[side][host_id] = plain;
        sh->morph_dirty = true;
    }
}

bool gf_scene_host_morph_side_b(const gf_scene_host_t *sh) { return sh->xfade >= 0.5f; }

void gf_scene_host_morph_apply(gf_scene_host_t *sh)
{
    if (sh->mode != GF_SCENE_MODE_MORPH || !sh->morph_dirty) return;
    sh->morph_dirty = false;
    const gf_param_table_t *t = sh->eng->params;
    const float x = sh->xfade;
    const uint8_t snap = x >= 0.5f ? 1u : 0u;

    for (size_t i = 0; i < t->count; i++) {
        const gf_param_t *p = &t->params[i];
        uint8_t insts = gf_param_instances(p);
        for (uint8_t k = 0; k < insts; k++) {
            uint16_t id = (uint16_t)(p->id + k);
            if (id >= GF_HOST_MAX_ENGINE_IDS || !sh->morph_valid[id]) continue;
            if (is_skip_morph(sh, id)) continue;
            float a = sh->morph_eng[0][id], b = sh->morph_eng[1][id];
            float target = (p->kind == GF_KIND_FLOAT) ? (a + x * (b - a)) : (snap ? b : a);
            if (fabsf(target - sh->morph_applied[id]) > 1e-6f) {
                sh->morph_applied[id] = target;
                float plain = gf_param_to_plain(p, target);
                sh->eng->set_param(sh->host[0].st, id, plain);
            }
        }
    }

    /* Discrete host settings (input.mode, part.channel) snap at xfade >= 0.5. */
    for (size_t i = 0; i < gf_host_params.count; i++) {
        const gf_param_t *p = &gf_host_params.params[i];
        if (p->slot == GF_HOST_EDIT_PART || p->slot == GF_HOST_SCENE_XFADE || p->slot == GF_HOST_SCENE_A ||
            p->slot == GF_HOST_SCENE_B || p->slot == GF_HOST_SCENE_EDIT) {
            continue;
        }
        uint8_t insts = gf_param_instances(p);
        for (uint8_t k = 0; k < insts; k++) {
            uint16_t id = (uint16_t)(p->id + k);
            if (id >= GF_SCENE_HOST_IDS) continue;
            float want = sh->morph_host[snap][id];
            if (fabsf(want - gf_host_get_param(&sh->host[0], id)) > 1e-4f) {
                gf_host_set_param(&sh->host[0], id, want);
            }
        }
    }
}

/* ---- DUAL_VOICE direct note splitting & active held-note migration ------------------------- */

static void push_ev(mr_plugin_event_t *dst, uint32_t *n, const mr_plugin_event_t *ev)
{
    if (*n < GF_HOST_MAX_EVENTS) dst[(*n)++] = *ev;
}

static int find_held(const gf_scene_host_t *sh, uint8_t ch, uint8_t note)
{
    for (uint8_t i = 0; i < sh->n_held; i++) {
        if (sh->held[i].ch == ch && sh->held[i].note == note) return i;
    }
    return -1;
}

static uint8_t count_on_side(const gf_scene_host_t *sh, uint8_t side)
{
    uint8_t c = 0;
    for (uint8_t i = 0; i < sh->n_held; i++) {
        if ((sh->held[i].side & 1u) == side) c++;
    }
    return c;
}

/* Pick which side a new note-on should start on. */
static uint8_t choose_new_side(gf_scene_host_t *sh)
{
    if (sh->xfade <= 0.0005f) return 0u;
    if (sh->xfade >= 0.9995f) return 1u;
    if (sh->n_held == 0) {
        /* Monophonic stream: Bresenham error accumulator distributes notes at the exact ratio. */
        sh->mono_err += sh->xfade;
        if (sh->mono_err >= 1.f) {
            sh->mono_err -= 1.f;
            return 1u;
        }
        return 0u;
    }
    uint8_t total = (uint8_t)(sh->n_held + 1u);
    uint8_t cb = count_on_side(sh, 1u);
    uint8_t want_b = (uint8_t)floorf(sh->xfade * (float)total + 0.5f);
    return cb < want_b ? 1u : 0u;
}

/* Actively migrate held notes between Scene A and Scene B as xfade moves (offset 0 of chunk). */
static void migrate_held(gf_scene_host_t *sh, uint32_t n_keys[2])
{
    /* First, re-trigger any held notes whose side was freshly reloaded via gf_scene_host_flush_side. */
    for (uint8_t i = 0; i < sh->n_held; i++) {
        if (sh->held[i].side & 0x80u) {
            uint8_t s = sh->held[i].side & 1u;
            sh->held[i].side = s;
            mr_plugin_event_t on = {0, 3, {(uint8_t)(0x90u | sh->held[i].ch), sh->held[i].note, sh->held[i].vel}, 0};
            push_ev(sh->side_keys[s], &n_keys[s], &on);
            sh->idle_frames[s] = 0;
        }
    }
    if (sh->n_held == 0) return;

    uint8_t cb = count_on_side(sh, 1u);
    const float pos = sh->xfade * (float)sh->n_held;

    /* Migrate A -> B (lowest pitch first for a smooth musical sweep). */
    while (cb < sh->n_held && (sh->xfade >= 0.999f || pos >= (float)cb + 0.52f)) {
        int pick = -1;
        for (uint8_t i = 0; i < sh->n_held; i++) {
            if (sh->held[i].side == 0u) {
                if (pick < 0 || sh->held[i].note < sh->held[pick].note ||
                    (sh->held[i].note == sh->held[pick].note && sh->held[i].seq < sh->held[pick].seq)) {
                    pick = i;
                }
            }
        }
        if (pick < 0) break;
        gf_scene_held_t *h = &sh->held[pick];
        mr_plugin_event_t off = {0, 3, {(uint8_t)(0x80u | h->ch), h->note, 0}, 0};
        mr_plugin_event_t on = {0, 3, {(uint8_t)(0x90u | h->ch), h->note, h->vel}, 0};
        push_ev(sh->side_keys[0], &n_keys[0], &off);
        push_ev(sh->side_keys[1], &n_keys[1], &on);
        h->side = 1u;
        sh->idle_frames[1] = 0;
        cb++;
    }

    /* Migrate B -> A (highest pitch first, symmetric reverse sweep). */
    while (cb > 0 && (sh->xfade <= 0.001f || pos <= (float)cb - 0.52f)) {
        int pick = -1;
        for (uint8_t i = 0; i < sh->n_held; i++) {
            if (sh->held[i].side == 1u) {
                if (pick < 0 || sh->held[i].note > sh->held[pick].note ||
                    (sh->held[i].note == sh->held[pick].note && sh->held[i].seq < sh->held[pick].seq)) {
                    pick = i;
                }
            }
        }
        if (pick < 0) break;
        gf_scene_held_t *h = &sh->held[pick];
        mr_plugin_event_t off = {0, 3, {(uint8_t)(0x80u | h->ch), h->note, 0}, 0};
        mr_plugin_event_t on = {0, 3, {(uint8_t)(0x90u | h->ch), h->note, h->vel}, 0};
        push_ev(sh->side_keys[1], &n_keys[1], &off);
        push_ev(sh->side_keys[0], &n_keys[0], &on);
        h->side = 0u;
        sh->idle_frames[0] = 0;
        cb--;
    }
}

static void route_direct_events(gf_scene_host_t *sh, const mr_plugin_event_t *in, uint32_t n_in, uint32_t n_keys[2])
{
    for (uint32_t i = 0; i < n_in; i++) {
        const mr_plugin_event_t *e = &in[i];
        if (e->len < 1 || e->data[0] < 0x80u || e->data[0] >= 0xF0u) continue;
        uint8_t st = e->data[0] & 0xF0u;
        uint8_t ch = e->data[0] & 0x0Fu;
        uint8_t d1 = e->len > 1 ? (e->data[1] & 0x7Fu) : 0u;
        uint8_t d2 = e->len > 2 ? (e->data[2] & 0x7Fu) : 0u;
        if (st == 0x90u && d2 == 0u) st = 0x80u;

        if (st == 0x90u) {
            int idx = find_held(sh, ch, d1);
            if (idx >= 0) {
                /* Re-pressing an already held key: release old copy first. */
                uint8_t old_side = sh->held[idx].side & 1u;
                mr_plugin_event_t off = {e->offset, 3, {(uint8_t)(0x80u | ch), d1, 0}, 0};
                push_ev(sh->side_keys[old_side], &n_keys[old_side], &off);
                sh->held[idx] = sh->held[--sh->n_held];
            }
            uint8_t side = choose_new_side(sh);
            if (sh->n_held < GF_SCENE_MAX_HELD) {
                sh->held[sh->n_held++] = (gf_scene_held_t){ch, d1, d2, side, ++sh->press_seq};
            }
            push_ev(sh->side_keys[side], &n_keys[side], e);
            sh->idle_frames[side] = 0;
        } else if (st == 0x80u) {
            int idx = find_held(sh, ch, d1);
            if (idx >= 0) {
                uint8_t side = sh->held[idx].side & 1u;
                sh->held[idx] = sh->held[--sh->n_held];
                push_ev(sh->side_keys[side], &n_keys[side], e);
            } else {
                /* Unknown note-off: safely forward to both so nothing can hang. */
                push_ev(sh->side_keys[0], &n_keys[0], e);
                push_ev(sh->side_keys[1], &n_keys[1], e);
            }
        } else {
            /* CCs, sustain pedal, pitch bend, aftertouch, All Notes Off -> broadcast to both. */
            if (st == 0xB0u && (d1 == 120u || d1 == 123u)) {
                /* Clear held entries on this channel. */
                uint8_t w = 0;
                for (uint8_t k = 0; k < sh->n_held; k++) {
                    if (sh->held[k].ch != ch) sh->held[w++] = sh->held[k];
                }
                sh->n_held = w;
            }
            push_ev(sh->side_keys[0], &n_keys[0], e);
            push_ev(sh->side_keys[1], &n_keys[1], e);
        }
    }
}

typedef struct {
    mr_plugin_event_t *dst;
    uint32_t *count;
    uint32_t max;
    uint32_t base_off;
} mr_flush_ctx_t;

static void mr_flush_cb(void *ctx, uint8_t port, const uint8_t *data, uint8_t len)
{
    mr_flush_ctx_t *f = ctx;
    if (*f->count >= f->max || len > 3) return;
    mr_plugin_event_t *ev = &f->dst[(*f->count)++];
    ev->offset = f->base_off;
    ev->len = len;
    ev->port = port;
    memcpy(ev->data, data, len);
}

/* External MIDI output ref-counted filter (shared merged bus for ports 0..7). */
static bool ext_bus_filter(gf_scene_host_t *sh, uint8_t side, const mr_plugin_event_t *e)
{
    if (e->len == 0 || e->port >= APP_MAX_PORTS) return false;
    uint8_t st = e->data[0];
    if (st >= 0xF0u) return side == (sh->xfade <= 0.5f ? 0u : 1u);
    uint8_t type = st & 0xF0u, ch = st & 0x0Fu;
    if (type == 0x90u && e->len >= 3 && (e->data[2] & 0x7Fu) > 0) {
        uint8_t note = e->data[1] & 0x7Fu;
        bool was_self = ext_get(sh->ext_held[side], e->port, ch, note);
        bool was_other = ext_get(sh->ext_held[side ^ 1u], e->port, ch, note);
        ext_set(sh->ext_held[side], e->port, ch, note);
        return !was_self && !was_other;
    }
    if (type == 0x80u || (type == 0x90u && e->len >= 3 && (e->data[2] & 0x7Fu) == 0)) {
        uint8_t note = e->data[1] & 0x7Fu;
        if (!ext_get(sh->ext_held[side], e->port, ch, note)) return false;
        ext_clr(sh->ext_held[side], e->port, ch, note);
        return !ext_get(sh->ext_held[side ^ 1u], e->port, ch, note);
    }
    return side == (sh->xfade <= 0.5f ? 0u : 1u);
}

static void ext_bus_flush_side(gf_scene_host_t *sh, uint8_t side, uint32_t base_off, mr_plugin_event_t *out,
                               uint32_t *n_out, uint32_t max_out)
{
    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        for (uint8_t ch = 0; ch < 16; ch++) {
            for (uint8_t b = 0; b < MIDI_NOTE_COUNT / 8; b++) {
                uint8_t bits = sh->ext_held[side][p][ch][b];
                if (!bits) continue;
                sh->ext_held[side][p][ch][b] = 0;
                for (uint8_t k = 0; k < 8; k++) {
                    if (!((bits >> k) & 1u)) continue;
                    uint8_t note = (uint8_t)(b * 8u + k);
                    if (!ext_get(sh->ext_held[side ^ 1u], p, ch, note)) {
                        if (out && *n_out < max_out) {
                            mr_plugin_event_t *ev = &out[(*n_out)++];
                            ev->offset = base_off;
                            ev->len = 3;
                            ev->port = p;
                            ev->data[0] = (uint8_t)(0x80u | ch);
                            ev->data[1] = note;
                            ev->data[2] = 0;
                        }
                    }
                }
            }
        }
    }
}

static uint32_t process_dual_chunk(gf_scene_host_t *sh, const mr_plugin_event_t *in, uint32_t n_in, float *l,
                                   float *r, uint32_t frames, uint32_t base_off, mr_plugin_event_t *out,
                                   uint32_t *n_out, uint32_t max_out)
{
    uint32_t n_keys[2] = {0, 0};
    uint32_t n_mr_f[2] = {0, 0};

    /* 1. Flush midi-ranger notes on any reloaded/panicked side. */
    for (uint8_t s = 0; s < 2; s++) {
        if ((sh->flush_mr_mask >> s) & 1u) {
            mr_flush_ctx_t fc = {sh->mr_filt[s], &n_mr_f[s], GF_HOST_MAX_EVENTS, 0};
            mr_scene_mix_flush_side(&sh->mr_mix, s, mr_flush_cb, &fc);
            ext_bus_flush_side(sh, s, base_off, out, n_out, max_out);
        }
    }
    sh->flush_mr_mask = 0;

    /* 2. Run both embedded midi-rangers in parallel on the raw input (with held-key retrigger on reload). */
    uint32_t n_mr_raw[2] = {0, 0};
    for (uint8_t s = 0; s < 2; s++) {
        const mr_plugin_event_t *pin = sh->host[s].ranger ? in : NULL;
        uint32_t pn = sh->host[s].ranger ? n_in : 0;
        if (sh->host[s].ranger && ((sh->retrigger_mr_mask >> s) & 1u)) {
            uint32_t k = 0;
            for (uint8_t ch = 0; ch < 16 && k < GF_HOST_MAX_EVENTS; ch++) {
                for (uint8_t note = 0; note < MIDI_NOTE_COUNT && k < GF_HOST_MAX_EVENTS; note++) {
                    if (sh->mr_in_held[ch][note]) {
                        sh->mr_rein[k++] = (mr_plugin_event_t){0, 3, {(uint8_t)(0x90u | ch), note, sh->mr_in_held[ch][note]}, 0};
                    }
                }
            }
            if (k > 0) {
                for (uint32_t i = 0; i < n_in && k < GF_HOST_MAX_EVENTS; i++) sh->mr_rein[k++] = in[i];
                pin = sh->mr_rein;
                pn = k;
            }
        }
        n_mr_raw[s] = mr_plugin_process(&sh->host[s].mr, pin, pn, frames, sh->mr_raw[s], GF_HOST_MAX_EVENTS);
    }
    sh->retrigger_mr_mask = 0;

    /* Track held keyboard notes for midi-ranger reload retriggering. */
    for (uint32_t i = 0; i < n_in; i++) {
        if (in[i].len >= 3) {
            uint8_t st = in[i].data[0] & 0xF0u, ch = in[i].data[0] & 0x0Fu, note = in[i].data[1] & 0x7Fu;
            if (st == 0x90u && in[i].data[2] > 0) sh->mr_in_held[ch][note] = in[i].data[2];
            else if (st == 0x80u || (st == 0x90u && in[i].data[2] == 0)) sh->mr_in_held[ch][note] = 0;
            else if (st == 0xB0u && (in[i].data[1] == 120u || in[i].data[1] == 123u))
                memset(sh->mr_in_held[ch], 0, sizeof sh->mr_in_held[ch]);
        }
    }

    /* 3. Filter both midi-rangers through mr_scene_mix_t (offset-sorted) -> per-side synth & merged ext out. */
    uint32_t i0 = 0, i1 = 0;
    while (i0 < n_mr_raw[0] || i1 < n_mr_raw[1]) {
        uint8_t s = (i1 >= n_mr_raw[1] || (i0 < n_mr_raw[0] && sh->mr_raw[0][i0].offset <= sh->mr_raw[1][i1].offset))
                        ? 0u
                        : 1u;
        const mr_plugin_event_t *ev = &sh->mr_raw[s][s == 0 ? i0++ : i1++];
        if (mr_scene_mix_filter(&sh->mr_mix, s, ev->port, ev->data, ev->len)) {
            push_ev(sh->mr_filt[s], &n_mr_f[s], ev);
            sh->idle_frames[s] = 0;
            if (out && *n_out < max_out && ext_bus_filter(sh, s, ev)) {
                mr_plugin_event_t oe = *ev;
                oe.offset += base_off;
                out[(*n_out)++] = oe;
            }
        }
    }

    /* 4. Migrate held direct notes if xfade moved, then route direct input events. */
    migrate_held(sh, n_keys);
    route_direct_events(sh, in, n_in, n_keys);

    /* 5. Wire per-chunk audio_in / audio_out slices and render both engines (skipping fully idle sides). */
    const float *in_slice[2 * GF_MOD_INS];
    float *out_slice_a[2 * GF_AUX_OUTS];
    float *out_slice_b[2 * GF_AUX_OUTS];
    bool has_in = sh->aux_in_frames > 0;
    bool has_out = sh->aux_out_frames > 0;
    if (has_in) {
        for (int c = 0; c < 2 * GF_MOD_INS; c++) {
            in_slice[c] = sh->aux_in[c] ? (sh->aux_in[c] + base_off) : NULL;
        }
    }
    if (has_out) {
        for (int c = 0; c < 2 * GF_AUX_OUTS; c++) {
            out_slice_a[c] = sh->aux_out[c] ? (sh->aux_out[c] + base_off) : NULL;
            out_slice_b[c] = sh->aux_out[c] ? sh->tmp_aux[c] : NULL;
        }
    }

    const uint32_t tail_limit = sh->host[0].sample_rate * IDLE_TAIL_SECONDS;
    bool skip_a = sh->xfade >= 0.9999f && n_keys[0] == 0 && n_mr_f[0] == 0 && sh->last_chains[0] == 0 &&
                  sh->idle_frames[0] >= tail_limit && !sh->host[0].ranger;
    bool skip_b = sh->xfade <= 0.0001f && n_keys[1] == 0 && n_mr_f[1] == 0 && sh->last_chains[1] == 0 &&
                  sh->idle_frames[1] >= tail_limit && !sh->host[1].ranger;

    /* Render Scene A straight into (l, r) + aux_out. */
    if (!skip_a) {
        if (has_in) gf_host_audio_in(&sh->host[0], in_slice, frames);
        if (has_out) gf_host_audio_out(&sh->host[0], out_slice_a, frames);
        gf_host_render_split(&sh->host[0], sh->mr_filt[0], n_mr_f[0], sh->side_keys[0], n_keys[0], l, r, frames,
                             NULL, 0);
        float pk = 0.f;
        for (uint32_t k = 0; k < frames; k++) {
            float a = fabsf(l[k]), b = fabsf(r[k]);
            if (a > pk) pk = a;
            if (b > pk) pk = b;
        }
        sh->idle_frames[0] = (pk > 1e-6f) ? 0 : (sh->idle_frames[0] + frames);
    } else {
        memset(l, 0, frames * sizeof(float));
        memset(r, 0, frames * sizeof(float));
        if (has_out) {
            for (int c = 0; c < 2 * GF_AUX_OUTS; c++) {
                if (out_slice_a[c]) memset(out_slice_a[c], 0, frames * sizeof(float));
            }
        }
    }

    /* Render Scene B into scratch (tmp_l, tmp_r, tmp_aux) and sum into outputs. */
    if (!skip_b) {
        if (has_in) gf_host_audio_in(&sh->host[1], in_slice, frames);
        if (has_out) gf_host_audio_out(&sh->host[1], out_slice_b, frames);
        gf_host_render_split(&sh->host[1], sh->mr_filt[1], n_mr_f[1], sh->side_keys[1], n_keys[1], sh->tmp_l,
                             sh->tmp_r, frames, NULL, 0);
        float pk = 0.f;
        for (uint32_t k = 0; k < frames; k++) {
            float bl = sh->tmp_l[k], br = sh->tmp_r[k];
            l[k] += bl;
            r[k] += br;
            float a = fabsf(bl), b = fabsf(br);
            if (a > pk) pk = a;
            if (b > pk) pk = b;
        }
        if (has_out) {
            for (int c = 0; c < 2 * GF_AUX_OUTS; c++) {
                if (out_slice_a[c]) {
                    for (uint32_t k = 0; k < frames; k++) out_slice_a[c][k] += sh->tmp_aux[c][k];
                }
            }
        }
        sh->idle_frames[1] = (pk > 1e-6f) ? 0 : (sh->idle_frames[1] + frames);
    }

    sh->host[0].events_in += n_in;
    return *n_out;
}

uint32_t gf_scene_host_process_midi(gf_scene_host_t *sh, const mr_plugin_event_t *in, uint32_t n_in, float *l,
                                    float *r, uint32_t frames, mr_plugin_event_t *out, uint32_t max_out)
{
    if (sh->mode == GF_SCENE_MODE_MORPH) {
        gf_scene_host_morph_apply(sh);
        return gf_host_process_midi(&sh->host[0], in, n_in, l, r, frames, out, max_out);
    }

    uint32_t n_out = 0;
    if (frames == 0) {
        process_dual_chunk(sh, in, n_in, l, r, 0, 0, out, &n_out, max_out);
        return n_out;
    }

    uint32_t idx = 0;
    for (uint32_t off = 0; off < frames; off += GF_SCENE_CHUNK) {
        uint32_t chunk = frames - off;
        if (chunk > GF_SCENE_CHUNK) chunk = GF_SCENE_CHUNK;
        uint32_t cn = 0;
        while (idx < n_in && (in[idx].offset < off + chunk || off + chunk == frames) && cn < GF_HOST_MAX_EVENTS) {
            mr_plugin_event_t ev = in[idx++];
            ev.offset = ev.offset >= off ? (ev.offset - off) : 0;
            if (ev.offset >= chunk) ev.offset = chunk - 1;
            sh->chunk_in[cn++] = ev;
        }
        process_dual_chunk(sh, sh->chunk_in, cn, l + off, r + off, chunk, off, out, &n_out, max_out);
    }
    return n_out;
}

void gf_scene_host_status(gf_scene_host_t *sh, gf_engine_status_t *out)
{
    sh->eng->status(sh->host[0].st, out);
    sh->last_chains[0] = out->chains_used;
    if (sh->mode != GF_SCENE_MODE_DUAL_VOICE) return;

    gf_engine_status_t b;
    sh->eng->status(sh->host[1].st, &b);
    sh->last_chains[1] = b.chains_used;
    for (int p = 0; p < GF_PARTS; p++) {
        if (b.part_peak[p] > out->part_peak[p]) out->part_peak[p] = b.part_peak[p];
        out->part_voices[p] = (uint16_t)(out->part_voices[p] + b.part_voices[p]);
    }
    if (b.out_peak[0] > out->out_peak[0]) out->out_peak[0] = b.out_peak[0];
    if (b.out_peak[1] > out->out_peak[1]) out->out_peak[1] = b.out_peak[1];
    out->chains_used = (uint16_t)(out->chains_used + b.chains_used);
    out->steals += b.steals;
}

uint32_t gf_scene_host_status_ex(gf_scene_host_t *sh, float *out, uint32_t cap)
{
    if (!sh->eng->status_ex) return 0;
    uint32_t n = sh->eng->status_ex(sh->host[0].st, out, cap);
    if (sh->mode != GF_SCENE_MODE_DUAL_VOICE) return n;
    float tmp[1024];
    uint32_t m = cap < 1024 ? cap : 1024;
    uint32_t nb = sh->eng->status_ex(sh->host[1].st, tmp, m);
    uint32_t k = nb < n ? nb : n;
    for (uint32_t i = 0; i < k; i++) {
        if (tmp[i] > out[i]) out[i] = tmp[i];
    }
    return n;
}

void gf_scene_host_held_counts(const gf_scene_host_t *sh, uint32_t *count_a, uint32_t *count_b)
{
    uint32_t a = 0, b = 0;
    for (uint8_t i = 0; i < sh->n_held; i++) {
        if ((sh->held[i].side & 1u) == 0u) a++;
        else b++;
    }
    if (count_a) *count_a = a;
    if (count_b) *count_b = b;
}
