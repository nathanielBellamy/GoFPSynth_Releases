#ifndef MR_NO_SCENES
#include "mr_scenes.h"

#include <string.h>

static uint32_t scene_xorshift(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *s = x;
}

static bool held_get(const uint8_t h[APP_MAX_PORTS][16][MIDI_NOTE_COUNT / 8], uint8_t port, uint8_t ch, uint8_t note)
{
    return (h[port][ch][note >> 3] >> (note & 7u)) & 1u;
}
static void held_set(uint8_t h[APP_MAX_PORTS][16][MIDI_NOTE_COUNT / 8], uint8_t port, uint8_t ch, uint8_t note)
{
    h[port][ch][note >> 3] |= (uint8_t)(1u << (note & 7u));
}
static void held_clr(uint8_t h[APP_MAX_PORTS][16][MIDI_NOTE_COUNT / 8], uint8_t port, uint8_t ch, uint8_t note)
{
    h[port][ch][note >> 3] &= (uint8_t)~(1u << (note & 7u));
}

void mr_scene_mix_init(mr_scene_mix_t *m, bool allow_overlap)
{
    memset(m, 0, sizeof *m);
    m->rng = 0x5A17C3E1u;
    m->allow_overlap = allow_overlap;
}

void mr_scene_mix_set_xfade(mr_scene_mix_t *m, uint16_t xfade)
{
    m->xfade = xfade > MR_SCENE_XFADE_MAX ? MR_SCENE_XFADE_MAX : xfade;
}

bool mr_scene_mix_filter(mr_scene_mix_t *m, uint8_t side, uint8_t port, const uint8_t *data, uint8_t len)
{
    if (len == 0 || side > 1u || port >= APP_MAX_PORTS) return false;
    uint8_t st = data[0];
    uint8_t dom = (uint8_t)(m->xfade <= (MR_SCENE_XFADE_MAX / 2u) ? 0u : 1u);
    if (st >= 0xF0u) {
        return side == dom; /* real-time clock, transport, SysEx: once, from dominant side */
    }
    uint8_t type = st & 0xF0u;
    uint8_t ch = st & 0x0Fu;
    if (type == MIDI_NOTE_ON && len >= 3 && (data[2] & 0x7Fu) > 0) {
        uint8_t note = data[1] & 0x7Fu;
        uint16_t prob = side == 0u ? (uint16_t)(MR_SCENE_XFADE_MAX - m->xfade) : m->xfade;
        bool pass = prob >= MR_SCENE_XFADE_MAX ||
                    (prob > 0 && (scene_xorshift(&m->rng) % MR_SCENE_XFADE_MAX) < prob);
        if (!pass) return false;
        bool was_self = held_get(m->held[side], port, ch, note);
        bool was_other = !m->allow_overlap && held_get(m->held[side ^ 1u], port, ch, note);
        held_set(m->held[side], port, ch, note);
        return !was_self && !was_other;
    }
    if (type == MIDI_NOTE_OFF || (type == MIDI_NOTE_ON && len >= 3 && (data[2] & 0x7Fu) == 0)) {
        uint8_t note = data[1] & 0x7Fu;
        if (!held_get(m->held[side], port, ch, note)) return false;
        held_clr(m->held[side], port, ch, note);
        return m->allow_overlap || !held_get(m->held[side ^ 1u], port, ch, note);
    }
    if (type == MIDI_CONTROL_CHANGE && len >= 3 &&
        (data[1] == MIDI_CC_ALL_NOTES_OFF || data[1] == MIDI_CC_ALL_SOUND_OFF)) {
        memset(m->held[side][port][ch], 0, MIDI_NOTE_COUNT / 8);
        return side == dom;
    }
    /* CCs, pitch bend, aftertouch, program change: avoid doubling across scenes. */
    return side == dom;
}

void mr_scene_mix_flush_side(mr_scene_mix_t *m, uint8_t side, mr_scene_emit_fn emit, void *ctx)
{
    if (side > 1u) return;
    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        for (uint8_t ch = 0; ch < 16; ch++) {
            for (uint8_t b = 0; b < MIDI_NOTE_COUNT / 8; b++) {
                uint8_t bits = m->held[side][p][ch][b];
                if (!bits) continue;
                m->held[side][p][ch][b] = 0;
                for (uint8_t k = 0; k < 8; k++) {
                    if (!((bits >> k) & 1u)) continue;
                    uint8_t note = (uint8_t)(b * 8u + k);
                    if (m->allow_overlap || !held_get(m->held[side ^ 1u], p, ch, note)) {
                        uint8_t msg[3] = {(uint8_t)(MIDI_NOTE_OFF | ch), note, 0};
                        if (emit) emit(ctx, p, msg, 3);
                    }
                }
            }
        }
    }
}

void mr_scene_mix_flush_all(mr_scene_mix_t *m, mr_scene_emit_fn emit, void *ctx)
{
    mr_scene_mix_flush_side(m, 0, emit, ctx);
    mr_scene_mix_flush_side(m, 1, emit, ctx);
}

uint32_t mr_scene_mix_sounding(const mr_scene_mix_t *m)
{
    uint32_t total = 0;
    for (uint8_t p = 0; p < APP_MAX_PORTS; p++) {
        for (uint8_t ch = 0; ch < 16; ch++) {
            for (uint8_t b = 0; b < MIDI_NOTE_COUNT / 8; b++) {
                uint8_t a = m->held[0][p][ch][b], c = m->held[1][p][ch][b];
                if (m->allow_overlap) {
                    for (uint8_t x = a; x; x &= (uint8_t)(x - 1u)) total++;
                    for (uint8_t x = c; x; x &= (uint8_t)(x - 1u)) total++;
                } else {
                    for (uint8_t x = (uint8_t)(a | c); x; x &= (uint8_t)(x - 1u)) total++;
                }
            }
        }
    }
    return total;
}

void mr_scene_capture(const app_t *app, mr_scene_t *dst)
{
    dst->cfg = *app_config(app);
    dst->memory = *app_memory(app);
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        dst->patterns[p] = *app_pattern(app, p);
    }
    dst->used = 1;
}

void mr_scene_apply(app_t *app, const mr_scene_t *src)
{
    app_apply_settings(app, &src->cfg);
    app_set_memory(app, &src->memory);
    for (uint8_t p = 0; p < CHORD_MAX_PARTS; p++) {
        app_set_pattern(app, p, &src->patterns[p]);
    }
}

size_t mr_scene_to_sysex(const mr_scene_t *s, uint8_t *out, size_t cap)
{
    app_mask_t all = (app_mask_t)((1u << CHORD_MAX_PARTS) - 1u);
    return settings_dump_sysex(&s->cfg, s->patterns, all, out, cap);
}

bool mr_scene_from_sysex(mr_scene_t *s, const uint8_t *msgs, size_t len)
{
    if (!settings_from_sysex(&s->cfg, msgs, len)) return false;
    memset(s->patterns, 0, sizeof s->patterns);
    /* Also parse any pattern chunk streams appended after the settings messages. */
    uint8_t rx[APP_PATTERN_RX_MAX];
    size_t rx_len = 0;
    uint8_t rx_port = APP_NO_PART, rx_next = 0;
    for (size_t i = 0; i < len;) {
        if (msgs[i] != MIDI_SYSEX_START) {
            i++;
            continue;
        }
        size_t e = i + 1;
        while (e < len && msgs[e] != MIDI_SYSEX_END) e++;
        if (e >= len) break;
        const uint8_t *m = msgs + i;
        size_t mlen = e - i + 1;
        i = e + 1;
        uint8_t port = 0, chunk = 0, count = 0;
        size_t n = 0;
        uint8_t tmp[SETTINGS_PATTERN_CHUNK];
        if (!settings_pattern_chunk(m, mlen, &port, &chunk, &count, tmp, &n)) continue;
        if (port >= CHORD_MAX_PARTS) continue;
        if (chunk == 0) {
            rx_port = port;
            rx_next = 0;
            rx_len = 0;
        }
        if (port == rx_port && chunk == rx_next && rx_len + n <= sizeof rx) {
            memcpy(rx + rx_len, tmp, n);
            rx_len += n;
            rx_next++;
            if (rx_next == count) {
                chord_pattern_t pat;
                if (settings_read_pattern(&pat, rx, rx_len)) s->patterns[port] = pat;
                rx_port = APP_NO_PART;
                rx_next = 0;
                rx_len = 0;
            }
        } else {
            rx_port = APP_NO_PART;
            rx_next = 0;
            rx_len = 0;
        }
    }
    s->used = 1;
    return true;
}

bool mr_scene_sysex_slot(const uint8_t *msg, size_t len, uint8_t *slot)
{
    if (len != 7 || msg[0] != MIDI_SYSEX_START || msg[1] != SETTINGS_SYSEX_ID || msg[2] != 'M' ||
        msg[3] != 'R' || msg[4] != MR_SCENE_SYSEX_SLOT || msg[6] != MIDI_SYSEX_END) {
        return false;
    }
    if (msg[5] >= MR_SCENE_COUNT) return false;
    if (slot) *slot = msg[5];
    return true;
}
#endif /* MR_NO_SCENES */
