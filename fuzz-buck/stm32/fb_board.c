#include "fb_board.h"

#include <math.h>
#include <string.h>

#include "fb_keymap.h"
#include "gf_host_params.h"
#include "gf_midi.h"

#define FB_BOARD_CHUNK 64u
#define FB_BOARD_IDLE_SECS 2u

static float clamp01f(float x) { return x < 0.f ? 0.f : (x > 1.f ? 1.f : x); }

static void *side_st(const fb_board_t *b, uint8_t side) { return (side && b->st_b) ? b->st_b : b->st; }
static uint8_t *side_ch(fb_board_t *b, uint8_t side) { return (side && b->st_b) ? b->channel_b : b->channel; }
static const uint8_t *side_ch_c(const fb_board_t *b, uint8_t side)
{
    return (side && b->st_b) ? b->channel_b : b->channel;
}
static gf_mix_memory_t *side_mix(fb_board_t *b, uint8_t side) { return (side && b->st_b) ? &b->mix_b : &b->mix; }

static void apply_pool_split(fb_board_t *b, float x)
{
    if (!b->st_b) return;
    uint16_t total = b->total_limit;
    if (total < 2u) total = 2u;
    if (total > b->pool_max) total = b->pool_max;
    uint16_t lim_a, lim_b;
    if (x <= 0.001f) {
        lim_a = total;
        lim_b = 1u;
    } else if (x >= 0.999f) {
        lim_a = 1u;
        lim_b = total;
    } else {
        uint16_t want_b = (uint16_t)((uint32_t)((float)total * x + 0.5f));
        if (total >= 4u) {
            want_b = (uint16_t)((want_b + 1u) & ~1u); /* align binaural pairs */
            if (want_b < 2u) want_b = 2u;
            if (want_b > (uint16_t)(total - 2u)) want_b = (uint16_t)(total - 2u);
        } else {
            if (want_b < 1u) want_b = 1u;
            if (want_b >= total) want_b = (uint16_t)(total - 1u);
        }
        lim_b = want_b;
        lim_a = (uint16_t)(total - lim_b);
    }
    if (fb_chain_limit(b->st) != lim_a) fb_set_chain_limit(b->st, lim_a);
    if (fb_chain_limit(b->st_b) != lim_b) fb_set_chain_limit(b->st_b, lim_b);
}

void fb_board_init(fb_board_t *b, void *st, float rate)
{
    memset(b, 0, sizeof *b);
    b->st = st;
    b->st_b = NULL;
    b->sample_rate = rate > 0.f ? rate : 48000.f;
    fb_engine.init(st, rate);
    for (uint8_t p = 0; p < GF_PARTS; p++) {
        b->channel[p] = p;
        b->channel_b[p] = p;
    }
    atomic_init(&b->head, 0);
    atomic_init(&b->tail, 0);
    atomic_init(&b->clock_ticks, 0);
    atomic_init(&b->clock_usq, 0);
    atomic_init(&b->xfade_q16, 0);
    b->last_xfade_q16 = 0;
    b->pool_max = FB_CHAINS;
    b->total_limit = FB_CHAINS;
    b->gov.load_hi = 0.85f;
    b->gov.load_lo = 0.60f;
    b->gov.calm_blocks = (uint32_t)(b->sample_rate / 64.f); /* ~1 s of 64-frame blocks */
    b->gov.min = 4;
    gf_preset_rx_init(&b->rx);
}

void fb_board_init_dual(fb_board_t *b, void *st_a, void *st_b, float rate)
{
    fb_board_init(b, st_a, rate);
    b->st_b = st_b;
    if (st_b) {
        fb_engine.init(st_b, rate);
        apply_pool_split(b, 0.f);
    }
}

void fb_board_set_xfade(fb_board_t *b, float xfade)
{
    float x = clamp01f(xfade);
    uint32_t q = (uint32_t)(x * (float)FB_BOARD_XFADE_MAX + 0.5f);
    if (q > FB_BOARD_XFADE_MAX) q = FB_BOARD_XFADE_MAX;
    atomic_store_explicit(&b->xfade_q16, q, memory_order_release);
}

float fb_board_xfade(const fb_board_t *b)
{
    uint32_t q = atomic_load_explicit(&b->xfade_q16, memory_order_acquire);
    return (float)q / (float)FB_BOARD_XFADE_MAX;
}

void fb_board_set_pool(fb_board_t *b, uint16_t max_chains)
{
    if (max_chains < 4u) max_chains = 4u;
    if (max_chains > FB_CHAINS) max_chains = FB_CHAINS;
    b->pool_max = max_chains;
    if (b->total_limit > max_chains) b->total_limit = max_chains;
    if (b->st_b) apply_pool_split(b, fb_board_xfade(b));
    else fb_set_chain_limit(b->st, b->total_limit);
}

static bool enqueue_msg(fb_board_t *b, fb_board_route_t route, const uint8_t *msg, uint8_t len)
{
    if (len < 1 || len > 3) return false;
    unsigned h = atomic_load_explicit(&b->head, memory_order_relaxed);
    unsigned t = atomic_load_explicit(&b->tail, memory_order_acquire);
    if (h - t >= FB_BOARD_QUEUE) {
        b->dropped++;
        return false;
    }
    fb_board_msg_t *m = &b->queue[h % FB_BOARD_QUEUE];
    memcpy(m->data, msg, len);
    m->len = len;
    m->route = (uint8_t)route;
    atomic_store_explicit(&b->head, h + 1, memory_order_release);
    return true;
}

bool fb_board_midi(fb_board_t *b, const uint8_t *msg, uint8_t len)
{
    return enqueue_msg(b, FB_BOARD_ROUTE_SHARED, msg, len);
}

bool fb_board_midi_side(fb_board_t *b, uint8_t side, const uint8_t *msg, uint8_t len)
{
    return enqueue_msg(b, side ? FB_BOARD_ROUTE_B : FB_BOARD_ROUTE_A, msg, len);
}

void fb_board_clock(fb_board_t *b, uint32_t ticks, uint32_t us_per_quarter)
{
    atomic_store_explicit(&b->clock_ticks, ticks % (uint32_t)(GF_BEAT_WRAP * 960.0), memory_order_relaxed);
    atomic_store_explicit(&b->clock_usq, us_per_quarter, memory_order_relaxed);
}

static void dispatch_to_side(fb_board_t *b, uint8_t side, const uint8_t *data, uint8_t len)
{
    void *st = side_st(b, side);
    uint8_t *ch = side_ch(b, side);
    gf_mix_memory_t *mix = side_mix(b, side);
    if (!gf_midi_mixer(&fb_engine, st, ch, data, len, mix)) /* CC 102..107 */
        gf_midi_dispatch(&fb_engine, st, ch, data, len);
    b->idle_frames[side & 1u] = 0;
}

static uint8_t pick_dual_side(fb_board_t *b, float x)
{
    if (x <= 0.001f) {
        b->mono_err = 0.f;
        return 0u;
    }
    if (x >= 0.999f) {
        b->mono_err = 0.f;
        return 1u;
    }
    if (b->n_held == 0) {
        b->mono_err += x;
        if (b->mono_err >= 1.f) {
            b->mono_err -= 1.f;
            return 1u;
        }
        return 0u;
    }
    uint32_t cur_b = 0;
    for (uint8_t i = 0; i < b->n_held; i++) {
        if ((b->held[i].side & 1u) == 1u) cur_b++;
    }
    uint32_t next_total = (uint32_t)b->n_held + 1u;
    uint32_t want_b = (uint32_t)((float)next_total * x + 0.5f);
    return (cur_b < want_b) ? 1u : 0u;
}

static void migrate_held(fb_board_t *b, float x)
{
    if (!b->st_b || b->n_held == 0) return;

    /* Re-trigger any held notes whose owning scene was swapped mid-chord. */
    for (uint8_t i = 0; i < b->n_held; i++) {
        if (b->held[i].side & 0x80u) {
            uint8_t s = b->held[i].side & 1u;
            b->held[i].side = s;
            uint8_t on[3] = {(uint8_t)(0x90u | (b->held[i].ch & 0x0Fu)), b->held[i].note, b->held[i].vel};
            dispatch_to_side(b, s, on, 3);
        }
    }

    uint32_t cur_b = 0;
    for (uint8_t i = 0; i < b->n_held; i++) {
        if (b->held[i].side == 1u) cur_b++;
    }
    uint32_t target_b;
    if (x <= 0.001f) {
        target_b = 0;
    } else if (x >= 0.999f) {
        target_b = b->n_held;
    } else {
        float exact = (float)b->n_held * x;
        float cur_f = (float)cur_b;
        if (exact > cur_f + 0.65f) {
            target_b = (uint32_t)floorf(exact + 0.35f);
        } else if (exact < cur_f - 0.65f) {
            target_b = (uint32_t)ceilf(exact - 0.35f);
        } else {
            target_b = cur_b;
        }
        if (target_b > b->n_held) target_b = b->n_held;
    }

    /* Migrate oldest held A notes -> B when sliding right. */
    while (cur_b < target_b) {
        int pick = -1;
        for (uint8_t i = 0; i < b->n_held; i++) {
            if (b->held[i].side == 0u) {
                pick = (int)i;
                break;
            }
        }
        if (pick < 0) break;
        fb_board_held_t *h = &b->held[pick];
        uint8_t off[3] = {(uint8_t)(0x80u | (h->ch & 0x0Fu)), h->note, 0};
        uint8_t on[3] = {(uint8_t)(0x90u | (h->ch & 0x0Fu)), h->note, h->vel};
        dispatch_to_side(b, 0u, off, 3);
        dispatch_to_side(b, 1u, on, 3);
        h->side = 1u;
        cur_b++;
    }

    /* Migrate newest held B notes -> A when sliding left. */
    while (cur_b > target_b) {
        int pick = -1;
        for (int i = (int)b->n_held - 1; i >= 0; i--) {
            if (b->held[i].side == 1u) {
                pick = i;
                break;
            }
        }
        if (pick < 0) break;
        fb_board_held_t *h = &b->held[pick];
        uint8_t off[3] = {(uint8_t)(0x80u | (h->ch & 0x0Fu)), h->note, 0};
        uint8_t on[3] = {(uint8_t)(0x90u | (h->ch & 0x0Fu)), h->note, h->vel};
        dispatch_to_side(b, 1u, off, 3);
        dispatch_to_side(b, 0u, on, 3);
        h->side = 0u;
        cur_b--;
    }
}

static void dispatch_shared_dual(fb_board_t *b, const uint8_t *data, uint8_t len, float x)
{
    uint8_t st = data[0] & 0xF0u;
    uint8_t ch = data[0] & 0x0Fu;
    if (len >= 3 && st == 0x90u && data[2] > 0) {
        uint8_t note = data[1] & 0x7Fu;
        uint8_t vel = data[2] & 0x7Fu;
        int existing = -1;
        for (uint8_t i = 0; i < b->n_held; i++) {
            if (b->held[i].ch == ch && b->held[i].note == note) {
                existing = (int)i;
                break;
            }
        }
        uint8_t side;
        if (existing >= 0) {
            side = b->held[existing].side & 1u;
            b->held[existing].vel = vel;
            b->held[existing].side = side;
        } else {
            side = pick_dual_side(b, x);
            if (b->n_held < FB_BOARD_MAX_HELD) {
                b->held[b->n_held++] = (fb_board_held_t){ch, note, vel, side};
            } else {
                /* Drop oldest tracked entry to keep ring bounded. */
                memmove(&b->held[0], &b->held[1], (FB_BOARD_MAX_HELD - 1) * sizeof b->held[0]);
                b->held[FB_BOARD_MAX_HELD - 1] = (fb_board_held_t){ch, note, vel, side};
            }
        }
        dispatch_to_side(b, side, data, len);
        return;
    }
    if (len >= 2 && (st == 0x80u || (st == 0x90u && len >= 3 && data[2] == 0))) {
        uint8_t note = data[1] & 0x7Fu;
        int found = -1;
        for (uint8_t i = 0; i < b->n_held; i++) {
            if (b->held[i].ch == ch && b->held[i].note == note) {
                found = (int)i;
                break;
            }
        }
        if (found >= 0) {
            uint8_t side = b->held[found].side & 1u;
            memmove(&b->held[found], &b->held[found + 1], (size_t)(b->n_held - 1u - (uint8_t)found) * sizeof b->held[0]);
            b->n_held--;
            dispatch_to_side(b, side, data, len);
        } else {
            dispatch_to_side(b, 0u, data, len);
            dispatch_to_side(b, 1u, data, len);
        }
        return;
    }
    /* CC 120 / CC 123: clear held tracking on that channel. */
    if (len >= 2 && st == 0xB0u && (data[1] == 120u || data[1] == 123u)) {
        uint8_t w = 0;
        for (uint8_t i = 0; i < b->n_held; i++) {
            if (b->held[i].ch != ch) b->held[w++] = b->held[i];
        }
        b->n_held = w;
    }
    dispatch_to_side(b, 0u, data, len);
    dispatch_to_side(b, 1u, data, len);
}

void fb_board_render(fb_board_t *b, float *l, float *r, uint32_t n)
{
    uint32_t usq = atomic_load_explicit(&b->clock_usq, memory_order_relaxed);
    if (usq && fb_engine.clock) {
        uint32_t ticks = atomic_load_explicit(&b->clock_ticks, memory_order_relaxed);
        float beats = (float)ticks * (1.f / 960.f);
        float bps = 1e6f / (float)usq;
        fb_engine.clock(b->st, beats, bps);
        if (b->st_b) fb_engine.clock(b->st_b, beats, bps);
    }

    uint32_t xq = atomic_load_explicit(&b->xfade_q16, memory_order_acquire);
    float x = (float)xq / (float)FB_BOARD_XFADE_MAX;
    if (b->st_b && xq != b->last_xfade_q16) {
        b->last_xfade_q16 = xq;
        apply_pool_split(b, x);
        b->idle_frames[0] = 0;
        b->idle_frames[1] = 0;
    }

    unsigned t = atomic_load_explicit(&b->tail, memory_order_relaxed);
    unsigned h = atomic_load_explicit(&b->head, memory_order_acquire);
    for (; t != h; t++) {
        const fb_board_msg_t *m = &b->queue[t % FB_BOARD_QUEUE];
        if (!b->st_b) {
            dispatch_to_side(b, 0u, m->data, m->len);
        } else if (m->route == FB_BOARD_ROUTE_A) {
            dispatch_to_side(b, 0u, m->data, m->len);
        } else if (m->route == FB_BOARD_ROUTE_B) {
            dispatch_to_side(b, 1u, m->data, m->len);
        } else {
            dispatch_shared_dual(b, m->data, m->len, x);
        }
    }
    atomic_store_explicit(&b->tail, t, memory_order_release);

    if (!b->st_b) {
        fb_engine.render(b->st, l, r, n);
        return;
    }

    migrate_held(b, x);

    uint32_t idle_thresh = (uint32_t)(b->sample_rate * (float)FB_BOARD_IDLE_SECS);
    gf_engine_status_t sa, sb;
    fb_engine.status(b->st, &sa);
    fb_engine.status(b->st_b, &sb);
    bool skip_a = (x >= 0.999f) && (sa.chains_used == 0) && (b->idle_frames[0] >= idle_thresh);
    bool skip_b = (x <= 0.001f) && (sb.chains_used == 0) && (b->idle_frames[1] >= idle_thresh);

    float tmp_l[FB_BOARD_CHUNK], tmp_r[FB_BOARD_CHUNK];
    for (uint32_t off = 0; off < n; off += FB_BOARD_CHUNK) {
        uint32_t chunk = n - off;
        if (chunk > FB_BOARD_CHUNK) chunk = FB_BOARD_CHUNK;
        float *ol = l + off;
        float *or_ = r + off;
        if (!skip_a) {
            fb_engine.render(b->st, ol, or_, chunk);
            float pk = 0.f;
            for (uint32_t k = 0; k < chunk; k++) {
                float a = fabsf(ol[k]), c = fabsf(or_[k]);
                if (a > pk) pk = a;
                if (c > pk) pk = c;
            }
            b->idle_frames[0] = (pk > 1e-6f) ? 0u : (b->idle_frames[0] + chunk);
        } else {
            memset(ol, 0, chunk * sizeof(float));
            memset(or_, 0, chunk * sizeof(float));
        }
        if (!skip_b) {
            fb_engine.render(b->st_b, tmp_l, tmp_r, chunk);
            float pk = 0.f;
            for (uint32_t k = 0; k < chunk; k++) {
                float bl = tmp_l[k], br = tmp_r[k];
                ol[k] += bl;
                or_[k] += br;
                float a = fabsf(bl), c = fabsf(br);
                if (a > pk) pk = a;
                if (c > pk) pk = c;
            }
            b->idle_frames[1] = (pk > 1e-6f) ? 0u : (b->idle_frames[1] + chunk);
        }
    }
}

void fb_board_block_done(fb_board_t *b, float load)
{
    fb_governor_t *g = &b->gov;
    b->blocks++;
    b->load = load;
    if (load > b->load_max) b->load_max = load;

    if (!b->st_b) {
        uint16_t limit = fb_chain_limit(b->st);
        if (load > g->load_hi) {
            b->late_blocks++;
            g->calm = 0;
            uint16_t next = limit > g->min + 2 ? (uint16_t)(limit - 2) : g->min;
            if (next != limit) fb_set_chain_limit(b->st, next);
        } else if (load < g->load_lo) {
            if (++g->calm >= g->calm_blocks && limit < FB_CHAINS) {
                fb_set_chain_limit(b->st, (uint16_t)(limit + 1));
                g->calm = 0;
            }
        } else {
            g->calm = 0;
        }
        return;
    }

    uint16_t limit = b->total_limit;
    if (load > g->load_hi) {
        b->late_blocks++;
        g->calm = 0;
        uint16_t next = limit > g->min + 2 ? (uint16_t)(limit - 2) : g->min;
        if (next != limit) {
            b->total_limit = next;
            apply_pool_split(b, fb_board_xfade(b));
        }
    } else if (load < g->load_lo) {
        if (++g->calm >= g->calm_blocks && limit < b->pool_max) {
            b->total_limit = (uint16_t)(limit + 1);
            apply_pool_split(b, fb_board_xfade(b));
            g->calm = 0;
        }
    } else {
        g->calm = 0;
    }
}

/* ---- presets by SysEx ---- */
typedef struct {
    fb_board_t *b;
    uint8_t side;
    bool ranger_on;
} apply_ctx_t;

static float preset_get(void *ctx, uint8_t t, uint16_t id)
{
    apply_ctx_t *a = ctx;
    if (t == 0) return fb_engine.get_param(side_st(a->b, a->side), id);
    uint8_t inst = 0;
    const gf_param_t *p = gf_param_find(&gf_host_params, id, &inst);
    if (!p) return 0.f;
    if (p->slot == GF_HOST_CHANNEL) return (float)side_ch_c(a->b, a->side)[inst];
    if (p->slot == GF_HOST_RANGER) return a->ranger_on ? 1.f : 0.f;
    return gf_param_default(p, inst);
}

static void preset_set(void *ctx, uint8_t t, uint16_t id, float plain)
{
    apply_ctx_t *a = ctx;
    if (t == 0) {
        fb_engine.set_param(side_st(a->b, a->side), id, plain);
        return;
    }
    uint8_t inst = 0;
    const gf_param_t *p = gf_param_find(&gf_host_params, id, &inst);
    if (!p) return;
    if (p->slot == GF_HOST_CHANNEL) side_ch(a->b, a->side)[inst] = (uint8_t)plain;
    else if (p->slot == GF_HOST_RANGER) a->ranger_on = plain >= 0.5f;
}

static size_t preset_extra_w(void *ctx, uint8_t *buf, size_t cap)
{
    apply_ctx_t *a = ctx;
    return fb_keymap_write(fb_keymap(side_st(a->b, a->side)), buf, cap);
}

static bool preset_extra_r(void *ctx, const uint8_t *buf, size_t len)
{
    apply_ctx_t *a = ctx;
    return fb_keymap_read(fb_keymap(side_st(a->b, a->side)), buf, len);
}

size_t fb_board_rx_byte(fb_board_t *b, uint8_t byte, uint8_t *blob, size_t blob_cap)
{
    /* Watch for the 7-byte Scene slot selector SysEx: F0 7D 'G' 'F' 04 <slot> F7. */
    if (byte == 0xF0u) {
        b->slot_watch = true;
        b->slot_len = 0;
        b->slot_buf[b->slot_len++] = byte;
    } else if (b->slot_watch && byte < 0xF8u) {
        if (b->slot_len < sizeof b->slot_buf) {
            b->slot_buf[b->slot_len++] = byte;
        } else {
            b->slot_watch = false;
        }
        if (byte == 0xF7u) {
            uint8_t sl = 0;
            if (b->slot_watch && gf_preset_sysex_slot(b->slot_buf, b->slot_len, &sl)) {
                b->syx_slot = sl;
                b->syx_slot_set = true;
            }
            b->slot_watch = false;
        } else if (byte >= 0x80u) {
            b->slot_watch = false;
        }
    }

    return gf_preset_rx_byte(&b->rx, byte, blob, blob_cap);
}

int fb_board_apply_blob(fb_board_t *b, uint8_t side, const uint8_t *blob, size_t n, app_config_t *ranger,
                        bool *ranger_on)
{
    side = (side && b->st_b) ? 1u : 0u;
    apply_ctx_t a = {b, side, false};
    gf_preset_io_t io = {"supersaw", {&fb_params, &gf_host_params}, &a, preset_get, preset_set, NULL, preset_extra_r,
                         NULL, NULL};
    bool has = false;
    void *st = side_st(b, side);
    fb_engine.all_off(st, true);
    if (!gf_preset_read(&io, blob, n, NULL, ranger, &has)) return 0;
    if (ranger_on) *ranger_on = a.ranger_on;
    /* Flag any currently held shared notes on `side` to re-trigger on the next render block. */
    for (uint8_t i = 0; i < b->n_held; i++) {
        if ((b->held[i].side & 1u) == side) {
            b->held[i].side = (uint8_t)(side | 0x80u);
        }
    }
    b->idle_frames[side] = 0;
    b->presets++;
    return has ? 2 : 1;
}

size_t fb_board_capture_blob(const fb_board_t *b, uint8_t side, const app_config_t *ranger, bool ranger_on,
                             uint8_t *blob, size_t blob_cap)
{
    side = (side && b->st_b) ? 1u : 0u;
    apply_ctx_t a = {(fb_board_t *)b, side, ranger_on};
    gf_preset_io_t io = {"supersaw", {&fb_params, &gf_host_params}, &a, preset_get, preset_set, preset_extra_w, NULL,
                         NULL, NULL};
    return gf_preset_write(&io, "SCENE", ranger, blob, blob_cap);
}

int fb_board_sysex(fb_board_t *b, uint8_t byte, uint8_t *blob, app_config_t *ranger, bool *ranger_on)
{
    size_t n = fb_board_rx_byte(b, byte, blob, GF_PRESET_MAX);
    if (!n) return 0;
    return fb_board_apply_blob(b, 0u, blob, n, ranger, ranger_on);
}

void fb_board_held_counts(const fb_board_t *b, uint32_t *count_a, uint32_t *count_b)
{
    uint32_t ca = 0, cb = 0;
    for (uint8_t i = 0; i < b->n_held; i++) {
        if ((b->held[i].side & 1u) == 0u) ca++;
        else cb++;
    }
    if (count_a) *count_a = ca;
    if (count_b) *count_b = cb;
}
