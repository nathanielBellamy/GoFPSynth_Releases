/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 *
 * fm1_ui.c - Four-menu UI for midi-ranger on the M-VAVE FM-1 (replaces app/screen.c).
 *
 * Press FX + GLO simultaneously to cycle the 4 top-level menus:
 *   1. MIDI-RANGER  Enable/disable/edit synth parts, pick FM-1 engine & preset per part,
 *                   conduct chords on keys, GLO tap = solo active part (drums keep playing).
 *   2. VOICE        Standard FM-1 synth editor for Synth Voices 1..7 (DX7, 303, PSG, Pluck),
 *                   keys play selected voice raw, GLO tap = solo active synth voice (drums play).
 *   3. DRUM         Dedicated Track 8 (Ch 10) 11-voice 808 drum machine & 64-step sequencer,
 *                   SEQ toggles 16-white-key step entry vs live pad play, GLO tap = solo active
 *                   drum voice among the 11 drums (synth voices keep playing).
 *   4. MIX          18-voice mixer (Synth Voices 1..7 + 808 Drum Voices 1..11): Mute, Solo,
 *                   Gain, Pan, Cutoff (incl. DX7 modulator brightness), sends, and Master FX.
 *
 * Hardware controls match the physical FM-1 silkscreen everywhere:
 *   SELECT (enc 0)  Active Part / Synth Voice / Drum Voice / Mix Channel
 *   ALGO   (enc 1)  Sub-page within the current menu
 *   K1..K4 (enc 2..5) The 4 parameters shown at the bottom of the screen
 *   PRESETS(enc 6)  FM-1 Preset (Ranger/Voice), Step Cursor (Drum), Bank / FX page (Mix)
 *   MASTER (knob)   Global output volume
 */
#include <string.h>

#include "fm1.h"
#include "instrument.h"
#include "midi_ranger/mr_fm1.h"
#include "midi_ranger/mr_fm1_glue.h"
#include "midi_ranger/panel.h"
#include "midi_ranger/params.h"
#include "midi_ranger/strbuf.h"

enum { OCT_DOWN, OCT_UP, FX, SCL, ENV, LFO, EDIT, GLO, HOME, SAVE, ARP, SEQ, PLAY, REC };
#define BTN(b) (1U << (b))

enum { M_RANGER, M_VOICE, M_DRUM, M_MIX, M_COUNT };
enum { MODAL_NONE, MODAL_PROJECT, MODAL_BLE };
enum { COLS = 20, ROWS = 15, CELL_W = 12, CELL_H = 16 };
enum { A_TEXT, A_DIM, A_ACCENT, A_INVERT };
enum { HOLD_MS = 600 };
enum { SYNTH_COUNT = MR_FM1_SYNTH_VOICES, DRUM_TRACK = MR_FM1_DRUM_TRACK, MIX_CHANNELS = SYNTH_COUNT + GROOVE_DRUMS };

enum {
    VP_HOME,
    VP_DX7_TUNE, VP_DX7_MODE, VP_DX7_RATE, VP_DX7_LVL, VP_DX7_SCL, VP_DX7_CRV,
    VP_DX7_PRATE, VP_DX7_PLVL, VP_DX7_ENV, VP_DX7_LFO1, VP_DX7_LFO2, VP_DX7_FX,
    VP_TONE_1, VP_TONE_2, VP_TONE_3, VP_TONE_LFO, VP_TONE_FX
};
enum { DP_SEQ, DP_SOUND, DP_FX };
enum {
    RP_PART = 0, RP_VOICE1, RP_VOICE2, RP_RHYTHM, RP_GROOVE, RP_FEEL, RP_CHANCE, RP_RANDOM,
    RP_ECHO, RP_VINTAGE, RP_PATTERN, RP_PAT2, RP_DEST, RP_DETECT, RP_ENS1, RP_ENS2,
    RP_COUNT
};

static const uint8_t white_keys[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};
static const uint8_t edit_keys[10] = {1, 3, 5, 8, 10, 13, 15, 17, 20, 22};
static const uint8_t synth_engines[4] = {GROOVE_DX7, GROOVE_303, GROOVE_PSG, GROOVE_PLUCK};
static const char src_short_pool[] = "DX7\0" "303\0" "808\0" "PSG\0" "PLK\0" "SMP";

/* Bit i = 1 when OP(i+1) is a carrier in DX7 algorithm 0..31 (from FM1 Open's layout). */
static const uint8_t dx7_carriers[32] = {
    0x05, 0x05, 0x09, 0x09, 0x15, 0x15, 0x05, 0x05, 0x05, 0x09, 0x09, 0x05, 0x05, 0x05, 0x05, 0x01,
    0x01, 0x01, 0x19, 0x0B, 0x1B, 0x1D, 0x1B, 0x1F, 0x1F, 0x0B, 0x0B, 0x25, 0x17, 0x27, 0x1F, 0x3F
};

/* 5x7 font, ASCII 32..126, one byte per column, bit 0 = top. */
static const uint8_t font[95][5] = {
    {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},{0x14,0x7F,0x14,0x7F,0x14},
    {0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},
    {0x00,0x1C,0x22,0x41,0x00},{0x00,0x41,0x22,0x1C,0x00},{0x08,0x2A,0x1C,0x2A,0x08},{0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},
    {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},{0x00,0x56,0x36,0x00,0x00},
    {0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},{0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},
    {0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},{0x3E,0x41,0x49,0x49,0x7A},
    {0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},
    {0x7F,0x40,0x40,0x40,0x40},{0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},
    {0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
    {0x63,0x14,0x08,0x14,0x63},{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},{0x40,0x40,0x40,0x40,0x40},
    {0x00,0x01,0x02,0x04,0x00},{0x20,0x54,0x54,0x54,0x78},{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},
    {0x38,0x44,0x44,0x48,0x7F},{0x38,0x54,0x54,0x54,0x18},{0x08,0x7E,0x09,0x01,0x02},{0x0C,0x52,0x52,0x52,0x3E},
    {0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},{0x20,0x40,0x44,0x3D,0x00},{0x7F,0x10,0x28,0x44,0x00},
    {0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},{0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},
    {0x7C,0x14,0x14,0x14,0x08},{0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
    {0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},{0x3C,0x40,0x30,0x40,0x3C},
    {0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},{0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},
    {0x00,0x00,0x7F,0x00,0x00},{0x00,0x41,0x36,0x08,0x00},{0x08,0x04,0x08,0x10,0x08}
};
static const uint16_t colours[4][2] = {{0x0000, 0xFFFF}, {0x0000, 0x8410}, {0x0000, 0x07FF}, {0xF507, 0x0000}};

static char grid[ROWS][COLS];
static uint8_t attr[ROWS][COLS];
static uint32_t row_sum[ROWS];
static uint16_t band[FM1_SCREEN_WIDTH * CELL_H];

static mr_fm1_t *mr;
static uint8_t menu, modal;
static uint8_t mr_page, voice_page, drum_view, drum_seq_page, drum_snd_page, mix_fx, mix_fx_page, mix_send_dly;
static uint8_t sel_voice, sel_op, sel_drum, drum_cursor, drum_seq_mode, drum_follow, mix_ch;
static uint8_t dest_part, dest_port, dest_chan;
static uint8_t project_slot, project_save, ble_device;
static int8_t octave;

static uint8_t synth_mute, synth_solo, mem_synth_mute, mem_synth_solo;
static uint16_t drum_mute, drum_solo, mem_drum_mute, mem_drum_solo;
static uint8_t drum_level[GROOVE_DRUMS];
static uint8_t synth_pan[SYNTH_COUNT];
static uint8_t dx7_cut[SYNTH_COUNT];
static uint8_t dx7_base[SYNTH_COUNT][6];
static uint16_t ranger_saved_solo;
static uint8_t edit_solo;
static uint32_t seen_project_rev;

static uint8_t key_note[27], key_chan[27];
static uint32_t prev_keys, blocked_keys, prev_buttons;
static uint32_t arp_ms, op_hold_ms, notice_until;
static uint8_t arp_down, arp_used, fg_used, home_used, edit_used, oct_used, recording;
static uint8_t op_hold_idx, op_hold_done;
static char master_buf[16];
static const char *notice;
static uint64_t leds_shown;
static uint8_t tmp_patch[156];

/* ---- compact string & formatting helpers ------------------------------------------- */

static const char *nth_str(const char *pool, unsigned n)
{
    while (n--) pool += strlen(pool) + 1;
    return pool;
}

static const char *src_name(unsigned type) { return nth_str(src_short_pool, type % GROOVE_SOURCES); }

static int clamp_i(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void set_str(char *dst, size_t cap, const char *s)
{
    strbuf_t b = sb_init(dst, cap);
    sb_str(&b, s);
}

static void set_int(char *dst, size_t cap, int v, bool plus)
{
    strbuf_t b = sb_init(dst, cap);
    sb_int(&b, v, plus);
}

static void set_kv(char n[10], char v[12], const char *lbl, const char *val)
{
    set_str(n, 10, lbl);
    set_str(v, 12, val);
}

static void set_kv_int(char n[10], char v[12], const char *lbl, int val, bool plus)
{
    set_str(n, 10, lbl);
    set_int(v, 12, val, plus);
}

static void put(unsigned row, unsigned col, const char *s, unsigned a)
{
    if (row >= ROWS || !s) return;
    for (; *s && col < COLS; ++s, ++col) {
        grid[row][col] = *s;
        attr[row][col] = (uint8_t)a;
    }
}

static void put_int(unsigned row, unsigned col, int v, bool plus, unsigned a)
{
    char b[12];
    set_int(b, sizeof b, v, plus);
    put(row, col, b, a);
}

static void fmt_pan(char b[12], unsigned pan)
{
    strbuf_t s = sb_init(b, 12);
    if (pan == 64) sb_char(&s, 'C');
    else { sb_char(&s, pan < 64 ? 'L' : 'R'); sb_int(&s, pan < 64 ? 64 - (int)pan : (int)pan - 64, false); }
}

static void fmt_note(char b[12], unsigned note)
{
    static const char nn[] = "C\0C#\0D\0D#\0E\0F\0F#\0G\0G#\0A\0A#\0B";
    strbuf_t s = sb_init(b, 12);
    sb_str(&s, nth_str(nn, note % 12U));
    sb_int(&s, (int)(note / 12U) - 1, false);
}

static void say(const char *text, uint32_t now)
{
    notice = text;
    notice_until = now + 1800U;
}

static void flush(void)
{
    unsigned sent = 0;
    for (unsigned r = 0; r < ROWS && sent < 5; ++r) {
        uint32_t sum = 2166136261U;
        for (unsigned c = 0; c < COLS; ++c)
            sum = (sum ^ (uint8_t)grid[r][c] ^ ((uint32_t)attr[r][c] << 8)) * 16777619U;
        if (sum == row_sum[r]) continue;
        for (unsigned c = 0; c < COLS; ++c) {
            unsigned ch = (uint8_t)grid[r][c], a = attr[r][c];
            const uint8_t *g = font[ch >= 32 && ch < 127 ? ch - 32 : 0];
            for (unsigned x = 0; x < CELL_W; ++x)
                for (unsigned y = 0; y < CELL_H; ++y) {
                    unsigned gx = x / 2, gy = y / 2 - 1;
                    unsigned on = gx < 5 && y >= 2 && gy < 7 && ((g[gx] >> gy) & 1U);
                    band[y * FM1_SCREEN_WIDTH + c * CELL_W + x] = colours[a][on];
                }
        }
        fm1_screen_blit(0, r * CELL_H, FM1_SCREEN_WIDTH, CELL_H, band, FM1_SCREEN_WIDTH * CELL_H);
        row_sum[r] = sum;
        ++sent;
    }
}

static void draw_knobs(const char n[4][10], const char v[4][12])
{
    for (unsigned k = 0; k < 4; ++k) {
        unsigned r = 11 + (k / 2) * 2, c = (k & 1U) * 10;
        char tag[4] = {'K', (char)('1' + k), ':', 0};
        put(r, c, tag, A_DIM);
        if (!n[k][0]) continue;
        put(r, c + 3, n[k], A_DIM);
        put(r + 1, c, v[k], A_ACCENT);
    }
}

/* ---- engine state, track layout & isolated solo / mixer ---------------------------- */

static bool is_synth_type(unsigned type)
{
    return type == GROOVE_DX7 || type == GROOVE_303 || type == GROOVE_PSG || type == GROOVE_PLUCK;
}

static void capture_dx7_base(unsigned t)
{
    if (t >= SYNTH_COUNT || groove_source_type(t) != GROOVE_DX7 || groove_fm_copy(t, tmp_patch, NULL)) return;
    for (unsigned op = 0; op < 6; ++op) dx7_base[t][op] = tmp_patch[(5U - op) * 21U + 16U];
    dx7_cut[t] = 64;
}

static void apply_dx7_cutoff(unsigned t)
{
    if (t >= SYNTH_COUNT || groove_source_type(t) != GROOVE_DX7 || groove_fm_copy(t, tmp_patch, NULL)) return;
    uint8_t carriers = dx7_carriers[tmp_patch[134] & 31U];
    uint8_t mod_mask = carriers == 0x3FU ? 0x38U : (uint8_t)(~carriers & 0x3FU);
    unsigned cut = dx7_cut[t];
    for (unsigned op = 0; op < 6; ++op) {
        if (!((mod_mask >> op) & 1U)) continue;
        unsigned base = dx7_base[t][op];
        unsigned want = cut <= 64U ? (base * cut + 32U) / 64U
                                   : base + ((99U - base) * (cut - 64U) + 31U) / 63U;
        if (want > 99U) want = 99U;
        unsigned prm = (5U - op) * 21U + 16U;
        int diff = (int)want - (int)tmp_patch[prm];
        if (diff) groove_fm_edit(t, prm, diff);
    }
}

static void send_pan(unsigned t, uint8_t pan)
{
    if (t >= SYNTH_COUNT) return;
    synth_pan[t] = pan;
    uint8_t m[3] = {(uint8_t)(0xB0U | (groove_midi_input_channel(t) & 15U)), 10, pan};
    (void)groove_midi_local_direct(m, 3);
}

static unsigned find_drum_param(unsigned d, const char *want)
{
    unsigned n = groove_tone_count(DRUM_TRACK, d);
    for (unsigned i = 0; i < n; ++i) {
        const fm1_param_t *p = groove_tone_parameter(DRUM_TRACK, d, i);
        if (p && strcmp(p->name, want) == 0) return i;
    }
    return 0xFFU;
}

static void sync_from_engine(void)
{
    for (unsigned t = 0; t < SYNTH_COUNT; ++t) {
        if (!is_synth_type(groove_source_type(t))) (void)groove_source_set(t, GROOVE_DX7);
        capture_dx7_base(t);
        synth_pan[t] = 64;
    }
    if (groove_source_type(DRUM_TRACK) != GROOVE_808) (void)groove_source_set(DRUM_TRACK, GROOVE_808);

    synth_mute = synth_solo = 0;
    drum_mute = drum_solo = 0;
    for (unsigned t = 0; t < GROOVE_TRACKS; ++t) {
        struct groove_view gv;
        groove_get_view(t, 0, &gv);
        if (gv.solo) groove_mix_toggle(t, 1);
        if (t < SYNTH_COUNT && gv.muted) synth_mute |= (uint8_t)(1U << t);
        if (t == DRUM_TRACK && gv.muted) groove_mix_toggle(DRUM_TRACK, 0);
    }
    uint8_t vals[GROOVE_TONE_PARAMS];
    for (unsigned d = 0; d < GROOVE_DRUMS; ++d)
        drum_level[d] = !groove_tone_copy(DRUM_TRACK, d, vals) ? vals[0] : 64;
    seen_project_rev = groove_project_revision();
}

static void apply_ranger_edit_solo(bool on)
{
    for (unsigned p = 0; p < CHORD_MAX_PARTS; ++p) {
        uint8_t v = on ? (p == mr->edit_part ? 1U : 0U) : (uint8_t)((ranger_saved_solo >> p) & 1U);
        mr_fm1_param_set(mr, (uint16_t)(PARAM_ID_PART_SOLO + p), v);
    }
}

static bool synth_audible(unsigned t)
{
    if (t >= SYNTH_COUNT) return false;
    if (menu == M_VOICE && edit_solo) return t == sel_voice;
    bool any_solo = (synth_solo | drum_solo) != 0;
    return (!any_solo || ((synth_solo >> t) & 1U)) && !((synth_mute >> t) & 1U);
}

static bool drum_audible(unsigned d)
{
    if (d >= GROOVE_DRUMS) return true;
    if (menu == M_DRUM && edit_solo && sel_drum < GROOVE_DRUMS) return d == sel_drum;
    bool any_solo = (synth_solo | drum_solo) != 0;
    return (!any_solo || ((drum_solo >> d) & 1U)) && !((drum_mute >> d) & 1U);
}

static void apply_mix(void)
{
    if (menu == M_RANGER && edit_solo) apply_ranger_edit_solo(true);
    for (unsigned t = 0; t < SYNTH_COUNT; ++t) {
        struct groove_view gv;
        groove_get_view(t, 0, &gv);
        if (gv.solo) groove_mix_toggle(t, 1);
        if (gv.muted != (unsigned)!synth_audible(t)) groove_mix_toggle(t, 0);
    }
    struct groove_view dv;
    groove_get_view(DRUM_TRACK, 0, &dv);
    if (dv.solo) groove_mix_toggle(DRUM_TRACK, 1);
    if (dv.muted) groove_mix_toggle(DRUM_TRACK, 0);

    uint8_t vals[GROOVE_TONE_PARAMS];
    for (unsigned d = 0; d < GROOVE_DRUMS; ++d) {
        unsigned want = drum_audible(d) ? drum_level[d] : 0U;
        if (!groove_tone_copy(DRUM_TRACK, d, vals) && want != vals[0])
            groove_tone_edit(DRUM_TRACK, d, 0, (int)want - (int)vals[0]);
    }
}

static void set_edit_solo(bool on)
{
    if (edit_solo == on) return;
    if (menu == M_RANGER) {
        if (on) {
            ranger_saved_solo = 0;
            for (unsigned p = 0; p < CHORD_MAX_PARTS; ++p)
                if (mr_fm1_param_get(mr, (uint16_t)(PARAM_ID_PART_SOLO + p)))
                    ranger_saved_solo |= (uint16_t)(1U << p);
        } else apply_ranger_edit_solo(false);
    }
    edit_solo = (uint8_t)on;
    apply_mix();
}

static void set_synth_engine(unsigned t, int delta)
{
    if (t >= SYNTH_COUNT || !delta) return;
    unsigned cur = groove_source_type(t), idx = 0;
    for (unsigned i = 0; i < 4; ++i) if (synth_engines[i] == cur) idx = i;
    unsigned next = synth_engines[((int)idx + delta % 4 + 4) % 4];
    if (next != cur && groove_source_set(t, next) == 0) {
        capture_dx7_base(t);
        send_pan(t, synth_pan[t]);
        apply_mix();
    }
}

static unsigned part_voice(unsigned part)
{
    const app_config_t *c = app_config(&mr->app);
    for (unsigned d = 0; d < c->dest_count; ++d)
        if (c->dest[d].part == part && c->dest[d].port == MR_FM1_PORT_INTERNAL && c->dest[d].channel < SYNTH_COUNT)
            return c->dest[d].channel;
    return 0xFFU;
}

static void dx7_name(unsigned t, char out[11])
{
    memset(out, 0, 11);
    if (t >= SYNTH_COUNT || groove_source_type(t) != GROOVE_DX7 || groove_fm_copy(t, tmp_patch, NULL)) return;
    for (unsigned i = 0; i < 10; ++i) {
        uint8_t c = tmp_patch[145 + i];
        out[i] = c >= 32 && c < 127 ? (char)c : ' ';
    }
}

/* ---- keys -------------------------------------------------------------------------- */

static void send_key_msg(uint8_t status, uint8_t a, uint8_t b, bool direct)
{
    const uint8_t m[3] = {status, a, b};
    if (direct) (void)groove_midi_local_direct(m, 3);
    else (void)groove_midi_local(m, 3);
}

static void release_keys(void)
{
    for (unsigned k = 0; k < 27; ++k)
        if (key_note[k] != 0xFFU) {
            send_key_msg((uint8_t)(0x80U | (key_chan[k] & 0x0FU)), key_note[k], 0, (key_chan[k] & 0x80U) != 0);
            key_note[k] = 0xFFU;
        }
}

static void stop_recording(void)
{
    if (!recording) return;
    recording = 0;
    groove_edit_record(0, DRUM_TRACK, drum_cursor);
}

void groove_midi_panel_reset(void) { memset(key_note, 0xFF, sizeof key_note); }

/* ---- Menu 1: MIDI-RANGER ----------------------------------------------------------- */

static const char ranger_titles[] =
    "PART\0VOICE 1\0VOICE 2\0RHYTHM\0GROOVE\0FEEL\0CHANCE\0RANDOM\0ECHO\0VINTAGE\0PATTERN\0PAT 2\0DEST\0DETECT\0ENS 1\0ENS 2";

/* Frozen first-instance param IDs per page x 4 knobs (0xFFFF = custom / unused). */
static const uint16_t ranger_ids[RP_COUNT][4] = {
    {0xFFFF, 0xFFFF, 0xFFFF, PARAM_ID_PART_GAIN},
    {4, 20, 36, 52},           /* VOICE 1: plays, inversion, octave, voices */
    {698, 714, 0xFFFF, 0xFFFF},/* VOICE 2: harmony, harmony_mode */
    {68, 84, 100, 116},        /* RHYTHM: rhythm, rate, gate, span */
    {270, 132, 286, 682},      /* GROOVE: swing, strum, strum_dir, nudge */
    {238, 302, 254, 321},      /* FEEL: velocity, balance, humanize, reach */
    {337, 353, 449, 465},      /* CHANCE: chance, cond, lock, seed */
    {385, 401, 417, 433},      /* RANDOM: rand_oct, rand_note, ratchet, ratchet_max */
    {154, 170, 186, 202},      /* ECHO: follow, delay, shift, level */
    {482, 498, 514, 369},      /* VINTAGE: vintage, drift, bend_range, neighbor */
    {530, 546, 582, 618},      /* PATTERN: clock, pat_length, seq_mode, seq_shift */
    {598, 614, PARAM_ID_LATCH, 1},    /* PAT 2: seq_gate, pat.reset, hold, chords */
    {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF}, /* DEST */
    {235, 236, 237, 320},      /* DETECT: mode, key, scale, reach */
    {148, 149, 150, 151},      /* ENS 1: pattern, deal, rate, gate */
    {153, 152, 319, 2}         /* ENS 2: density, span, swing, settle */
};

static const param_desc_t *ranger_param(unsigned pg, unsigned k)
{
    uint16_t id = ranger_ids[pg][k];
    return id == 0xFFFFU ? NULL : param_find(id, NULL);
}

static void dest_sync_cursor(void)
{
    if (dest_part == mr->edit_part) return;
    dest_part = mr->edit_part;
    const app_config_t *c = app_config(&mr->app);
    for (uint8_t i = 0; i < c->dest_count; ++i)
        if (c->dest[i].part == dest_part) {
            dest_port = c->dest[i].port;
            dest_chan = c->dest[i].channel;
            return;
        }
    dest_port = dest_part < SYNTH_COUNT ? MR_FM1_PORT_INTERNAL : MR_FM1_PORT_USB;
    dest_chan = dest_part < SYNTH_COUNT ? dest_part : (dest_part & 15U);
}

static void ranger_knob_edit(unsigned k, int delta)
{
    uint8_t part = mr->edit_part;
    if (mr_page == RP_PART && k < 3) {
        unsigned v = part_voice(part);
        if (k == 0) mr_fm1_param_set(mr, (uint16_t)(PARAM_ID_PART_MUTE + part), delta > 0 ? 0U : 1U);
        else if (k == 1 && v < SYNTH_COUNT) { release_keys(); set_synth_engine(v, delta); }
        else if (k == 2 && v < SYNTH_COUNT) { groove_control_edit(v, delta, 0, 0); capture_dx7_base(v); }
        return;
    }
    if (mr_page == RP_DEST) {
        dest_sync_cursor();
        const app_config_t *c = app_config(&mr->app);
        int at = app_dest_find(c->dest, c->dest_count, part, dest_port, dest_chan);
        if (k == 0) {
            dest_port = (uint8_t)clamp_i((int)dest_port + delta, MR_FM1_PORT_INTERNAL, MR_FM1_PORT_BLE);
            if (dest_port == MR_FM1_PORT_INTERNAL && dest_chan >= SYNTH_COUNT) dest_chan = SYNTH_COUNT - 1;
        } else if (k == 1) {
            dest_chan = (uint8_t)clamp_i((int)dest_chan + delta, 0, dest_port == MR_FM1_PORT_INTERNAL ? SYNTH_COUNT - 1 : 15);
        } else if (k == 2) {
            if ((delta > 0) != (at >= 0)) mr_fm1_dest_toggle(mr, part, dest_port, dest_chan);
        } else if (k == 3 && at >= 0) {
            mr_fm1_dest_octave(mr, part, dest_port, dest_chan, delta);
        }
        return;
    }
    const param_desc_t *d = ranger_param(mr_page, k);
    if (!d) return;
    uint16_t id = param_edit_id(d, part);
    int cur = mr_fm1_param_get(mr, id), next = clamp_i(cur + delta, 0, (int)d->count - 1);
    if (next != cur) {
        mr_fm1_param_set(mr, id, (uint8_t)next);
        if (menu == M_RANGER && edit_solo) apply_ranger_edit_solo(true);
    }
}

static const char psg_modes_pool[] = "YM\0AY\0NOISE\0MIX";

static void draw_ranger(void)
{
    char chord[24];
    mr_panel_chord_name(app_harmony(&mr->app), chord, sizeof chord);
    put(1, 0, "P", A_DIM);
    const app_config_t *cfg = app_config(&mr->app);
    for (unsigned p = 0; p < SYNTH_COUNT; ++p) {
        char d[2] = {(char)('1' + p), 0};
        put(1, 2 + p * 2, d, p == mr->edit_part ? A_INVERT : cfg->chord.parts[p].mute ? A_DIM : A_TEXT);
    }
    put(1, 16, chord, A_ACCENT);

    uint8_t part = mr->edit_part;
    unsigned v = part_voice(part);
    bool muted = cfg->chord.parts[part].mute != 0;
    put(2, 0, "PART", A_DIM);
    put_int(2, 5, (int)part + 1, false, A_TEXT);
    put(2, 8, muted ? "OFF" : "ON", muted ? A_DIM : A_ACCENT);
    if (v < SYNTH_COUNT) {
        struct groove_view gv;
        groove_get_view(v, 0, &gv);
        put(2, 12, "->V", A_DIM);
        put_int(2, 15, (int)v + 1, false, A_TEXT);
        put(2, 17, src_name(gv.type), A_TEXT);
    } else put(2, 12, "EXT/OFF", A_DIM);

    char kn[4][10] = {{0}}, kv[4][12] = {{0}};
    if (mr_page == RP_PART) {
        for (unsigned p = 0; p < SYNTH_COUNT; ++p) {
            unsigned r = 4 + p, pv = part_voice(p);
            bool sel = p == part, on = !cfg->chord.parts[p].mute;
            unsigned a = sel ? A_INVERT : on ? A_TEXT : A_DIM;
            if (sel) put(r, 0, "                    ", A_INVERT);
            put_int(r, 0, (int)p + 1, false, a);
            put(r, 2, on ? "ON" : "--", a);
            if (pv < SYNTH_COUNT) {
                struct groove_view gv;
                groove_get_view(pv, 0, &gv);
                put(r, 5, src_name(gv.type), a);
                char nm[11];
                if (gv.type == GROOVE_DX7) { dx7_name(pv, nm); put(r, 9, nm, a); }
                else put(r, 9, gv.type == GROOVE_303 ? (gv.program ? "SQUARE" : "SAW")
                             : gv.type == GROOVE_PSG ? nth_str(psg_modes_pool, gv.program & 3U) : "PLUCK", a);
            } else put(r, 5, "NO INTERNAL", a);
        }
        set_kv(kn[0], kv[0], "Enable", muted ? "OFF" : "ON");
        if (v < SYNTH_COUNT) {
            struct groove_view gv;
            groove_get_view(v, 0, &gv);
            set_kv(kn[1], kv[1], "Engine", src_name(gv.type));
            set_str(kn[2], 10, "Preset");
            strbuf_t s = sb_init(kv[2], 12);
            sb_int(&s, (int)gv.program + 1, false);
            if (gv.type == GROOVE_DX7) {
                char nm[11]; dx7_name(v, nm); nm[6] = 0;
                sb_char(&s, ' '); sb_str(&s, nm);
            }
        } else {
            set_kv(kn[1], kv[1], "Engine", "--");
            set_kv(kn[2], kv[2], "Preset", "--");
        }
        const param_desc_t *gd = ranger_param(RP_PART, 3);
        set_str(kn[3], 10, "Gain");
        if (gd) param_format(gd, mr_fm1_param_get(mr, param_edit_id(gd, part)), kv[3], 12);
    } else if (mr_page == RP_DEST) {
        dest_sync_cursor();
        int at = app_dest_find(cfg->dest, cfg->dest_count, part, dest_port, dest_chan);
        put(4, 0, "DEST ROUTING", A_ACCENT);
        unsigned row = 6;
        for (uint8_t i = 0; i < cfg->dest_count && row < 11; ++i) {
            if (cfg->dest[i].part != part) continue;
            char pn[10];
            mr_fm1_port_name(cfg->dest[i].port, pn, sizeof pn);
            put(row, 0, pn, A_TEXT);
            put(row, 10, "CH", A_DIM);
            put_int(row, 13, (int)cfg->dest[i].channel + 1, false, A_TEXT);
            put_int(row, 16, cfg->dest[i].octave, true, A_ACCENT);
            ++row;
        }
        set_str(kn[0], 10, "Port");
        mr_fm1_port_name(dest_port, kv[0], 12);
        set_kv_int(kn[1], kv[1], "Chan", (int)dest_chan + 1, false);
        set_kv(kn[2], kv[2], "Plays", at >= 0 ? "ON" : "OFF");
        if (at >= 0) set_kv_int(kn[3], kv[3], "Octave", cfg->dest[at].octave, true);
        else set_kv(kn[3], kv[3], "Octave", "--");
    } else {
        for (unsigned k = 0; k < 4; ++k) {
            const param_desc_t *d = ranger_param(mr_page, k);
            if (!d) continue;
            set_str(kn[k], 10, d->short_name);
            param_format(d, mr_fm1_param_get(mr, param_edit_id(d, part)), kv[k], 12);
            put(4 + k * 2, 0, kn[k], A_DIM);
            put(4 + k * 2, 9, kv[k], A_TEXT);
        }
    }
    draw_knobs(kn, kv);
}

/* ---- Menu 2: VOICE (Synth Voices 1..7) --------------------------------------------- */

static const char voice_titles_pool[] =
    "OVERVIEW\0OP TUNE\0OP MODE\0OP RATES\0OP LEVELS\0OP SCALE\0OP CURVE\0"
    "PITCH RT\0PITCH LV\0ADSR ENV\0DX7 LFO\0LFO / TR\0VOICE FX\0"
    "TONE EDIT\0TONE 2\0TONE 3\0TRK LFO\0VOICE FX";

static void ensure_voice_page(void)
{
    bool is_dx7 = groove_source_type(sel_voice) == GROOVE_DX7;
    if (voice_page == VP_HOME) return;
    if (is_dx7 && voice_page >= VP_TONE_1) voice_page = VP_DX7_TUNE;
    if (!is_dx7 && voice_page < VP_TONE_1) voice_page = VP_TONE_1;
}

static void step_voice_page(int delta)
{
    if (groove_source_type(sel_voice) == GROOVE_DX7) {
        int n = VP_DX7_FX + 1;
        voice_page = (uint8_t)((((int)voice_page + delta) % n + n) % n);
    } else {
        unsigned tp = (groove_tone_count(sel_voice, 0) + 3U) / 4U;
        uint8_t seq[6] = {VP_HOME, VP_TONE_1, 0, 0, 0, 0};
        int n = 2, at = 0;
        if (tp > 1) seq[n++] = VP_TONE_2;
        if (tp > 2) seq[n++] = VP_TONE_3;
        seq[n++] = VP_TONE_LFO;
        seq[n++] = VP_TONE_FX;
        for (int i = 0; i < n; ++i) if (seq[i] == voice_page) at = i;
        voice_page = seq[((at + delta) % n + n) % n];
    }
}

static void format_tone_param(unsigned type, unsigned prm, const fm1_param_t *d, unsigned raw, char n[10], char v[12])
{
    set_str(n, 10, d->name);
    if (strcmp(d->name, "Pan") == 0) fmt_pan(v, raw);
    else if (d->names) set_str(v, 12, d->names[raw <= d->max ? raw : 0]);
    else set_int(v, 12, (int)raw - ((type == GROOVE_PSG || type == GROOVE_PLUCK) && prm == 2 ? 24 : 0), false);
}

static void voice_knob(unsigned k, int delta, char name[10], char val[12])
{
    ensure_voice_page();
    unsigned t = sel_voice, type = groove_source_type(t);
    struct groove_view gv;
    struct groove_fm_controls ctl;
    uint8_t tv[GROOVE_TONE_PARAMS];
    if (name) name[0] = val[0] = 0;

    if (voice_page == VP_HOME) {
        if (k == 0) {
            if (delta) { release_keys(); set_synth_engine(t, delta); }
            if (name) set_kv(name, val, "Engine", src_name(groove_source_type(t)));
            return;
        }
        if (type == GROOVE_DX7) {
            if (delta) {
                if (k < 3) { groove_fm_edit(t, k == 1 ? 134U : 135U, delta); if (k == 1) apply_dx7_cutoff(t); }
                else groove_control_edit(t, 0, delta, 0);
            }
            if (name && !groove_fm_copy(t, tmp_patch, &ctl)) {
                groove_get_view(t, 0, &gv);
                set_kv_int(name, val, k == 1 ? "Alg" : k == 2 ? "Fdbk" : "Volume",
                           k == 1 ? (int)tmp_patch[134] + 1 : k == 2 ? (int)tmp_patch[135] : (int)gv.volume, false);
            }
        } else {
            const fm1_param_t *d = groove_tone_parameter(t, 0, k - 1);
            if (!d) return;
            if (delta) groove_tone_edit(t, 0, k - 1, delta);
            if (name && !groove_tone_copy(t, 0, tv)) format_tone_param(type, k - 1, d, tv[k - 1], name, val);
        }
        return;
    }

    if (voice_page == VP_DX7_FX || voice_page == VP_TONE_FX) {
        uint8_t sends[2];
        if (k < 2) {
            if (delta) groove_sends_edit(t, k, delta);
            groove_sends_get(t, sends);
            if (name) set_kv_int(name, val, k == 0 ? "RevSend" : "DlySend", sends[k], false);
        } else if (k == 2) {
            if (delta) send_pan(t, (uint8_t)clamp_i((int)synth_pan[t] + delta, 0, 127));
            if (name) { set_str(name, 10, "Pan"); fmt_pan(val, synth_pan[t]); }
        } else if (type == GROOVE_DX7) {
            if (delta) { dx7_cut[t] = (uint8_t)clamp_i((int)dx7_cut[t] + delta, 0, 127); apply_dx7_cutoff(t); }
            if (name) set_kv_int(name, val, "Cutoff", dx7_cut[t], false);
        } else {
            unsigned prm = type == GROOVE_303 ? 0U : 1U;
            if (delta) groove_tone_edit(t, 0, prm, delta);
            if (name && !groove_tone_copy(t, 0, tv)) set_kv_int(name, val, "Cutoff", tv[prm], false);
        }
        return;
    }

    if (voice_page == VP_TONE_LFO) {
        static const char lfo_pool[] = "Rate\0Depth\0Target\0Wave\0TRI\0SQR\0UP\0DOWN";
        if (delta) groove_lfo_edit(t, k, delta);
        if (name) {
            groove_lfo_copy(t, tv);
            if (k < 2) set_kv_int(name, val, nth_str(lfo_pool, k), tv[k], false);
            else if (k == 2) set_kv(name, val, "Target", tv[2] ? "PAN" : "VOL");
            else set_kv(name, val, "Wave", nth_str(lfo_pool, 4 + (tv[3] & 3U)));
        }
        return;
    }

    if (voice_page >= VP_TONE_1 && voice_page <= VP_TONE_3) {
        unsigned p = (voice_page - VP_TONE_1) * 4U + k;
        const fm1_param_t *d = groove_tone_parameter(t, 0, p);
        if (!d) return;
        if (delta) groove_tone_edit(t, 0, p, delta);
        if (name && !groove_tone_copy(t, 0, tv)) format_tone_param(type, p, d, tv[p], name, val);
        return;
    }

    if (groove_fm_copy(t, tmp_patch, &ctl)) return;
    unsigned op_off = (5U - sel_op) * 21U;
    if (voice_page == VP_DX7_ENV) {
        static const char env_pool[] = "Attack\0Decay\0Sustain\0Release";
        if (delta) groove_adsr_edit(t, k, delta);
        if (name) {
            groove_fm_copy(t, tmp_patch, &ctl);
            set_kv_int(name, val, nth_str(env_pool, k), ctl.envelope[k], false);
        }
        return;
    }
    if (voice_page == VP_DX7_MODE) {
        if (k == 0) {
            if (delta) sel_op = (uint8_t)clamp_i((int)sel_op + delta, 0, 5);
            if (name) set_kv_int(name, val, "Operator", (int)sel_op + 1, false);
        } else if (k == 1) {
            if (delta) groove_fm_edit(t, op_off + 17U, delta);
            if (name) { groove_fm_copy(t, tmp_patch, &ctl); set_kv(name, val, "OscMode", tmp_patch[op_off + 17U] ? "FIXED" : "RATIO"); }
        } else if (k == 2) {
            bool on = !(ctl.operators & (1U << sel_op));
            if (delta && (delta > 0) != on) groove_operator_toggle(t, sel_op);
            if (name) { groove_fm_copy(t, tmp_patch, &ctl); set_kv(name, val, "OpState", (ctl.operators & (1U << sel_op)) ? "MUTE" : "ON"); }
        } else {
            if (delta) groove_mono_set(t, delta > 0);
            if (name) { groove_fm_copy(t, tmp_patch, &ctl); set_kv(name, val, "PolyMode", ctl.mono ? "MONO" : "POLY"); }
        }
        return;
    }

    /* Packed DX7 4-knob tables for VP_DX7_TUNE..VP_DX7_PLVL and VP_DX7_LFO1..LFO2 */
    static const uint8_t dx_prms[9][4] = {
        {18, 19, 20, 16},     /* TUNE */
        {0, 1, 2, 3},         /* RATE */
        {4, 5, 6, 7},         /* LVL */
        {8, 9, 10, 13},       /* SCL */
        {11, 12, 14, 15},     /* CRV */
        {126, 127, 128, 129}, /* PRATE */
        {130, 131, 132, 133}, /* PLVL */
        {142, 137, 138, 139}, /* LFO1 */
        {140, 143, 141, 144}  /* LFO2 */
    };
    static const char dx_lbl_pool[] =
        "Coarse\0Fine\0Detune\0Level\0"
        "Rate 1\0Rate 2\0Rate 3\0Rate 4\0"
        "Level 1\0Level 2\0Level 3\0Level 4\0"
        "BreakPt\0L Depth\0R Depth\0RateScl\0"
        "L Curve\0R Curve\0AmpSens\0VelSens\0"
        "PRate 1\0PRate 2\0PRate 3\0PRate 4\0"
        "PLevl 1\0PLevl 2\0PLevl 3\0PLevl 4\0"
        "Wave\0Speed\0Delay\0PitchMD\0"
        "AmpMD\0PMSens\0KeySync\0Transp";

    unsigned row = voice_page == VP_DX7_TUNE ? 0U
                 : voice_page <= VP_DX7_PLVL ? (unsigned)(voice_page - VP_DX7_RATE + 1U)
                 : (unsigned)(voice_page - VP_DX7_LFO1 + 7U);
    unsigned prm = dx_prms[row][k];
    if (prm < 126U) prm += op_off;

    if (delta) {
        groove_fm_edit(t, prm, delta);
        if (prm < 126U && (prm % 21U) == 16U) {
            groove_fm_copy(t, tmp_patch, NULL);
            dx7_base[t][sel_op] = tmp_patch[prm];
        }
    }
    if (!name) return;
    groove_fm_copy(t, tmp_patch, &ctl);
    set_str(name, 10, nth_str(dx_lbl_pool, row * 4U + k));
    unsigned raw = tmp_patch[prm];
    if (prm == 142U) set_str(val, 12, nth_str("TRI\0SAWDN\0SAWUP\0SQR\0SINE\0S/H", raw % 6U));
    else if (prm == 141U) set_str(val, 12, raw ? "ON" : "OFF");
    else if (prm == 144U) set_int(val, 12, (int)raw - 24, true);
    else if (prm < 126U && (prm % 21U) == 20U) set_int(val, 12, (int)raw - 7, true);
    else if (prm < 126U && (prm % 21U) == 8U) fmt_note(val, raw + 9U);
    else if (prm < 126U && ((prm % 21U) == 11U || (prm % 21U) == 12U))
        set_str(val, 12, nth_str("-LIN\0-EXP\0+EXP\0+LIN", raw & 3U));
    else set_int(val, 12, (int)raw, false);
}

static void draw_voice(void)
{
    ensure_voice_page();
    put(1, 0, "V", A_DIM);
    for (unsigned t = 0; t < SYNTH_COUNT; ++t) {
        char d[2] = {(char)('1' + t), 0};
        put(1, 2 + t * 2, d, t == sel_voice ? A_INVERT : synth_audible(t) ? A_TEXT : A_DIM);
    }
    unsigned t = sel_voice;
    struct groove_view gv;
    groove_get_view(t, 0, &gv);
    put(1, 17, src_name(gv.type), A_ACCENT);

    put(3, 0, "VOICE", A_DIM);
    put_int(3, 6, (int)t + 1, false, A_TEXT);
    put(3, 8, src_name(gv.type), A_ACCENT);
    put_int(3, 12, (int)gv.program + 1, false, A_DIM);
    if (groove_arp_enabled(t)) put(3, 16, "ARP", A_INVERT);

    if (gv.type == GROOVE_DX7) {
        struct groove_fm_controls ctl;
        if (!groove_fm_copy(t, tmp_patch, &ctl)) {
            char nm[11]; dx7_name(t, nm);
            put(4, 0, nm, A_TEXT);
            put(4, 11, ctl.mono ? "MONO" : "POLY", A_DIM);
            put(4, 16, "ALG", A_DIM);
            put_int(5, 16, (int)tmp_patch[134] + 1, false, A_TEXT);
            for (unsigned i = 0; i < 6; ++i) {
                char opb[2] = {(ctl.operators & (1U << i)) ? '-' : (char)('1' + i), 0};
                put(6, i * 2, opb, i == sel_op ? A_INVERT : (ctl.operators & (1U << i)) ? A_DIM : A_TEXT);
            }
            if (voice_page == VP_DX7_ENV)
                put(6, 13, ctl.enabled ? "ENV:ON" : "ENV:OFF", ctl.enabled ? A_ACCENT : A_DIM);
        }
    } else if (gv.type == GROOVE_303) {
        put(4, 0, gv.program ? "303 SQUARE" : "303 SAW", A_TEXT);
        put(4, 12, gv.mono ? "MONO" : "POLY", A_DIM);
    } else if (gv.type == GROOVE_PSG) {
        put(4, 0, nth_str(psg_modes_pool, gv.program & 3U), A_TEXT);
    } else put(4, 0, "KARPLUS PLUCK", A_TEXT);

    char kn[4][10] = {{0}}, kv[4][12] = {{0}};
    for (unsigned k = 0; k < 4; ++k) {
        voice_knob(k, 0, kn[k], kv[k]);
        if (kn[k][0]) { put(7 + k, 0, kn[k], A_DIM); put(7 + k, 10, kv[k], A_TEXT); }
    }
    draw_knobs(kn, kv);
}

/* ---- Menu 3: DRUM (Dedicated Track 8 808 Drum Machine & Sequencer) ----------------- */

static unsigned drum_step_first(const struct groove_view *dv)
{
    unsigned len = dv->sequence_length ? dv->sequence_length : 16U;
    return ((drum_follow && dv->playing ? dv->play_step : drum_cursor) % len) & ~15U;
}

static void toggle_drum_step(unsigned step)
{
    if (sel_drum >= GROOVE_DRUMS) sel_drum = 0;
    struct groove_view dv;
    groove_get_view(DRUM_TRACK, step, &dv);
    unsigned on = (dv.step.drums >> sel_drum) & 1U;
    groove_sequence_edit(DRUM_TRACK, step, groove_drum_note(sel_drum), on ? 0U : 100U);
    drum_cursor = (uint8_t)step;
    drum_follow = 0;
}

static void clear_selected_drum(uint32_t now)
{
    static struct groove_step cells[GROOVE_STEPS];
    groove_sequence_read(DRUM_TRACK, 0, cells, GROOVE_STEPS);
    unsigned had = 0;
    uint16_t bit = (uint16_t)(1U << (sel_drum < GROOVE_DRUMS ? sel_drum : 0U));
    for (unsigned i = 0; i < GROOVE_STEPS; ++i)
        if (cells[i].drums & bit) {
            had = 1;
            cells[i].drums &= (uint16_t)~bit;
            if (!cells[i].drums) cells[i].velocity = 0;
        }
    if (had && sel_drum < GROOVE_DRUMS) {
        groove_sequence_replace(DRUM_TRACK, 0, cells, GROOVE_STEPS);
        say("DRUM LANE CLEARED", now);
    } else {
        (void)groove_edit_clear(DRUM_TRACK, 0, 2);
        say("ALL DRUMS CLEARED", now);
    }
}

static void drum_knob(unsigned k, int delta, char name[10], char val[12])
{
    struct groove_view dv;
    groove_get_view(DRUM_TRACK, drum_cursor, &dv);
    unsigned d = sel_drum <= GROOVE_DRUMS ? sel_drum : 0U;
    uint8_t tv[GROOVE_TONE_PARAMS];
    if (name) name[0] = val[0] = 0;

    if (drum_view == DP_SOUND) {
        unsigned pages = (groove_tone_count(DRUM_TRACK, d) + 3U) / 4U;
        if (!pages) pages = 1;
        if (drum_snd_page >= pages) drum_snd_page = 0;
        unsigned prm = drum_snd_page * 4U + k;
        const fm1_param_t *pd = groove_tone_parameter(DRUM_TRACK, d, prm);
        if (!pd) return;
        if (delta) {
            if (d < GROOVE_DRUMS && prm == 0) {
                drum_level[d] = (uint8_t)clamp_i((int)drum_level[d] + delta, 0, (int)pd->max);
                apply_mix();
            } else groove_tone_edit(DRUM_TRACK, d, prm, delta);
        }
        if (name && !groove_tone_copy(DRUM_TRACK, d, tv))
            format_tone_param(GROOVE_808, prm, pd, (d < GROOVE_DRUMS && prm == 0) ? drum_level[d] : tv[prm], name, val);
        return;
    }

    if (drum_view == DP_FX) {
        uint8_t sends[2];
        if (k < 2) {
            unsigned sp = d < GROOVE_DRUMS ? find_drum_param(d, k == 1 ? "Dly" : "Rev") : 0xFFU;
            if (sp != 0xFFU) {
                if (delta) groove_tone_edit(DRUM_TRACK, d, sp, delta);
                if (name && !groove_tone_copy(DRUM_TRACK, d, tv))
                    set_kv_int(name, val, k == 0 ? "DrumRev" : "DrumDly", tv[sp], false);
            } else if (name) set_kv(name, val, k == 0 ? "DrumRev" : "DrumDly", "--");
        } else {
            if (delta) groove_sends_edit(DRUM_TRACK, k - 2, delta);
            groove_sends_get(DRUM_TRACK, sends);
            if (name) set_kv_int(name, val, k == 2 ? "KitRev" : "KitDly", sends[k - 2], false);
        }
        return;
    }

    unsigned spg = drum_seq_page % 3U, dp = d < GROOVE_DRUMS ? d : 0U;
    if (spg == 0) {
        if (k == 0) {
            if (delta) { drum_level[dp] = (uint8_t)clamp_i((int)drum_level[dp] + delta, 0, 127); apply_mix(); }
            if (name) set_kv_int(name, val, "Level", drum_level[dp], false);
        } else if (k == 1) {
            unsigned tp = dp <= 1 ? 3U : dp >= 8 ? 2U : 1U;
            if (delta) groove_tone_edit(DRUM_TRACK, dp, tp, delta);
            if (name && !groove_tone_copy(DRUM_TRACK, dp, tv)) set_kv_int(name, val, "Tune", tv[tp], false);
        } else if (k == 2) {
            if (delta) {
                int len = clamp_i((int)(groove_sequence_length(DRUM_TRACK) / 16U) + (delta > 0 ? 1 : -1), 1, 4) * 16;
                groove_sequence_length_set(DRUM_TRACK, (unsigned)len);
            }
            if (name) set_kv_int(name, val, "Length", (int)groove_sequence_length(DRUM_TRACK), false);
        } else {
            if (delta) groove_tempo_edit(delta);
            groove_get_view(DRUM_TRACK, 0, &dv);
            if (name) set_kv_int(name, val, "Tempo", dv.tempo, false);
        }
    } else if (spg == 1) {
        if (k == 0) {
            if (delta) (void)groove_step_setting_edit(DRUM_TRACK, drum_cursor, 0, delta);
            if (name) set_kv_int(name, val, "StepVel", (int)groove_step_setting(DRUM_TRACK, drum_cursor, 0), false);
        } else if (k == 1) {
            if (delta) (void)groove_step_setting_edit(DRUM_TRACK, drum_cursor, 2, delta);
            if (name) {
                unsigned p = groove_step_setting(DRUM_TRACK, drum_cursor, 2);
                set_kv_int(name, val, "Prob", p ? (int)((p * 100U + 4U) / 8U) : 100, false);
            }
        } else if (k == 2) {
            if (delta) groove_sequence_setting_edit(0, delta);
            if (name) set_kv_int(name, val, "Swing", (int)groove_sequence_setting(0), false);
        } else {
            if (delta) groove_sequence_setting_edit(1, delta);
            if (name) set_kv(name, val, "Click", nth_str("OFF\0REC\0ON", groove_sequence_setting(1) % 3U));
        }
    } else if (k < 3) {
        const fm1_param_t *kd = groove_tone_parameter(DRUM_TRACK, GROOVE_DRUMS, k);
        if (delta) groove_tone_edit(DRUM_TRACK, GROOVE_DRUMS, k, delta);
        if (name && kd && !groove_tone_copy(DRUM_TRACK, GROOVE_DRUMS, tv))
            format_tone_param(GROOVE_808, k, kd, tv[k], name, val);
    } else {
        if (delta) {
            int cur = (int)mr_fm1_glue_conductor();
            int next = (cur >= SYNTH_COUNT ? -1 : cur) + (delta > 0 ? 1 : -1);
            mr_fm1_glue_set_conductor(next < 0 || next >= SYNTH_COUNT ? MR_FM1_GLUE_NO_TRACK : (unsigned)next);
        }
        if (name) {
            unsigned c = mr_fm1_glue_conductor();
            if (c < SYNTH_COUNT) set_kv_int(name, val, "Conduct", (int)c + 1, false);
            else set_kv(name, val, "Conduct", "OFF");
        }
    }
}

static void draw_drum(void)
{
    struct groove_view dv;
    groove_get_view(DRUM_TRACK, drum_cursor, &dv);
    unsigned len = dv.sequence_length ? dv.sequence_length : 16U;
    if (drum_cursor >= len) drum_cursor = 0;
    unsigned first = drum_step_first(&dv);

    put(1, 0, drum_seq_mode ? "STEPS" : "PADS", drum_seq_mode ? A_ACCENT : A_INVERT);
    put_int(1, 6, (int)first + 1, false, A_TEXT);
    put(1, 8, "-", A_DIM);
    put_int(1, 9, (int)first + 16, false, A_TEXT);
    put(1, 12, "/", A_DIM);
    put_int(1, 13, (int)len, false, A_DIM);
    put(1, 16, "S", A_DIM);
    put_int(1, 17, (int)drum_cursor + 1, false, A_TEXT);

    unsigned d = sel_drum <= GROOVE_DRUMS ? sel_drum : 0U;
    put(2, 0, "DRUM", A_DIM);
    put_int(2, 5, (int)d + 1, false, A_TEXT);
    put(2, 8, groove_pad_name(DRUM_TRACK, d), A_ACCENT);

    char kn[4][10] = {{0}}, kv[4][12] = {{0}};
    for (unsigned k = 0; k < 4; ++k) drum_knob(k, 0, kn[k], kv[k]);

    if (drum_view == DP_SEQ) {
        uint64_t lane = d < GROOVE_DRUMS ? groove_drum_steps(DRUM_TRACK, d) : dv.active_steps;
        for (unsigned i = 0; i < 16; ++i) {
            unsigned step = first + i, r = 4 + (i / 8) * 2, c = 2 + (i % 8) * 2;
            bool on = ((lane >> step) & 1U) != 0, head = dv.playing && dv.play_step == step, cur = step == drum_cursor;
            char ch[2] = {on ? '#' : '.', 0};
            put(r, c, ch, head ? A_INVERT : on ? A_ACCENT : cur ? A_TEXT : A_DIM);
            if (cur) put(r + 1, c, "^", A_ACCENT);
        }
        for (unsigned i = 0; i < GROOVE_DRUMS; ++i) {
            uint64_t dl = groove_drum_steps(DRUM_TRACK, i);
            char lbl[2] = {groove_pad_label(DRUM_TRACK, i)[0], 0};
            put(9, i + (i >= 5 ? 1 : 0), lbl, i == d ? A_INVERT : !drum_audible(i) ? A_DIM : dl ? A_ACCENT : A_TEXT);
        }
    } else {
        for (unsigned k = 0; k < 4; ++k)
            if (kn[k][0]) { put(4 + k, 0, kn[k], A_DIM); put(4 + k, 10, kv[k], A_TEXT); }
    }
    draw_knobs(kn, kv);
}

/* ---- Menu 4: MIX (18 Voices: Synth 1..7 + Drum 1..11 + Master FX) ------------------ */

static void mix_toggle_channel(unsigned ch, bool solo)
{
    if (ch < SYNTH_COUNT) {
        uint8_t bit = (uint8_t)(1U << ch);
        if (solo) { synth_solo ^= bit; if (synth_solo & bit) synth_mute &= (uint8_t)~bit; }
        else { synth_mute ^= bit; if (synth_mute & bit) synth_solo &= (uint8_t)~bit; }
    } else if (ch < MIX_CHANNELS) {
        uint16_t bit = (uint16_t)(1U << (ch - SYNTH_COUNT));
        if (solo) { drum_solo ^= bit; if (drum_solo & bit) drum_mute &= (uint16_t)~bit; }
        else { drum_mute ^= bit; if (drum_mute & bit) drum_solo &= (uint16_t)~bit; }
    }
    apply_mix();
}

static void mix_clear_or_restore(uint32_t now)
{
    if (synth_mute || synth_solo || drum_mute || drum_solo) {
        mem_synth_mute = synth_mute; mem_synth_solo = synth_solo;
        mem_drum_mute = drum_mute; mem_drum_solo = drum_solo;
        synth_mute = synth_solo = 0;
        drum_mute = drum_solo = 0;
        say("UNMUTED / UNSOLOED", now);
    } else {
        synth_mute = mem_synth_mute; synth_solo = mem_synth_solo;
        drum_mute = mem_drum_mute; drum_solo = mem_drum_solo;
        say("MIX RESTORED", now);
    }
    apply_mix();
}

static void mix_channel_info(unsigned ch, char label[8], bool *muted, bool *soloed, bool *aud,
                             char gain[12], char pan[12], char cut[12], char send[12])
{
    uint8_t tv[GROOVE_TONE_PARAMS];
    if (ch < SYNTH_COUNT) {
        struct groove_view gv;
        groove_get_view(ch, 0, &gv);
        strbuf_t sl = sb_init(label, 8);
        sb_char(&sl, 'V'); sb_int(&sl, (int)ch + 1, false); sb_char(&sl, ' '); sb_str(&sl, src_name(gv.type));
        *muted = ((synth_mute >> ch) & 1U) != 0;
        *soloed = ((synth_solo >> ch) & 1U) != 0;
        *aud = synth_audible(ch);
        set_int(gain, 12, gv.volume, false);
        fmt_pan(pan, synth_pan[ch]);
        if (gv.type == GROOVE_DX7) set_int(cut, 12, dx7_cut[ch], false);
        else if (!groove_tone_copy(ch, 0, tv)) set_int(cut, 12, tv[gv.type == GROOVE_303 ? 0U : 1U], false);
        else set_str(cut, 12, "--");
        uint8_t sends[2]; groove_sends_get(ch, sends);
        set_int(send, 12, sends[mix_send_dly & 1U], false);
    } else {
        unsigned d = ch - SYNTH_COUNT;
        set_str(label, 8, groove_pad_label(DRUM_TRACK, d));
        *muted = ((drum_mute >> d) & 1U) != 0;
        *soloed = ((drum_solo >> d) & 1U) != 0;
        *aud = drum_audible(d);
        set_int(gain, 12, drum_level[d], false);
        unsigned pp = find_drum_param(d, "Pan");
        if (pp != 0xFFU && !groove_tone_copy(DRUM_TRACK, d, tv)) fmt_pan(pan, tv[pp]);
        else set_str(pan, 12, "C");
        if (d <= 1 && !groove_tone_copy(DRUM_TRACK, d, tv)) set_int(cut, 12, tv[1], false);
        else set_str(cut, 12, "--");
        unsigned sp = find_drum_param(d, mix_send_dly ? "Dly" : "Rev");
        if (sp != 0xFFU && !groove_tone_copy(DRUM_TRACK, d, tv)) set_int(send, 12, tv[sp], false);
        else set_str(send, 12, "--");
    }
}

static void mix_knob_edit(unsigned k, int delta)
{
    if (mix_fx) {
        if ((mix_fx_page & 1U) == 0) groove_effects_edit(k, delta);
        else if (k == 0) groove_effects_edit(4, delta);
        else if (k == 1 || k == 2) {
            if (mix_ch < SYNTH_COUNT) groove_sends_edit(mix_ch, k - 1, delta);
            else {
                unsigned sp = find_drum_param(mix_ch - SYNTH_COUNT, k == 2 ? "Dly" : "Rev");
                if (sp != 0xFFU) groove_tone_edit(DRUM_TRACK, mix_ch - SYNTH_COUNT, sp, delta);
            }
        } else groove_tempo_edit(delta);
        return;
    }

    if (mix_ch < SYNTH_COUNT) {
        unsigned t = mix_ch, type = groove_source_type(t);
        if (k == 0) groove_control_edit(t, 0, delta, 0);
        else if (k == 1) send_pan(t, (uint8_t)clamp_i((int)synth_pan[t] + delta, 0, 127));
        else if (k == 2) {
            if (type == GROOVE_DX7) { dx7_cut[t] = (uint8_t)clamp_i((int)dx7_cut[t] + delta, 0, 127); apply_dx7_cutoff(t); }
            else groove_tone_edit(t, 0, type == GROOVE_303 ? 0U : 1U, delta);
        } else groove_sends_edit(t, mix_send_dly & 1U, delta);
    } else {
        unsigned d = mix_ch - SYNTH_COUNT;
        if (k == 0) { drum_level[d] = (uint8_t)clamp_i((int)drum_level[d] + delta, 0, 127); apply_mix(); }
        else if (k == 1) { unsigned pp = find_drum_param(d, "Pan"); if (pp != 0xFFU) groove_tone_edit(DRUM_TRACK, d, pp, delta); }
        else if (k == 2 && d <= 1) groove_tone_edit(DRUM_TRACK, d, 1, delta);
        else if (k == 3) { unsigned sp = find_drum_param(d, mix_send_dly ? "Dly" : "Rev"); if (sp != 0xFFU) groove_tone_edit(DRUM_TRACK, d, sp, delta); }
    }
}

static void draw_mix(void)
{
    char kn[4][10] = {{0}}, kv[4][12] = {{0}};
    char lb[8], g[12], p[12], c[12], sd[12];
    bool m, s, aud;
    mix_channel_info(mix_ch, lb, &m, &s, &aud, g, p, c, sd);

    if (mix_fx) {
        uint8_t fx[4]; groove_effects_get(fx);
        put(1, 0, (mix_fx_page & 1U) ? "FX 2/2 SYNC+SEND" : "FX 1/2 MASTER", A_ACCENT);
        if ((mix_fx_page & 1U) == 0) {
            set_kv_int(kn[0], kv[0], "RevTime", fx[0], false);
            set_str(kn[1], 10, "DlyTime");
            if (groove_delay_synced(fx[1]))
                set_str(kv[1], 12, nth_str("1/32T\0" "1/32\0" "1/16T\0" "1/16\0" "1/8T\0" "1/16D\0" "1/8\0" "1/8D\0" "1/4",
                                           (fx[1] - GROOVE_DELAY_SYNC) % 9U));
            else set_int(kv[1], 12, fx[1] > GROOVE_DELAY_LAST ? (fx[1] <= 201 ? 360 + ((int)fx[1] - 137) * 10 : 1020 + ((int)fx[1] - 202) * 20) : fx[1], false);
            set_kv_int(kn[2], kv[2], "Feedbk", fx[2], false);
            set_kv_int(kn[3], kv[3], "Return", fx[3], false);
        } else {
            put(2, 0, "CHAN:", A_DIM); put(2, 6, lb, A_TEXT);
            set_kv(kn[0], kv[0], "DlySync", groove_delay_synced(fx[1]) ? "ON" : "OFF");
            uint8_t saved_dly = mix_send_dly;
            mix_send_dly = 0; mix_channel_info(mix_ch, lb, &m, &s, &aud, g, p, c, kv[1]);
            mix_send_dly = 1; mix_channel_info(mix_ch, lb, &m, &s, &aud, g, p, c, kv[2]);
            mix_send_dly = saved_dly;
            set_str(kn[1], 10, "RevSend"); set_str(kn[2], 10, "DlySend");
            struct groove_view gv; groove_get_view(0, 0, &gv);
            set_kv_int(kn[3], kv[3], "Tempo", gv.tempo, false);
        }
        for (unsigned k = 0; k < 4; ++k) { put(4 + k * 2, 0, kn[k], A_DIM); put(4 + k * 2, 10, kv[k], A_TEXT); }
        draw_knobs(kn, kv);
        return;
    }

    unsigned bank = mix_ch < SYNTH_COUNT ? 0U : mix_ch < SYNTH_COUNT + 8U ? 1U : 2U;
    unsigned start = bank == 0 ? 0U : bank == 1 ? SYNTH_COUNT : SYNTH_COUNT + 8U;
    unsigned count = bank == 0 ? SYNTH_COUNT : bank == 1 ? 8U : 3U;

    put(1, 0, nth_str("SYNTH 1-7\0DRUMS 1-8\0DRUMS 9-11", bank), A_ACCENT);
    put(1, 11, "G   P  CT", A_DIM);

    for (unsigned i = 0; i < count; ++i) {
        unsigned ch = start + i, r = 2 + i;
        char rlb[8], rg[12], rp[12], rc[12], rsd[12];
        bool rm, rs, raud;
        mix_channel_info(ch, rlb, &rm, &rs, &raud, rg, rp, rc, rsd);
        unsigned a = ch == mix_ch ? A_INVERT : raud ? A_TEXT : A_DIM;
        if (ch == mix_ch) put(r, 0, "                    ", A_INVERT);
        put(r, 0, rlb, a);
        if (rm) put(r, 7, "M", ch == mix_ch ? A_INVERT : A_ACCENT);
        if (rs) put(r, 8, "S", ch == mix_ch ? A_INVERT : A_ACCENT);
        put(r, 10, rg, a);
        put(r, 14, rp, a);
        put(r, 17, rc, a);
    }

    set_kv(kn[0], kv[0], "Gain", g);
    set_kv(kn[1], kv[1], "Pan", p);
    set_kv(kn[2], kv[2], "Cutoff", c);
    set_kv(kn[3], kv[3], mix_send_dly ? "DlySend" : "RevSend", sd);
    draw_knobs(kn, kv);
}

/* ---- Modals: PROJECT & BLUETOOTH --------------------------------------------------- */

static void draw_project(void)
{
    for (unsigned i = 0; i < 9; ++i) {
        int s = (int)project_slot - 4 + (int)i;
        if (s < 0 || s > GROOVE_PROJECT_SLOTS) continue;
        char name[13] = "MIDI RANGER";
        if (s > 0 && groove_project_info((unsigned)s - 1U, name)) memcpy(name, "(empty)", 8);
        unsigned a = (unsigned)s == project_slot ? A_INVERT : A_TEXT;
        if (s) put_int(2 + i, 0, s, false, a);
        else put(2 + i, 0, "F", a);
        put(2 + i, 3, name, a);
    }
    char kn[4][10] = {{0}}, kv[4][12] = {{0}};
    set_kv(kn[0], kv[0], "Mode", project_save && project_slot > 0 ? "SAVE" : "LOAD");
    draw_knobs(kn, kv);
}

static void draw_ble(void)
{
    struct fm1_ble_status st;
    struct fm1_bluetooth_status bt;
    fm1_ble_get_status(&st);
    fm1_bluetooth_get_status(&bt);
    unsigned flags = groove_settings_radio_flags();
    put(2, 0, "AUDIO", A_DIM);
    put(2, 8, bt.audio_playing ? "playing" : bt.audio_connected ? "connected" : bt.ready ? "ready" : "off", A_TEXT);
    put(3, 0, "RADIO", A_DIM);
    put(3, 8, (flags & GROOVE_RADIO_ON) ? "on" : "off", A_TEXT);
    put(4, 0, "ROLE", A_DIM);
    put(4, 8, st.role == FM1_BLE_CENTRAL ? "central" : "peripheral", A_TEXT);
    put(5, 0, "CLOCK", A_DIM);
    put(5, 8, groove_clock_mode() ? "MIDI" : "INT", A_TEXT);
    for (unsigned i = 0; i < st.count && i < 4; ++i) {
        struct fm1_ble_device d;
        if (fm1_ble_get_device(i, &d)) continue;
        d.name[19] = 0;
        put(7 + i, 0, d.name, i == ble_device ? A_INVERT : A_TEXT);
    }
    char kn[4][10] = {{0}}, kv[4][12] = {{0}};
    set_kv(kn[0], kv[0], "Radio", (flags & GROOVE_RADIO_ON) ? "ON" : "OFF");
    set_kv(kn[1], kv[1], "Role", st.role == FM1_BLE_CENTRAL ? "HOST" : "DEV");
    set_kv(kn[2], kv[2], "Clock", groove_clock_mode() ? "MIDI" : "INT");
    set_kv_int(kn[3], kv[3], "Device", (int)ble_device + 1, false);
    draw_knobs(kn, kv);
}

/* ---- Top header + LED backlight driver --------------------------------------------- */

static void update_leds(const struct groove_view *dv, uint32_t held_buttons, uint32_t now)
{
    uint64_t want = 0;
    bool blink = ((now / 250U) & 1U) != 0;

    if (dv->playing) want |= 1ULL << PLAY;
    if (recording) want |= 1ULL << REC;
    if (modal != MODAL_NONE) want |= 1ULL << SAVE;
    if (edit_solo || (menu == M_MIX && (synth_solo | drum_solo))) want |= 1ULL << GLO;

    if (menu == M_DRUM && drum_seq_mode && modal == MODAL_NONE) {
        unsigned len = dv->sequence_length ? dv->sequence_length : 16U, first = drum_step_first(dv);
        if (first > 0) want |= 1ULL << OCT_DOWN;
        if (first + 16U < len) want |= 1ULL << OCT_UP;
    } else if (mr->app.cfg.chord.latch) {
        want |= (1ULL << OCT_DOWN) | (1ULL << OCT_UP);
    } else {
        if (octave < 0) want |= 1ULL << OCT_DOWN;
        if (octave > 0) want |= 1ULL << OCT_UP;
    }

    if (modal == MODAL_NONE) {
        if (menu == M_RANGER) {
            if (!mr->bypass) want |= 1ULL << ARP;
            want |= 1ULL << (mr_page == RP_PART ? HOME : mr_page == RP_DEST ? FX
                           : (mr_page == RP_PATTERN || mr_page == RP_PAT2) ? SEQ : EDIT);
        } else if (menu == M_VOICE) {
            if (groove_arp_enabled(sel_voice)) want |= 1ULL << ARP;
            want |= 1ULL << (voice_page == VP_HOME ? HOME : voice_page == VP_DX7_ENV ? ENV
                           : (voice_page == VP_DX7_LFO1 || voice_page == VP_DX7_LFO2 || voice_page == VP_TONE_LFO) ? LFO
                           : (voice_page == VP_DX7_SCL || voice_page == VP_DX7_CRV) ? SCL
                           : (voice_page == VP_DX7_FX || voice_page == VP_TONE_FX) ? FX : EDIT);
        } else if (menu == M_DRUM) {
            if (drum_seq_mode) want |= 1ULL << SEQ;
            want |= 1ULL << (drum_view == DP_SEQ ? HOME : drum_view == DP_SOUND ? EDIT : FX);
        } else {
            want |= 1ULL << (mix_fx ? FX : HOME);
        }
    }

    uint32_t kbits = 0;
    if (modal == MODAL_NONE && menu == M_MIX && !mix_fx) {
        if (mix_ch < SYNTH_COUNT) {
            for (unsigned t = 0; t < SYNTH_COUNT; ++t) {
                if ((synth_mute >> t) & 1U) kbits |= 1U << white_keys[t];
                if ((synth_solo >> t) & 1U) kbits |= 1U << white_keys[t + 8];
            }
            if (drum_mute == 0x7FFU) kbits |= 1U << white_keys[7];
            if (drum_solo == 0x7FFU) kbits |= 1U << white_keys[15];
        } else {
            unsigned base = mix_ch < SYNTH_COUNT + 8U ? 0U : 8U, cnt = base ? 3U : 8U;
            for (unsigned i = 0; i < cnt; ++i) {
                if ((drum_mute >> (base + i)) & 1U) kbits |= 1U << white_keys[i];
                if ((drum_solo >> (base + i)) & 1U) kbits |= 1U << white_keys[i + 8];
            }
        }
    } else if (modal == MODAL_NONE && menu == M_DRUM) {
        if (drum_seq_mode && !recording) {
            unsigned first = drum_step_first(dv);
            uint64_t lane = sel_drum < GROOVE_DRUMS ? groove_drum_steps(DRUM_TRACK, sel_drum) : dv->active_steps;
            for (unsigned i = 0; i < 16; ++i)
                if ((lane >> (first + i)) & 1U) kbits |= 1U << white_keys[i];
            if (dv->playing && (dv->play_step & ~15U) == first)
                kbits ^= 1U << white_keys[dv->play_step & 15U];
        } else {
            if (sel_drum < GROOVE_DRUMS) kbits |= 1U << sel_drum;
            for (unsigned k = 0; k < 27; ++k) if (key_note[k] != 0xFFU) kbits |= 1U << k;
        }
    } else {
        for (unsigned k = 0; k < 27; ++k) if (key_note[k] != 0xFFU) kbits |= 1U << k;
        if (modal == MODAL_NONE && menu == M_VOICE && (held_buttons & BTN(EDIT)) &&
            groove_source_type(sel_voice) == GROOVE_DX7) {
            struct groove_fm_controls ctl;
            if (!groove_fm_copy(sel_voice, tmp_patch, &ctl)) {
                for (unsigned i = 0; i < 10; ++i) kbits &= ~(1U << edit_keys[i]);
                for (unsigned i = 0; i < 6; ++i)
                    if (!(ctl.operators & (1U << i))) kbits |= 1U << edit_keys[i];
                if (sel_op < 6) {
                    if (blink) kbits &= ~(1U << edit_keys[sel_op]);
                    else kbits |= 1U << edit_keys[sel_op];
                }
                kbits |= 1U << edit_keys[ctl.mono ? 8 : 9];
            }
        }
    }

    want |= (uint64_t)kbits << 14;
    uint64_t diff = want ^ leds_shown;
    for (unsigned l = 0; l < 41; ++l)
        if ((diff >> l) & 1U) fm1_led_set(l, (int)((want >> l) & 1U));
    leds_shown = want;
}

static void draw(uint32_t held_buttons, uint32_t now)
{
    memset(grid, ' ', sizeof grid);
    memset(attr, A_TEXT, sizeof attr);
    struct groove_view dv;
    groove_get_view(DRUM_TRACK, drum_cursor, &dv);

    if (modal == MODAL_PROJECT) put(0, 0, "PROJECT", A_ACCENT);
    else if (modal == MODAL_BLE) put(0, 0, "BLUETOOTH", A_ACCENT);
    else if (menu == M_RANGER) { put(0, 0, "MR:", A_DIM); put(0, 3, nth_str(ranger_titles, mr_page), A_ACCENT); }
    else if (menu == M_VOICE) { put(0, 0, "VC:", A_DIM); put(0, 3, nth_str(voice_titles_pool, voice_page), A_ACCENT); }
    else if (menu == M_DRUM) put(0, 0, nth_str("DR:SEQ\0DR:SOUND\0DR:FX", drum_view), A_ACCENT);
    else put(0, 0, mix_fx ? "MIX:FX" : "MIX", A_ACCENT);

    if (edit_solo || (menu == M_MIX && (synth_solo | drum_solo))) put(0, 11, "SOLO", A_INVERT);
    else if (mr->bypass) put(0, 11, "BYP", A_INVERT);
    else if (mr->app.cfg.chord.latch) put(0, 11, "HOLD", A_INVERT);
    put_int(0, 15, dv.tempo, false, A_DIM);
    if (recording) put(0, 18, "R", A_INVERT);
    if (dv.playing) put(0, 19, ">", A_ACCENT);

    if (modal == MODAL_PROJECT) draw_project();
    else if (modal == MODAL_BLE) draw_ble();
    else if (menu == M_RANGER) draw_ranger();
    else if (menu == M_VOICE) draw_voice();
    else if (menu == M_DRUM) draw_drum();
    else draw_mix();

    if (notice && (int32_t)(notice_until - now) > 0) {
        memset(grid[14], ' ', COLS);
        put(14, 0, notice, A_INVERT);
    }
    flush();
    update_leds(&dv, held_buttons, now);
}

/* ---- Input: encoders, buttons & keys ----------------------------------------------- */

static void switch_menu(uint32_t keys_now, uint32_t now)
{
    release_keys();
    blocked_keys |= keys_now;
    stop_recording();
    set_edit_solo(false);
    modal = MODAL_NONE;
    mix_fx = 0;
    menu = (uint8_t)((menu + 1U) % M_COUNT);
    if (menu == M_RANGER && mr_page != RP_DEST && mr->edit_part >= SYNTH_COUNT)
        mr->edit_part = SYNTH_COUNT - 1;
    apply_mix();
    say(nth_str("MENU: MIDI-RANGER\0MENU: VOICE\0MENU: DRUM\0MENU: MIX", menu), now);
}

static void handle_encoders(const struct fm1_controls *c)
{
    if (modal == MODAL_PROJECT) {
        int d = c->encoders[0] + c->encoders[6];
        if (d) project_slot = (uint8_t)clamp_i((int)project_slot + d, 0, GROOVE_PROJECT_SLOTS);
        if (c->encoders[2]) project_save = (uint8_t)(c->encoders[2] > 0 && project_slot > 0);
        return;
    }
    if (modal == MODAL_BLE) {
        unsigned flags = groove_settings_radio_flags(), role = groove_settings_role_value();
        if (c->encoders[2]) flags = c->encoders[2] > 0 ? GROOVE_RADIO_ALL : 0;
        if (c->encoders[3]) role = c->encoders[3] > 0 ? FM1_BLE_CENTRAL : FM1_BLE_PERIPHERAL;
        if (c->encoders[2] || c->encoders[3]) (void)groove_settings_radio(flags, role);
        if (c->encoders[4]) groove_settings_clock(c->encoders[4] > 0 ? GROOVE_CLOCK_MIDI : GROOVE_CLOCK_INTERNAL);
        if (c->encoders[5] || c->encoders[0])
            ble_device = (uint8_t)clamp_i((int)ble_device + c->encoders[5] + c->encoders[0], 0, FM1_BLE_MAX_DEVICES - 1);
        return;
    }

    if (menu == M_RANGER) {
        if (c->encoders[0]) {
            int max_p = mr_page == RP_DEST ? CHORD_MAX_PARTS - 1 : SYNTH_COUNT - 1;
            mr->edit_part = (uint8_t)clamp_i((int)mr->edit_part + c->encoders[0], 0, max_p);
            unsigned pv = part_voice(mr->edit_part);
            if (pv < SYNTH_COUNT) sel_voice = (uint8_t)pv;
            if (edit_solo) apply_ranger_edit_solo(true);
        }
        if (c->encoders[1]) {
            int p = ((int)mr_page + c->encoders[1]) % RP_COUNT;
            mr_page = (uint8_t)(p < 0 ? p + RP_COUNT : p);
            if (mr_page != RP_DEST && mr->edit_part >= SYNTH_COUNT) mr->edit_part = SYNTH_COUNT - 1;
        }
        if (c->encoders[6]) {
            unsigned pv = part_voice(mr->edit_part);
            if (pv < SYNTH_COUNT) { groove_control_edit(pv, c->encoders[6], 0, 0); capture_dx7_base(pv); }
        }
        for (unsigned k = 0; k < 4; ++k) if (c->encoders[2 + k]) ranger_knob_edit(k, c->encoders[2 + k]);
    } else if (menu == M_VOICE) {
        if (c->encoders[0]) {
            uint8_t old = sel_voice;
            sel_voice = (uint8_t)clamp_i((int)sel_voice + c->encoders[0], 0, SYNTH_COUNT - 1);
            if (sel_voice != old) { release_keys(); ensure_voice_page(); if (edit_solo) apply_mix(); }
        }
        if (c->encoders[1]) step_voice_page(c->encoders[1]);
        if (c->encoders[6]) {
            if (voice_page == VP_DX7_ENV && groove_source_type(sel_voice) == GROOVE_DX7)
                groove_adsr_enable(sel_voice, c->encoders[6] > 0);
            else { release_keys(); groove_control_edit(sel_voice, c->encoders[6], 0, 0); capture_dx7_base(sel_voice); }
        }
        for (unsigned k = 0; k < 4; ++k) if (c->encoders[2 + k]) voice_knob(k, c->encoders[2 + k], NULL, NULL);
    } else if (menu == M_DRUM) {
        if (c->encoders[0]) {
            sel_drum = (uint8_t)clamp_i((int)sel_drum + c->encoders[0], 0, drum_view == DP_SOUND ? GROOVE_DRUMS : GROOVE_DRUMS - 1);
            if (edit_solo) apply_mix();
        }
        if (c->encoders[1]) {
            if (drum_view == DP_SEQ) drum_seq_page = (uint8_t)((drum_seq_page + (unsigned)(c->encoders[1] + 300)) % 3U);
            else if (drum_view == DP_SOUND) {
                unsigned pages = (groove_tone_count(DRUM_TRACK, sel_drum) + 3U) / 4U;
                if (!pages) pages = 1;
                drum_snd_page = (uint8_t)((drum_snd_page + (unsigned)(c->encoders[1] + 300)) % pages);
            }
        }
        if (c->encoders[6]) {
            unsigned len = groove_sequence_length(DRUM_TRACK);
            drum_cursor = (uint8_t)clamp_i((int)drum_cursor + c->encoders[6], 0, (int)(len ? len : 16U) - 1);
            drum_follow = 0;
        }
        for (unsigned k = 0; k < 4; ++k) if (c->encoders[2 + k]) drum_knob(k, c->encoders[2 + k], NULL, NULL);
    } else {
        if (c->encoders[0]) mix_ch = (uint8_t)clamp_i((int)mix_ch + c->encoders[0], 0, MIX_CHANNELS - 1);
        if (c->encoders[1]) { if (mix_fx) mix_fx_page ^= 1U; else mix_send_dly ^= 1U; }
        if (c->encoders[6]) {
            if (mix_fx) mix_fx_page ^= 1U;
            else mix_ch = c->encoders[6] > 0 ? (mix_ch < SYNTH_COUNT ? SYNTH_COUNT : SYNTH_COUNT + 8U)
                                             : (mix_ch >= SYNTH_COUNT + 8U ? SYNTH_COUNT : 0U);
        }
        for (unsigned k = 0; k < 4; ++k) if (c->encoders[2 + k]) mix_knob_edit(k, c->encoders[2 + k]);
    }
}

static void handle_fx_tap(void)
{
    modal = MODAL_NONE;
    if (menu == M_RANGER) mr_page = mr_page == RP_DEST ? RP_PART : RP_DEST;
    else if (menu == M_VOICE) {
        unsigned want = groove_source_type(sel_voice) == GROOVE_DX7 ? VP_DX7_FX : VP_TONE_FX;
        voice_page = voice_page == want ? VP_HOME : (uint8_t)want;
    } else if (menu == M_DRUM) drum_view = drum_view == DP_FX ? DP_SEQ : DP_FX;
    else mix_fx ^= 1U;
}

static void handle_glo_tap(uint32_t now)
{
    modal = MODAL_NONE;
    if (menu == M_MIX) { mix_toggle_channel(mix_ch, true); return; }
    set_edit_solo(!edit_solo);
    say(edit_solo ? "SOLO ON" : "SOLO OFF", now);
}

static void handle_save(uint32_t now)
{
    if (modal == MODAL_PROJECT) {
        set_edit_solo(false);
        int r = project_slot == 0 ? groove_factory_load(0)
              : project_save ? groove_project_save_slot(project_slot - 1U)
                             : groove_project_load_slot(project_slot - 1U);
        if (!r && (!project_save || project_slot == 0)) sync_from_engine();
        apply_mix();
        say(r ? "FAILED" : project_save && project_slot > 0 ? "PROJECT SAVED" : "PROJECT LOADED", now);
        if (!r) modal = MODAL_NONE;
    } else if (modal == MODAL_BLE) {
        struct fm1_ble_status st;
        fm1_ble_get_status(&st);
        if (st.state == FM1_BLE_CONNECTED || st.state == FM1_BLE_READY) (void)fm1_ble_disconnect();
        else if (st.role == FM1_BLE_CENTRAL && ble_device < st.count) (void)fm1_ble_connect(ble_device);
        else (void)fm1_ble_scan();
    } else {
        release_keys();
        modal = MODAL_PROJECT;
        project_slot = (uint8_t)(groove_project_slot() + 1U);
        project_save = 0;
    }
}

static void handle_buttons(uint32_t held, uint32_t pressed, uint32_t keys_now, uint32_t now)
{
    uint32_t released = prev_buttons & ~held;

    if ((held & (BTN(FX) | BTN(GLO))) == (BTN(FX) | BTN(GLO))) {
        if (!fg_used) { fg_used = 1; switch_menu(keys_now, now); }
        return;
    }

    if (held & BTN(HOME)) {
        if (pressed & (BTN(PLAY) | BTN(SEQ) | BTN(GLO))) home_used = 1;
        if (pressed & BTN(PLAY)) {
            release_keys(); stop_recording(); mr_fm1_panic(mr);
            const uint8_t reset = 0xFF;
            (void)groove_midi_local_direct(&reset, 1);
            say("PANIC", now);
            return;
        }
        if (pressed & BTN(SEQ)) { groove_screen_tap(now); return; }
        if (pressed & BTN(GLO)) { fg_used = 1; release_keys(); modal = MODAL_BLE; return; }
    }
    if (pressed & BTN(HOME)) home_used = 0;

    if ((released & BTN(FX)) && !fg_used) handle_fx_tap();
    if ((released & BTN(GLO)) && !fg_used && !home_used) handle_glo_tap(now);
    if (!(held & (BTN(FX) | BTN(GLO)))) fg_used = 0;

    if ((released & BTN(HOME)) && !home_used) {
        if (modal != MODAL_NONE) { modal = MODAL_NONE; return; }
        if (menu == M_RANGER) { mr_page = RP_PART; if (mr->edit_part >= SYNTH_COUNT) mr->edit_part = SYNTH_COUNT - 1; }
        else if (menu == M_VOICE) voice_page = VP_HOME;
        else if (menu == M_DRUM) { drum_view = DP_SEQ; drum_follow = 1; }
        else if (mix_fx) mix_fx = 0;
        else mix_clear_or_restore(now);
    }

    if (pressed & BTN(SAVE)) handle_save(now);

    if ((pressed & BTN(PLAY)) && !(held & BTN(HOME))) {
        struct groove_view gv; groove_get_view(DRUM_TRACK, 0, &gv);
        const uint8_t m = gv.playing ? 0xFC : 0xFA;
        (void)groove_midi_local(&m, 1);
    }

    if (pressed & BTN(ARP)) { arp_down = 1; arp_used = 0; arp_ms = now; }
    if (arp_down && !arp_used && now - arp_ms >= HOLD_MS) {
        arp_used = 1; release_keys();
        mr_fm1_set_bypass(mr, !mr->bypass);
        say(mr->bypass ? "RANGER BYPASS" : "RANGER ACTIVE", now);
    }
    if (arp_down && !(held & BTN(ARP))) {
        if (!arp_used && modal == MODAL_NONE) {
            if (menu == M_RANGER) {
                uint16_t id = (uint16_t)(PARAM_ID_PART_MUTE + mr->edit_part);
                uint8_t muted = !mr_fm1_param_get(mr, id);
                mr_fm1_param_set(mr, id, muted);
                say(muted ? "PART DISABLED" : "PART ENABLED", now);
            } else if (menu == M_VOICE) {
                unsigned en = !groove_arp_enabled(sel_voice);
                groove_arp_set(sel_voice, en);
                say(en ? "VOICE ARP ON" : "VOICE ARP OFF", now);
            } else if (menu == M_MIX && !mix_fx) mix_toggle_channel(mix_ch, false);
        }
        arp_down = 0;
    }

    if (modal != MODAL_NONE) return;

    if (pressed & BTN(REC)) {
        if (held & BTN(EDIT)) { edit_used = 1; clear_selected_drum(now); }
        else if (menu == M_DRUM) {
            release_keys();
            recording ^= 1U;
            groove_edit_record(recording, DRUM_TRACK, drum_cursor);
            say(recording ? "DRUM REC ON" : "DRUM REC OFF", now);
        }
    }

    if ((held & (BTN(OCT_DOWN) | BTN(OCT_UP))) == (BTN(OCT_DOWN) | BTN(OCT_UP))) {
        if (!oct_used) {
            oct_used = 1;
            uint8_t on = !mr_fm1_param_get(mr, PARAM_ID_LATCH);
            mr_fm1_param_set(mr, PARAM_ID_LATCH, on);
            say(on ? "HOLD ON" : "HOLD OFF", now);
        }
    }
    if ((released & (BTN(OCT_DOWN) | BTN(OCT_UP))) && !oct_used) {
        int dir = (released & BTN(OCT_UP)) ? 1 : -1;
        if (menu == M_DRUM && drum_seq_mode && !recording) {
            unsigned len = groove_sequence_length(DRUM_TRACK);
            int pg = clamp_i((int)(drum_cursor / 16U) + dir, 0, (int)((len ? len : 16U) / 16U) - 1);
            drum_cursor = (uint8_t)(pg * 16 + (drum_cursor & 15U));
            drum_follow = 0;
        } else { release_keys(); octave = (int8_t)clamp_i((int)octave + dir, -2, 2); }
    }
    if (!(held & (BTN(OCT_DOWN) | BTN(OCT_UP)))) oct_used = 0;

    if (pressed & BTN(EDIT)) edit_used = 0;
    if ((released & BTN(EDIT)) && !edit_used) {
        if (menu == M_RANGER) mr_page = mr_page == RP_PART ? RP_VOICE1 : RP_PART;
        else if (menu == M_VOICE) {
            unsigned want = groove_source_type(sel_voice) == GROOVE_DX7 ? VP_DX7_TUNE : VP_TONE_1;
            voice_page = voice_page == want ? VP_HOME : (uint8_t)want;
        } else if (menu == M_DRUM) drum_view = drum_view == DP_SOUND ? DP_SEQ : DP_SOUND;
        else if (!mix_fx) mix_toggle_channel(mix_ch, false);
    }

    if (pressed & BTN(SCL)) {
        if (menu == M_RANGER) mr_page = RP_RHYTHM;
        else if (menu == M_VOICE)
            voice_page = groove_source_type(sel_voice) == GROOVE_DX7
                       ? (voice_page == VP_DX7_SCL ? VP_DX7_CRV : VP_DX7_SCL) : VP_TONE_2;
    }
    if (pressed & BTN(ENV)) {
        if (menu == M_RANGER) mr_page = RP_FEEL;
        else if (menu == M_VOICE) {
            unsigned want = groove_source_type(sel_voice) == GROOVE_DX7 ? VP_DX7_ENV : VP_TONE_1;
            voice_page = voice_page == want ? VP_HOME : (uint8_t)want;
        } else if (menu == M_DRUM) drum_view = DP_SOUND;
    }
    if (pressed & BTN(LFO)) {
        if (menu == M_RANGER) mr_page = RP_CHANCE;
        else if (menu == M_VOICE)
            voice_page = groove_source_type(sel_voice) == GROOVE_DX7
                       ? (voice_page == VP_DX7_LFO1 ? VP_DX7_LFO2 : VP_DX7_LFO1)
                       : (voice_page == VP_TONE_LFO ? VP_HOME : VP_TONE_LFO);
    }
    if ((pressed & BTN(SEQ)) && !(held & BTN(HOME))) {
        if (menu == M_DRUM) {
            release_keys(); blocked_keys |= keys_now;
            drum_seq_mode ^= 1U;
            if (drum_seq_mode) drum_follow = 1;
            say(drum_seq_mode ? "STEP MODE" : "LIVE PADS", now);
        } else if (menu == M_RANGER) mr_page = mr_page == RP_PATTERN ? RP_PART : RP_PATTERN;
    }
}

static void handle_keys(uint32_t keys_raw, uint32_t held_buttons, uint32_t now)
{
    blocked_keys &= keys_raw;
    uint32_t keys = keys_raw & ~blocked_keys, down = keys & ~prev_keys;

    if (modal != MODAL_NONE) { release_keys(); return; }

    if (menu == M_MIX) {
        release_keys();
        if (mix_fx) return;
        for (unsigned i = 0; i < 16; ++i) {
            if (!(down & (1U << white_keys[i]))) continue;
            bool solo = i >= 8;
            unsigned slot = i & 7U;
            if (mix_ch < SYNTH_COUNT) {
                if (slot < SYNTH_COUNT) mix_toggle_channel(slot, solo);
                else {
                    if (solo) drum_solo = drum_solo ? 0 : 0x7FFU;
                    else drum_mute = drum_mute ? 0 : 0x7FFU;
                    apply_mix();
                }
            } else if (mix_ch < SYNTH_COUNT + 8U) mix_toggle_channel(SYNTH_COUNT + slot, solo);
            else if (slot < 3U) mix_toggle_channel(SYNTH_COUNT + 8U + slot, solo);
        }
        return;
    }

    if (menu == M_DRUM) {
        if (drum_seq_mode && !recording) {
            release_keys();
            struct groove_view dv; groove_get_view(DRUM_TRACK, drum_cursor, &dv);
            unsigned first = drum_step_first(&dv);
            for (unsigned i = 0; i < 16; ++i)
                if (down & (1U << white_keys[i])) toggle_drum_step(first + i);
            return;
        }
        uint8_t dch = (uint8_t)(groove_midi_input_channel(DRUM_TRACK) & 15U);
        for (unsigned k = 0; k < 27; ++k) {
            bool is_down = ((keys >> k) & 1U) != 0;
            if (!is_down && key_note[k] != 0xFFU) {
                send_key_msg((uint8_t)(0x80U | (key_chan[k] & 0x0FU)), key_note[k], 0, true);
                key_note[k] = 0xFFU;
            } else if (is_down && key_note[k] == 0xFFU && k < GROOVE_DRUMS) {
                uint8_t note = (uint8_t)groove_drum_note(k);
                sel_drum = (uint8_t)k;
                if (edit_solo) apply_mix();
                key_chan[k] = (uint8_t)(0x80U | dch);
                key_note[k] = note;
                send_key_msg((uint8_t)(0x90U | dch), note, 100, true);
            }
        }
        return;
    }

    if (menu == M_VOICE && (held_buttons & BTN(EDIT))) {
        unsigned type = groove_source_type(sel_voice);
        for (unsigned i = 0; i < 10; ++i) {
            uint32_t bit = 1U << edit_keys[i];
            if (down & bit) {
                edit_used = 1;
                blocked_keys |= bit;
                if (type == GROOVE_DX7) {
                    if (i < 6) {
                        sel_op = op_hold_idx = (uint8_t)i;
                        op_hold_ms = now; op_hold_done = 0;
                        if (voice_page == VP_HOME) voice_page = VP_DX7_TUNE;
                    } else if (i == 6) voice_page = VP_DX7_PRATE;
                    else if (i == 7) voice_page = VP_HOME;
                    else groove_mono_set(sel_voice, i == 8);
                } else if (type == GROOVE_303 && i >= 8) groove_mono_set(sel_voice, i == 8);
            }
        }
        if (type == GROOVE_DX7 && op_hold_idx < 6) {
            if (!(keys_raw & (1U << edit_keys[op_hold_idx]))) op_hold_idx = 0xFFU;
            else if (!op_hold_done && now - op_hold_ms >= 500U) {
                groove_operator_toggle(sel_voice, op_hold_idx);
                op_hold_done = 1;
            }
        }
        keys = keys_raw & ~blocked_keys;
    } else op_hold_idx = 0xFFU;

    bool direct = (menu == M_VOICE);
    unsigned pv = part_voice(mr->edit_part);
    unsigned target_track = direct ? sel_voice : (pv < SYNTH_COUNT ? pv : 0U);
    uint8_t ch = (uint8_t)(groove_midi_input_channel(target_track) & 15U);
    for (unsigned k = 0; k < 27; ++k) {
        bool is_down = ((keys >> k) & 1U) != 0;
        if (!is_down && key_note[k] != 0xFFU) {
            send_key_msg((uint8_t)(0x80U | (key_chan[k] & 0x0FU)), key_note[k], 0, (key_chan[k] & 0x80U) != 0);
            key_note[k] = 0xFFU;
        } else if (is_down && key_note[k] == 0xFFU) {
            int n = 53 + (int)k + 12 * (int)octave;
            if (n < 0 || n > 127) continue;
            key_chan[k] = (uint8_t)((direct ? 0x80U : 0U) | ch);
            key_note[k] = (uint8_t)n;
            send_key_msg((uint8_t)(0x90U | ch), (uint8_t)n, 100, direct);
        }
    }
}

/* ---- FM1 Open screen entry points -------------------------------------------------- */

void groove_screen_init(void)
{
    fm1_controls_init();
    fm1_screen_init();
    fm1_screen_fill(0, 0, FM1_SCREEN_WIDTH, FM1_SCREEN_HEIGHT, 0);
    memset(key_note, 0xFF, sizeof key_note);
    memset(row_sum, 0, sizeof row_sum);
    mr = mr_fm1_glue();
    menu = M_RANGER; modal = MODAL_NONE;
    mr_page = RP_PART; voice_page = VP_HOME; drum_view = DP_SEQ;
    drum_seq_page = drum_snd_page = 0;
    drum_seq_mode = drum_follow = 1;
    drum_cursor = 0;
    mix_fx = mix_fx_page = mix_send_dly = 0;
    sel_voice = sel_op = sel_drum = mix_ch = 0;
    dest_part = 0xFFU; dest_port = MR_FM1_PORT_INTERNAL; dest_chan = 0;
    project_slot = project_save = ble_device = 0;
    octave = 0;
    mem_synth_mute = mem_synth_solo = 0;
    mem_drum_mute = mem_drum_solo = 0;
    edit_solo = 0; ranger_saved_solo = 0;
    prev_keys = blocked_keys = prev_buttons = 0;
    arp_down = arp_used = fg_used = home_used = edit_used = oct_used = recording = 0;
    op_hold_idx = 0xFFU;
    notice = NULL;
    sync_from_engine();
    apply_mix();
    for (unsigned l = 0; l < 41; ++l) fm1_led_set(l, 0);
    leds_shown = 0;
}

void groove_screen_control(void)
{
    if (groove_project_revision() != seen_project_rev) { sync_from_engine(); apply_mix(); }
    struct fm1_controls c;
    fm1_controls_read(&c);
    uint32_t now = fm1_millis(), keys_raw = c.keys & ((1U << 27) - 1U), pressed = c.buttons & ~prev_buttons;

    if (groove_master_update(c.knob)) {
        unsigned lvl = (groove_master_state() >> 16) & 127U;
        strbuf_t s = sb_init(master_buf, sizeof master_buf);
        sb_str(&s, "MASTER "); sb_int(&s, (int)((lvl * 100U + 63U) / 127U), false); sb_char(&s, '%');
        say(master_buf, now);
    }

    if (recording && !groove_edit_recording()) recording = 0;
    if (recording) drum_cursor = (uint8_t)groove_edit_cursor();

    handle_buttons(c.buttons, pressed, keys_raw, now);
    handle_encoders(&c);
    handle_keys(keys_raw, c.buttons, now);

    prev_keys = keys_raw & ~blocked_keys;
    prev_buttons = c.buttons;
    draw(c.buttons, now);
}

void groove_screen_tap(uint32_t now)
{
    if (groove_tempo_tap(now) > 0) say("TAP TEMPO", now);
}

void groove_screen_mmc(unsigned command)
{
    uint8_t m = command == 1 || command == 9 ? 0xFC : command == 2 || command == 3 || command == 6 ? 0xFB : 0;
    if (command == 6 || command == 7) {
        recording = command == 6;
        groove_edit_record(recording, DRUM_TRACK, drum_cursor);
    }
    if (m) (void)groove_midi_local(&m, 1);
}

void groove_screen_snapshot(uint8_t state[8])
{
    memset(state, 0, 8);
    state[0] = menu == M_DRUM ? DRUM_TRACK : sel_voice;
    state[1] = menu;
    state[2] = drum_cursor;
    state[3] = sel_drum;
}

#ifdef FM1_HOST_TEST
int groove_screen_preset(unsigned slot) { return groove_project_load_slot(slot); }
unsigned groove_screen_preset_position(void) { return groove_project_slot(); }
int groove_screen_open(unsigned target) { (void)target; return -1; }
const char *groove_screen_web_knobs(void) { return ""; }
unsigned groove_screen_web_first(void) { return 0; }
int groove_screen_web_step(unsigned step, unsigned toggle) { (void)step; (void)toggle; return -1; }
const void *groove_screen_web_targets(void) { return NULL; }
unsigned groove_screen_web_target_count(void) { return 0; }
unsigned groove_screen_web_context(void) { return 0; }
unsigned groove_screen_web_mask(void) { return 0; }
int groove_screen_web_adjust(unsigned context, unsigned action_, unsigned index, unsigned owner, int delta)
{
    (void)context; (void)action_; (void)index; (void)owner; (void)delta;
    return -1;
}
void groove_screen_web_fine(unsigned fine) { (void)fine; }
const char *fm1_ui_row(unsigned row) { return row < ROWS ? grid[row] : ""; }
unsigned fm1_ui_menu(void) { return menu; }
unsigned fm1_ui_page(void)
{
    if (modal != MODAL_NONE) return 100U + modal;
    return menu == M_RANGER ? mr_page : menu == M_VOICE ? voice_page : menu == M_DRUM ? drum_view : mix_fx;
}
#endif
