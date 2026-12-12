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

enum { M_RANGER, M_SONG, M_VOICE, M_DRUM, M_MIX, M_COUNT };
enum { MODAL_NONE, MODAL_PROJECT, MODAL_BLE };
enum { BAND_H = 16, BANDS = FM1_SCREEN_HEIGHT / BAND_H };
/* 1990s Purple & Turquoise palette (JIANT-inspired dark canvas + value ramp). */
enum {
    C_BG, C_SURF, C_RAISE, C_LINE, C_DIM, C_MID, C_TEXT,
    C_PURP_DK, C_PURP, C_PERI, C_TEAL_DK, C_MAGE,
    C_PURP_LT, C_TURQ, C_TURQ_LT, C_ICE
};
enum { HOLD_MS = 600 };
enum { SYNTH_COUNT = MR_FM1_SYNTH_VOICES, DRUM_TRACK = MR_FM1_DRUM_TRACK, MIX_CHANNELS = SYNTH_COUNT + GROOVE_DRUMS };
enum { PART_COUNT = MR_FM1_PARTS }; /* conducted parts (voices 1..6); voice 7 is the Solo voice */

enum {
    VP_HOME,
    VP_DX7_TUNE, VP_DX7_MODE, VP_DX7_RATE, VP_DX7_LVL, VP_DX7_SCL, VP_DX7_CRV,
    VP_DX7_PRATE, VP_DX7_PLVL, VP_DX7_ENV, VP_DX7_LFO1, VP_DX7_LFO2, VP_DX7_FX,
    VP_TONE_1, VP_TONE_2, VP_TONE_3, VP_TONE_LFO, VP_TONE_FX
};
enum { DP_SEQ, DP_SOUND, DP_FX };
enum {
    RP_PART = 0, RP_DETECT, RP_VOICE1, RP_VOICE2, RP_RHYTHM, RP_GROOVE, RP_FEEL, RP_CHANCE,
    RP_RANDOM, RP_ECHO, RP_VINTAGE, RP_HOLD, RP_DEST, RP_ENS1, RP_ENS2,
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

/* 5x7 uppercase font, ASCII 32..95 (JIANT all-caps style; a..z fold to A..Z). */
static const uint8_t font[64][5] = {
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
    {0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},{0x40,0x40,0x40,0x40,0x40}
};
static const uint16_t pal[16] = {
    0x0822U, /* C_BG      #080512 deep midnight-violet */
    0x1085U, /* C_SURF    #16102A dark royal-indigo card */
    0x28E9U, /* C_RAISE   #281D4A raised purple chip/track */
    0x396DU, /* C_LINE    #3E2E6C 1 px divider/frame */
    0x7B54U, /* C_DIM     #7868A0 muted lavender */
    0xBD5BU, /* C_MID     #B8AADC soft lavender-silver */
    0xF79FU, /* C_TEXT    #F6F2FF crisp lavender-white */
    0x5156U, /* C_PURP_DK #5628B2 deep 90s royal purple */
    0x8A1DU, /* C_PURP    #8A40EE electric 90s purple */
    0x0BB1U, /* C_PERI    #0E788C deep 90s ocean-teal bridge */
    0x0B90U, /* C_TEAL_DK #0E7284 deep 90s teal surface */
    0xEA77U, /* C_MAGE    #E84CB8 90s hot orchid-magenta */
    0xC3DFU, /* C_PURP_LT #C478FF bright orchid-violet */
    0x0678U, /* C_TURQ    #00CCC0 signature 90s turquoise */
    0x67DDU, /* C_TURQ_LT #60F8EC electric 90s aqua */
    0xDFFFU  /* C_ICE     #D8FEFC ice-aqua highlight */
};

static uint8_t fb[FM1_SCREEN_HEIGHT][FM1_SCREEN_WIDTH];
static uint32_t band_sum[BANDS];
static uint16_t band[FM1_SCREEN_WIDTH * BAND_H];
#ifdef FM1_HOST_TEST
static char host_rows[BANDS][41];
#endif

typedef struct {
    char name[10];
    char val[12];
    int16_t ratio; /* 0..127 along Purple->Turquoise ramp + dot angle, -1 = neutral */
} ui_knob_t;

#ifdef MR_FM1_UI_UNITY
#define UI_ENTRY(fn) mr_fm1_ui_##fn
#else
#define UI_ENTRY(fn) groove_screen_##fn
#endif

void UI_ENTRY(tap)(uint32_t now);
static struct {
    /* 32 hottest 1-byte fields at offsets 0..31 -> 16-bit ldrb/strb on Thumb2/PI32. */
    uint8_t menu, modal, mr_page, voice_page, drum_view, drum_seq_page, drum_snd_page;
    uint8_t mix_fx, mix_fx_page, mix_send_dly, sel_voice, sel_op, sel_drum;
    uint8_t drum_cursor, drum_seq_mode, drum_follow, mix_ch;
    uint8_t dest_part, dest_port, dest_chan, project_slot, project_save, ble_device;
    int8_t octave;
    uint8_t synth_mute, synth_solo, edit_solo, recording;
    uint8_t op_hold_idx, op_hold_done, arp_down, fg_used;
    /* Less-frequent scalars + 16-bit / 32-bit fields (all within short base offsets). */
    uint8_t mem_synth_mute, mem_synth_solo, arp_used, home_used, edit_used, oct_used;
    uint8_t boot_state, proj_dirty, state_dirty, was_playing;
    uint16_t drum_mute, drum_solo, mem_drum_mute, mem_drum_solo, ranger_saved_solo;
    uint16_t song_drum_mute; /* a playing song pattern's 808 mutes (song_drums: they apply) */
    uint8_t song_drums, song_page, song_pat, chain_pos, song_dirty;
    uint32_t seen_song_hash;
    mr_fm1_t *mr;
    const char *notice;
    uint32_t seen_project_rev, seen_edit_rev, seen_state_hash, dirty_since, hash_at;
    uint32_t prev_keys, blocked_keys, prev_buttons;
    uint32_t arp_ms, op_hold_ms, notice_until;
    uint64_t leds_shown;
    uint8_t drum_level[GROOVE_DRUMS], synth_pan[SYNTH_COUNT], dx7_cut[SYNTH_COUNT];
    uint8_t dx7_base[SYNTH_COUNT][6], key_note[27], key_chan[27];
    char master_buf[16];
    uint8_t tmp_patch[156];
} ui;

/* ---- compact string & formatting helpers ------------------------------------------- */

static const char *nth_str(const char *pool, unsigned n)
{
    while (n) {
        if (!*pool++) --n;
    }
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

static void set_kv(ui_knob_t *k, const char *lbl, const char *val, int ratio)
{
    set_str(k->name, sizeof k->name, lbl);
    set_str(k->val, sizeof k->val, val);
    k->ratio = (int16_t)ratio;
}

static void set_kvi(ui_knob_t *k, const char *lbl, int val, int maxv)
{
    set_str(k->name, sizeof k->name, lbl);
    bool plus = maxv < 0;
    if (plus) maxv = -maxv;
    set_int(k->val, sizeof k->val, val, plus);
    k->ratio = (int16_t)clamp_i((plus ? val + maxv / 2 : val) * 127 / maxv, 0, 127);
}

static void set_kv127(ui_knob_t *k, const char *lbl, int val)
{
    if (val < 0) set_kv(k, lbl, "--", -1);
    else set_kvi(k, lbl, val, 127);
}

#define WH(w, h)     ((uint16_t)(((unsigned)(w) << 8) | ((unsigned)(h) & 0xFFU)))
#define RC(r, c)     ((uint16_t)(((unsigned)(r) << 4) | ((unsigned)(c) & 15U)))
#define S2(c)        ((uint16_t)((c) | 0x80U))
#define SPLUS(c)     ((uint16_t)((c) | 0x40U))
#define MAXC(n, cs)  ((uint16_t)(((unsigned)(n) << 8) | ((unsigned)(cs) & 0xFFU)))
#define BF(r, fl)    ((uint16_t)((clamp_i((r), 0, 127)) | ((unsigned)(fl) << 8)))

static const uint8_t ramp_cols[6] = {C_PURP_DK, C_PURP, C_PURP_LT, C_PERI, C_TURQ, C_TURQ_LT};

static uint8_t ramp_col(int r)
{
    return ramp_cols[clamp_i(r, 0, 127) * 6 / 128];
}

static void gfx_rrect(int x, int y, uint16_t wh, uint16_t rc)
{
    int w = wh >> 8, h = wh & 0xFF, r = rc >> 4;
    uint8_t c = (uint8_t)(rc & 15U);
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    int r2 = 4 * r * r;
    int y0 = y < 0 ? 0 : y, y1 = y + h > (int)FM1_SCREEN_HEIGHT ? (int)FM1_SCREEN_HEIGHT : y + h;
    for (int py = y0; py < y1; ++py) {
        int iy = py - y, trim = 0;
        if (r > 0) {
            int cy = iy < r ? r - 1 - iy : iy >= h - r ? iy - (h - r) : -1;
            if (cy >= 0) {
                int d = 2 * cy + 1, lim = r2 - d * d;
                for (int t = 2 * r - 1; trim < r && t * t > lim; t -= 2) ++trim;
            }
        }
        int lx = x + trim, rx = x + w - trim;
        if (lx < 0) lx = 0;
        if (rx > (int)FM1_SCREEN_WIDTH) rx = (int)FM1_SCREEN_WIDTH;
        if (rx > lx) memset(&fb[py][lx], c, (size_t)(rx - lx));
    }
}

#ifdef FM1_HOST_TEST
static void host_rec(int x, int y, const char *s)
{
    if (y < 24) return;
    unsigned r = (unsigned)clamp_i(y / BAND_H, 0, BANDS - 1);
    size_t len = strlen(s);
    int col = clamp_i(x / 6, 0, 40 - (int)(len < 40 ? len : 40));
    for (size_t i = 0; i < len && col + (int)i < 40; ++i)
        host_rows[r][col + (int)i] = s[i];
}
#endif

/* Draw text: x < 0 centers at -x; cs bit 7 = 2x scale; high byte = max chars (0 = 24). */
static void gfx_str(int x, int y, const char *s, uint16_t cs)
{
    if (!s || !s[0]) return;
    uint8_t sc = (cs & 0x80U) ? 2U : 1U, c = (uint8_t)(cs & 15U);
    unsigned maxc = cs >> 8, len = (unsigned)strlen(s);
    if (!maxc) maxc = 24U;
    if (len > maxc) len = maxc;
    if (x < 0) x = -x - ((int)len * 6 * sc - sc) / 2;
#ifdef FM1_HOST_TEST
    host_rec(x, y, s);
#endif
    for (unsigned n = 0; n < len; ++n) {
        unsigned ch = (uint8_t)s[n];
        if (ch >= 'a' && ch <= 'z') ch -= 32U;
        const uint8_t *g = font[ch >= 32 && ch < 96 ? ch - 32 : 0];
        for (int gx = 0; gx < 5; ++gx)
            for (int gy = 0; gy < 7; ++gy)
                if ((g[gx] >> gy) & 1U)
                    gfx_rrect(x + gx * sc, y + gy * sc, WH(sc, sc), c);
        x += 6 * sc;
    }
}

static void gfx_int(int x, int y, int v, uint16_t cs)
{
    char b[12];
    set_int(b, sizeof b, v, (cs & 0x40U) != 0);
    gfx_str(x, y, b, (uint16_t)(cs & 0xFF8FU));
}

/* Shared horizontal (vert=0) or vertical (vert=1) Purple->Turquoise pill bar.
 * flags: bit 0 = vertical, bit 1 = dim/muted, bit 2 = dark C_BG track (on raised cards). */
static void gfx_bar(int x, int y, uint16_t wh, uint16_t rf)
{
    int w = wh >> 8, h = wh & 0xFF;
    unsigned flags = rf >> 8, r7 = rf & 0x7FU;
    bool vert = (flags & 1U) != 0, dim = (flags & 2U) != 0;
    int r = (vert ? w : h) / 2, span = vert ? h : w;
    gfx_rrect(x, y, wh, RC(r, (flags & 4U) ? C_BG : C_RAISE));
    int fill = (int)((r7 + (r7 >> 6)) * (unsigned)span >> 7);
    for (int s = 0, a = 0; s < 6 && a < fill; ++s) {
        int b = dim ? fill : (s + 1) * span / 6;
        if (b > fill) b = fill;
        int bx = vert ? x : x + a, by = vert ? y + h - b : y;
        uint16_t bwh = vert ? WH(w, b - a) : WH(b - a, h);
        gfx_rrect(bx, by, bwh, dim ? C_DIM : ramp_cols[s]);
        a = b;
    }
}

static void draw_tabs(const char *pool, unsigned count, unsigned active)
{
    unsigned vis = count < 4U ? count : 4U;
    unsigned start = active > 1U ? active - 1U : 0U;
    if (start + vis > count) start = count - vis;
    int slot = 232 / (int)vis;
    for (unsigned i = 0; i < vis; ++i) {
        unsigned idx = start + i;
        int x = 4 + (int)i * slot, w = slot - 3;
        bool on = idx == active;
        gfx_rrect(x, 25, WH(w, 13), RC(6, on ? C_PURP_LT : C_SURF));
        gfx_str(-(x + w / 2), 28, nth_str(pool, idx), MAXC(w / 6, on ? C_BG : C_DIM));
    }
}

static void draw_pills(int y, unsigned count, unsigned sel, uint32_t on_mask)
{
    for (unsigned i = 0; i < count; ++i) {
        int x = 4 + (int)i * 18;
        bool s = i == sel, on = ((on_mask >> i) & 1U) != 0;
        gfx_rrect(x, y, WH(16, 14), RC(4, s ? C_TURQ_LT : on ? C_PURP_DK : C_SURF));
        char d[2] = {(char)('1' + i), 0};
        gfx_str(-(x + 8), y + 4, d, s ? C_BG : on ? C_TEXT : C_DIM);
    }
}

static void draw_gauges(const ui_knob_t k[4], int y0, int step, unsigned cols)
{
    int cw = cols == 2 ? 112 : 228;
    for (unsigned i = 0; i < 4; ++i) {
        if (!k[i].name[0]) continue;
        int x = 6 + (cols == 2 ? (int)(i & 1U) * 116 : 0);
        int y = y0 + (int)(cols == 2 ? i / 2U : i) * step;
        gfx_rrect(x, y, WH(cw, step - 4), RC(5, C_SURF));
        gfx_str(x + 6, y + 4, k[i].name, MAXC(9, C_MID));
        size_t vl = strlen(k[i].val);
        unsigned mv = cols == 2 ? 8U : 11U;
        if (vl > mv) vl = mv;
        gfx_str(x + cw - 5 - (int)vl * 6, y + 4, k[i].val, MAXC(mv, k[i].ratio >= 64 ? C_TURQ_LT : C_TEXT));
        gfx_bar(x + 6, y + step - 11, WH(cw - 12, 4), BF(k[i].ratio >= 0 ? k[i].ratio : 64, 0));
    }
}

static void fmt_pan(char b[12], unsigned pan)
{
    strbuf_t s = sb_init(b, 12);
    if (pan == 64) sb_char(&s, 'C');
    else { sb_char(&s, pan < 64 ? 'L' : 'R'); sb_int(&s, pan < 64 ? 64 - (int)pan : (int)pan - 64, false); }
}

static const char note_names_pool[] = "C\0C#\0D\0D#\0E\0F\0F#\0G\0G#\0A\0A#\0B";

static void fmt_note(char b[12], unsigned note)
{
    strbuf_t s = sb_init(b, 12);
    sb_str(&s, nth_str(note_names_pool, note % 12U));
    sb_int(&s, (int)(note / 12U) - 1, false);
}

static void say(const char *text, uint32_t now)
{
    ui.notice = text;
    ui.notice_until = now + 1800U;
}

static void flush(void)
{
    unsigned sent = 0;
    for (unsigned b = 0; b < BANDS && sent < 5; ++b) {
        const uint32_t *w = (const uint32_t *)&fb[b * BAND_H][0];
        uint32_t sum = 2166136261U;
        for (unsigned i = 0; i < (FM1_SCREEN_WIDTH * BAND_H) / 4U; ++i)
            sum = (sum ^ w[i]) * 16777619U;
        if (sum == band_sum[b]) continue;
        const uint8_t *src = &fb[b * BAND_H][0];
        for (unsigned i = 0; i < FM1_SCREEN_WIDTH * BAND_H; ++i)
            band[i] = pal[src[i] & 15U];
        fm1_screen_blit(0, b * BAND_H, FM1_SCREEN_WIDTH, BAND_H, band, FM1_SCREEN_WIDTH * BAND_H);
        band_sum[b] = sum;
        ++sent;
    }
}

static void draw_knobs(const ui_knob_t k[4])
{
    /* 17-point 270 deg orbit (135..405 deg) at radius 20 around ball center. */
    static const int8_t dx[17] = {-14,-18,-20,-20,-18,-15,-11,-6,0,6,11,15,18,20,20,18,14};
    static const int8_t dy[17] = {14,9,4,-2,-8,-13,-17,-19,-20,-19,-17,-13,-8,-2,4,9,14};
    gfx_rrect(0, 173, WH(FM1_SCREEN_WIDTH, 1), C_LINE);
    for (unsigned i = 0; i < 4; ++i) {
        int cx = 30 + (int)i * 60, cy = 200;
        bool used = k[i].name[0] != 0;
        uint8_t col = !used ? C_SURF : k[i].ratio >= 0 ? ramp_col(k[i].ratio) : C_PURP;
        gfx_rrect(cx - 19, cy - 19, WH(38, 38), RC(19, col));
        if (!used) { gfx_str(-cx, cy - 3, "--", C_DIM); continue; }
        if (k[i].ratio >= 0) {
            unsigned r7 = (unsigned)clamp_i(k[i].ratio, 0, 127);
            unsigned idx = (r7 + (r7 >> 6)) >> 3;
            int ox = cx + dx[idx], oy = cy + dy[idx];
            gfx_rrect(ox - 4, oy - 4, WH(8, 8), RC(4, C_BG));
            gfx_rrect(ox - 3, oy - 3, WH(6, 6), RC(3, C_ICE));
        }
        uint8_t fg = col >= C_PURP_LT ? C_BG : C_TEXT;
        if (strlen(k[i].val) <= 2) gfx_str(-cx, cy - 7, k[i].val, MAXC(2, S2(fg)));
        else gfx_str(-cx, cy - 3, k[i].val, MAXC(6, fg));
        gfx_str(-cx, 227, k[i].name, MAXC(9, C_MID));
    }
}

/* ---- engine state, track layout & isolated solo / mixer ---------------------------- */

static bool is_synth_type(unsigned type)
{
    return type == GROOVE_DX7 || type == GROOVE_303 || type == GROOVE_PSG || type == GROOVE_PLUCK;
}

static void capture_dx7_base(unsigned t)
{
    if (t >= SYNTH_COUNT || groove_source_type(t) != GROOVE_DX7 || groove_fm_copy(t, ui.tmp_patch, NULL)) return;
    for (unsigned op = 0; op < 6; ++op) ui.dx7_base[t][op] = ui.tmp_patch[(5U - op) * 21U + 16U];
    ui.dx7_cut[t] = 64;
}

static void apply_dx7_cutoff(unsigned t)
{
    if (t >= SYNTH_COUNT || groove_source_type(t) != GROOVE_DX7 || groove_fm_copy(t, ui.tmp_patch, NULL)) return;
    uint8_t carriers = dx7_carriers[ui.tmp_patch[134] & 31U];
    uint8_t mod_mask = carriers == 0x3FU ? 0x38U : (uint8_t)(~carriers & 0x3FU);
    unsigned cut = ui.dx7_cut[t];
    for (unsigned op = 0; op < 6; ++op) {
        if (!((mod_mask >> op) & 1U)) continue;
        unsigned base = ui.dx7_base[t][op];
        unsigned want = cut <= 64U ? (base * cut + 32U) / 64U
                                   : base + ((99U - base) * (cut - 64U) + 31U) / 63U;
        if (want > 99U) want = 99U;
        unsigned prm = (5U - op) * 21U + 16U;
        int diff = (int)want - (int)ui.tmp_patch[prm];
        if (diff) groove_fm_edit(t, prm, diff);
    }
}

static void send_pan(unsigned t, uint8_t pan)
{
    if (t >= SYNTH_COUNT) return;
    ui.synth_pan[t] = pan;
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

static void edit_pan(unsigned t, int delta)
{
    send_pan(t, (uint8_t)clamp_i((int)ui.synth_pan[t] + delta, 0, 127));
}

static void edit_synth_cutoff(unsigned t, unsigned type, int delta)
{
    if (type == GROOVE_DX7) {
        ui.dx7_cut[t] = (uint8_t)clamp_i((int)ui.dx7_cut[t] + delta, 0, 127);
        apply_dx7_cutoff(t);
    } else groove_tone_edit(t, 0, type == GROOVE_303 ? 0U : 1U, delta);
}

static void edit_drum_named(unsigned d, const char *want, int delta)
{
    unsigned p = find_drum_param(d, want);
    if (p != 0xFFU) groove_tone_edit(DRUM_TRACK, d, p, delta);
}

static void sync_from_engine(void)
{
    for (unsigned t = 0; t < SYNTH_COUNT; ++t) {
        if (!is_synth_type(groove_source_type(t))) (void)groove_source_set(t, GROOVE_DX7);
        capture_dx7_base(t);
        ui.synth_pan[t] = 64;
    }
    if (groove_source_type(DRUM_TRACK) != GROOVE_808) (void)groove_source_set(DRUM_TRACK, GROOVE_808);

    ui.synth_mute = ui.synth_solo = 0;
    ui.drum_mute = ui.drum_solo = 0;
    for (unsigned t = 0; t < GROOVE_TRACKS; ++t) {
        struct groove_view gv;
        groove_get_view(t, 0, &gv);
        if (gv.solo) groove_mix_toggle(t, 1);
        if (t < SYNTH_COUNT && gv.muted) ui.synth_mute |= (uint8_t)(1U << t);
        if (t == DRUM_TRACK && gv.muted) groove_mix_toggle(DRUM_TRACK, 0);
    }
    uint8_t vals[GROOVE_TONE_PARAMS];
    for (unsigned d = 0; d < GROOVE_DRUMS; ++d)
        ui.drum_level[d] = !groove_tone_copy(DRUM_TRACK, d, vals) ? vals[0] : 64;
    ui.seen_project_rev = groove_project_revision();
}

static void apply_ranger_edit_solo(bool on)
{
    for (unsigned p = 0; p < CHORD_MAX_PARTS; ++p) {
        uint8_t v = on ? (p == ui.mr->edit_part ? 1U : 0U) : (uint8_t)((ui.ranger_saved_solo >> p) & 1U);
        mr_fm1_param_set_base(ui.mr, (uint16_t)(PARAM_ID_PART_SOLO + p), v);
    }
}

static bool synth_audible(unsigned t)
{
    if (t >= SYNTH_COUNT) return false;
    if (ui.menu == M_VOICE && ui.edit_solo) return t == ui.sel_voice;
    bool any_solo = (ui.synth_solo | ui.drum_solo) != 0;
    return (!any_solo || ((ui.synth_solo >> t) & 1U)) && !((ui.synth_mute >> t) & 1U);
}

static bool drum_audible(unsigned d)
{
    if (d >= GROOVE_DRUMS) return true;
    if (ui.menu == M_DRUM && ui.edit_solo && ui.sel_drum < GROOVE_DRUMS) return d == ui.sel_drum;
    bool any_solo = (ui.synth_solo | ui.drum_solo) != 0;
    uint16_t mute = ui.song_drums ? ui.song_drum_mute : ui.drum_mute;
    return (!any_solo || ((ui.drum_solo >> d) & 1U)) && !((mute >> d) & 1U);
}

static void apply_drums(void)
{
    uint8_t vals[GROOVE_TONE_PARAMS];
    for (unsigned d = 0; d < GROOVE_DRUMS; ++d) {
        unsigned want = drum_audible(d) ? ui.drum_level[d] : 0U;
        if (!groove_tone_copy(DRUM_TRACK, d, vals) && want != vals[0])
            groove_tone_edit(DRUM_TRACK, d, 0, (int)want - (int)vals[0]);
    }
}

/* board.drum_mute: a song pattern's 808 mutes override the mixer's while it plays. */
static void song_drums(void *ctx, bool on, uint16_t mask)
{
    (void)ctx;
    ui.song_drums = on;
    ui.song_drum_mute = mask & 0x7FFU;
    apply_drums();
}

static void apply_mix(void)
{
    if (ui.menu == M_RANGER && ui.edit_solo) apply_ranger_edit_solo(true);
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
    apply_drums();
}

static void edit_drum_level(unsigned d, int delta, int maxv)
{
    ui.drum_level[d] = (uint8_t)clamp_i((int)ui.drum_level[d] + delta, 0, maxv);
    apply_mix();
}

static void set_edit_solo(bool on)
{
    if (ui.edit_solo == on) return;
    if (ui.menu == M_RANGER) {
        if (on) {
            ui.ranger_saved_solo = 0;
            for (unsigned p = 0; p < CHORD_MAX_PARTS; ++p)
                if (mr_fm1_param_get(ui.mr, (uint16_t)(PARAM_ID_PART_SOLO + p)))
                    ui.ranger_saved_solo |= (uint16_t)(1U << p);
        } else apply_ranger_edit_solo(false);
    }
    ui.edit_solo = (uint8_t)on;
    apply_mix();
    if (!on) ui.seen_edit_rev = groove_edit_revision();
}

static unsigned synth_engine_idx(unsigned type)
{
    for (unsigned i = 0; i < 4; ++i) if (synth_engines[i] == type) return i;
    return 0;
}

static void set_synth_engine(unsigned t, int delta)
{
    if (t >= SYNTH_COUNT || !delta) return;
    unsigned cur = groove_source_type(t), idx = synth_engine_idx(cur);
    unsigned next = synth_engines[((int)idx + delta % 4 + 4) % 4];
    if (next != cur && groove_source_set(t, next) == 0) {
        capture_dx7_base(t);
        send_pan(t, ui.synth_pan[t]);
        apply_mix();
    }
}

static unsigned part_voice(unsigned part)
{
    const app_config_t *c = app_config(&ui.mr->app);
    for (unsigned d = 0; d < c->dest_count; ++d)
        if (c->dest[d].part == part && c->dest[d].port == MR_FM1_PORT_INTERNAL && c->dest[d].channel < SYNTH_COUNT)
            return c->dest[d].channel;
    return 0xFFU;
}

static const char *synth_patch_name(unsigned t, const struct groove_view *gv, char buf[11])
{
    if (gv->type == GROOVE_DX7) {
        memset(buf, 0, 11);
        if (t < SYNTH_COUNT && !groove_fm_copy(t, ui.tmp_patch, NULL)) {
            for (unsigned i = 0; i < 10; ++i) {
                uint8_t c = ui.tmp_patch[145 + i];
                buf[i] = c >= 32 && c < 127 ? (char)c : ' ';
            }
        }
        return buf;
    }
    if (gv->type == GROOVE_303) return gv->program ? "SQUARE" : "SAW";
    if (gv->type == GROOVE_PSG) return nth_str("YM\0AY\0NOISE\0MIX", gv->program & 3U);
    return "PLUCK";
}

/* ---- keys -------------------------------------------------------------------------- */

static void send_key_msg(uint8_t status, uint8_t a, uint8_t b, bool direct)
{
    const uint8_t m[3] = {status, a, b};
    if (direct) (void)groove_midi_local_direct(m, 3);
    else (void)groove_midi_local(m, 3);
}

static void release_key(unsigned k)
{
    if (ui.key_note[k] == 0xFFU) return;
    send_key_msg((uint8_t)(0x80U | (ui.key_chan[k] & 0x0FU)), ui.key_note[k], 0, (ui.key_chan[k] & 0x80U) != 0);
    ui.key_note[k] = 0xFFU;
}

static void release_keys(void)
{
    for (unsigned k = 0; k < 27; ++k) release_key(k);
}

static void stop_recording(void)
{
    if (!ui.recording) return;
    ui.recording = 0;
    groove_edit_record(0, DRUM_TRACK, ui.drum_cursor);
}

void groove_midi_panel_reset(void) { memset(ui.key_note, 0xFF, sizeof ui.key_note); }

/* ---- Menu 1: MIDI-RANGER ----------------------------------------------------------- */

static const char ranger_titles[] =
    "PART\0DETECT\0VOICE 1\0VOICE 2\0RHYTHM\0GROOVE\0FEEL\0CHANCE\0RANDOM\0ECHO\0VINTAGE\0HOLD\0DEST\0ENS 1\0ENS 2";

/* Frozen first-instance param IDs per page x 4 knobs (0xFFFF = custom / unused). */
static const uint16_t ranger_ids[RP_COUNT][4] = {
    {0xFFFF, 0xFFFF, 0xFFFF, PARAM_ID_PART_GAIN},
    {235, 236, 237, 320},      /* DETECT: mode, key, scale, reach */
    {4, 20, 36, 52},           /* VOICE 1: plays, inversion, octave, voices */
    {698, 714, 0xFFFF, 0xFFFF},/* VOICE 2: harmony, harmony_mode */
    {68, 84, 100, 116},        /* RHYTHM: rhythm, rate, gate, span */
    {270, 132, 286, 682},      /* GROOVE: swing, strum, strum_dir, nudge */
    {238, 302, 254, 321},      /* FEEL: velocity, balance, humanize, reach */
    {337, 353, 449, 465},      /* CHANCE: chance, cond, lock, seed */
    {385, 401, 417, 433},      /* RANDOM: rand_oct, rand_note, ratchet, ratchet_max */
    {154, 170, 186, 202},      /* ECHO: follow, delay, shift, level */
    {482, 498, 514, 369},      /* VINTAGE: vintage, drift, bend_range, neighbor */
    {PARAM_ID_LATCH, 1, 0xFFFF, 0xFFFF}, /* HOLD: hold, chords (the song replaced patterns) */
    {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF}, /* DEST */
    {148, 149, 150, 151},      /* ENS 1: pattern, deal, rate, gate */
    {153, 152, 319, 2}         /* ENS 2: density, span, swing, settle */
};

static bool is_ranger_global(void)
{
    return ui.mr_page == RP_DETECT || ui.mr_page >= RP_ENS1;
}

static void set_ranger_page(uint8_t pg)
{
    ui.mr_page = pg;
    if (pg != RP_DEST && ui.mr->edit_part >= PART_COUNT) ui.mr->edit_part = PART_COUNT - 1;
}

static void fmt_mode(char b[16], const chord_config_t *cc)
{
    strbuf_t s = sb_init(b, 16);
    if (cc->mode == CHORD_MODE_DIATONIC) {
        sb_str(&s, "DIAT ");
        sb_str(&s, nth_str(note_names_pool, cc->key % 12U));
        sb_char(&s, ' ');
        sb_str(&s, nth_str("MAJ\0MIN\0DOR\0MIX\0HMN", cc->scale % CHORD_NUM_SCALES));
    } else {
        sb_str(&s, nth_str("CASIO\0FINGERED\0DIATONIC\0MEMORY", cc->mode % CHORD_NUM_MODES));
    }
}

static const param_desc_t *ranger_param(unsigned pg, unsigned k)
{
    uint16_t id = ranger_ids[pg][k];
    return id == 0xFFFFU ? NULL : param_find(id, NULL);
}

static void dest_sync_cursor(void)
{
    if (ui.dest_part == ui.mr->edit_part) return;
    ui.dest_part = ui.mr->edit_part;
    const app_config_t *c = app_config(&ui.mr->app);
    for (uint8_t i = 0; i < c->dest_count; ++i)
        if (c->dest[i].part == ui.dest_part) {
            ui.dest_port = c->dest[i].port;
            ui.dest_chan = c->dest[i].channel;
            return;
        }
    ui.dest_port = ui.dest_part < PART_COUNT ? MR_FM1_PORT_INTERNAL : MR_FM1_PORT_USB;
    ui.dest_chan = ui.dest_part < PART_COUNT ? ui.dest_part : (ui.dest_part & 15U);
}

static void ranger_knob_edit(unsigned k, int delta)
{
    uint8_t part = ui.mr->edit_part;
    if (ui.mr_page == RP_PART && k < 3) {
        unsigned v = part_voice(part);
        if (k == 0) mr_fm1_param_set(ui.mr, (uint16_t)(PARAM_ID_PART_MUTE + part), delta > 0 ? 0U : 1U);
        else if (k == 1 && v < SYNTH_COUNT) { release_keys(); set_synth_engine(v, delta); }
        else if (k == 2 && v < SYNTH_COUNT) { groove_control_edit(v, delta, 0, 0); capture_dx7_base(v); }
        return;
    }
    if (ui.mr_page == RP_DEST) {
        dest_sync_cursor();
        const app_config_t *c = app_config(&ui.mr->app);
        int at = app_dest_find(c->dest, c->dest_count, part, ui.dest_port, ui.dest_chan);
        if (k == 0) {
            ui.dest_port = (uint8_t)clamp_i((int)ui.dest_port + delta, MR_FM1_PORT_INTERNAL, MR_FM1_PORT_BLE);
            if (ui.dest_port == MR_FM1_PORT_INTERNAL && ui.dest_chan >= SYNTH_COUNT) ui.dest_chan = SYNTH_COUNT - 1;
        } else if (k == 1) {
            ui.dest_chan = (uint8_t)clamp_i((int)ui.dest_chan + delta, 0, ui.dest_port == MR_FM1_PORT_INTERNAL ? SYNTH_COUNT - 1 : 15);
        } else if (k == 2) {
            if ((delta > 0) != (at >= 0)) mr_fm1_dest_toggle(ui.mr, part, ui.dest_port, ui.dest_chan);
        } else if (k == 3 && at >= 0) {
            mr_fm1_dest_octave(ui.mr, part, ui.dest_port, ui.dest_chan, delta);
        }
        return;
    }
    const param_desc_t *d = ranger_param(ui.mr_page, k);
    if (!d) return;
    uint16_t id = param_edit_id(d, part);
    int cur = mr_fm1_param_get(ui.mr, id), next = clamp_i(cur + delta, 0, (int)d->count - 1);
    if (next != cur) {
        mr_fm1_param_set(ui.mr, id, (uint8_t)next);
        if (ui.menu == M_RANGER && ui.edit_solo) apply_ranger_edit_solo(true);
    }
}

static void set_param_knob(ui_knob_t *k, const param_desc_t *d, unsigned part)
{
    if (!d) return;
    int raw = mr_fm1_param_get(ui.mr, param_edit_id(d, part));
    set_str(k->name, sizeof k->name, d->short_name);
    param_format(d, raw, k->val, sizeof k->val);
    k->ratio = (int16_t)(d->count > 1 ? raw * 127 / (d->count - 1) : 127);
}

static void draw_ranger(ui_knob_t kn[4])
{
    draw_tabs(ranger_titles, RP_COUNT, ui.mr_page);

    const app_config_t *cfg = app_config(&ui.mr->app);
    uint8_t part = ui.mr->edit_part;
    if (is_ranger_global()) {
        gfx_rrect(4, 42, WH(46, 16), RC(5, C_PURP_DK));
        gfx_str(-27, 47, "GLOBAL", C_TURQ_LT);
        gfx_rrect(53, 42, WH(77, 16), RC(5, C_SURF));
        gfx_str(-91, 47, "ALL PARTS", C_MID);
    } else {
        uint32_t on_mask = 0;
        for (unsigned p = 0; p < PART_COUNT; ++p) if (!cfg->chord.parts[p].mute) on_mask |= 1U << p;
        draw_pills(43, PART_COUNT, part, on_mask);
    }

    char chord[24];
    mr_panel_chord_name(app_harmony(&ui.mr->app), chord, sizeof chord);
    bool has_ch = chord[0] != 0 && chord[0] != '-';
    if (!has_ch) fmt_mode(chord, &cfg->chord);
    gfx_rrect(134, 42, WH(102, 16), RC(5, has_ch ? C_TEAL_DK : C_SURF));
    gfx_str(-185, 47, chord, MAXC(14, has_ch ? C_TURQ_LT : C_MID));

    unsigned v = part_voice(part);
    bool muted = cfg->chord.parts[part].mute != 0;

    if (ui.mr_page == RP_PART) {
        const param_desc_t *gd = ranger_param(RP_PART, 3);
        for (unsigned p = 0; p < PART_COUNT; ++p) {
            int y = 62 + (int)p * 15;
            unsigned pv = part_voice(p);
            bool sel = p == part, on = !cfg->chord.parts[p].mute;
            uint8_t fg = sel || on ? C_TEXT : C_DIM;
            gfx_rrect(4, y, WH(232, 14), RC(4, sel ? C_RAISE : on ? C_SURF : C_BG));
            if (sel) gfx_rrect(4, y, WH(3, 14), RC(1, C_TURQ_LT));
            gfx_int(11, y + 4, (int)p + 1, sel ? C_TURQ_LT : fg);
            gfx_rrect(21, y + 4, WH(6, 6), RC(3, on ? C_TURQ_LT : C_RAISE));
            if (pv < SYNTH_COUNT) {
                struct groove_view gv;
                groove_get_view(pv, 0, &gv);
                gfx_rrect(31, y + 2, WH(23, 10), RC(3, sel ? C_PURP_DK : C_RAISE));
                gfx_str(34, y + 4, src_name(gv.type), sel ? C_TURQ_LT : on ? C_PURP_LT : C_DIM);
                char nm[11];
                gfx_str(58, y + 4, synth_patch_name(pv, &gv, nm), MAXC(10, fg));
                int gn = gd ? mr_fm1_param_get(ui.mr, param_edit_id(gd, p)) * 127 / (gd->count - 1) : 100;
                gfx_bar(190, y + 5, WH(40, 4), BF(gn, (on ? 0U : 2U) | (sel ? 4U : 0U)));
            } else gfx_str(34, y + 4, "EXTERNAL", C_DIM);
        }
        set_kv(&kn[0], "Enable", muted ? "OFF" : "ON", muted ? 0 : 127);
        if (v < SYNTH_COUNT) {
            struct groove_view gv;
            groove_get_view(v, 0, &gv);
            set_kv(&kn[1], "Engine", src_name(gv.type), (int)synth_engine_idx(gv.type) * 42);
            set_kvi(&kn[2], "Preset", (int)gv.program + 1, 32);
        } else {
            set_kv(&kn[1], "Engine", "--", -1);
            set_kv(&kn[2], "Preset", "--", -1);
        }
        set_param_knob(&kn[3], gd, part);
    } else if (ui.mr_page == RP_DEST) {
        dest_sync_cursor();
        int at = app_dest_find(cfg->dest, cfg->dest_count, part, ui.dest_port, ui.dest_chan);
        gfx_str(8, 64, "DEST ROUTING", C_PURP_LT);
        int y = 76;
        for (uint8_t i = 0; i < cfg->dest_count && y < 164; ++i) {
            if (cfg->dest[i].part != part) continue;
            char pn[10];
            mr_fm1_port_name(cfg->dest[i].port, pn, sizeof pn);
            gfx_rrect(6, y, WH(228, 17), RC(5, C_SURF));
            gfx_rrect(11, y + 3, WH(52, 11), RC(4, C_PURP_DK));
            gfx_str(-37, y + 5, pn, MAXC(7, C_TURQ_LT));
            gfx_str(74, y + 5, "CH", C_DIM);
            gfx_int(90, y + 5, (int)cfg->dest[i].channel + 1, C_TEXT);
            gfx_str(164, y + 5, "OCT", C_DIM);
            gfx_int(188, y + 5, cfg->dest[i].octave, SPLUS(C_TURQ_LT));
            y += 20;
        }
        set_str(kn[0].name, sizeof kn[0].name, "Port");
        mr_fm1_port_name(ui.dest_port, kn[0].val, sizeof kn[0].val);
        kn[0].ratio = (int16_t)(ui.dest_port * 63);
        set_kvi(&kn[1], "Chan", (int)ui.dest_chan + 1, 16);
        set_kv(&kn[2], "Plays", at >= 0 ? "ON" : "OFF", at >= 0 ? 127 : 0);
        if (at >= 0) set_kvi(&kn[3], "Octave", cfg->dest[at].octave, -8);
        else set_kv(&kn[3], "Octave", "--", -1);
    } else {
        for (unsigned k = 0; k < 4; ++k) set_param_knob(&kn[k], ranger_param(ui.mr_page, k), part);
        draw_gauges(kn, 66, 26, 1);
    }
}

/* ---- Menu 2: SONG (plan/05: patterns, chain, live P-locks) ------------------------- */

enum { SP_PLAY, SP_CHAIN, SP_LOCKS, SP_COUNT };
static const char song_pages[] = "PLAY\0CHAIN\0LOCKS";
#define SONG (&ui.mr->song)

/* REC (SONG or MIDI-RANGER menu): a live take into the selected pattern, or its end. */
static void song_rec_toggle(uint32_t now)
{
    mr_song_t *s = SONG;
    const transport_t *tr = app_transport(&ui.mr->app);
    uint32_t t = ui.mr->hal.now_us(ui.mr);
    if (s->rec_state == MR_SONG_REC_IDLE) mr_song_rec_start(s, ui.song_pat, tr, t, app_harmony_rev(&ui.mr->app));
    else mr_song_rec_stop(s, tr, t, true);
    say(s->rec_state ? "SONG REC" : "SONG REC OFF", now);
}

/* White keys 1..8: play pattern n (now, or at the end of the playing one). */
static void song_launch(unsigned pat)
{
    mr_song_t *s = SONG;
    ui.song_pat = (uint8_t)pat;
    if (s->mode != MR_SONG_PATTERN) mr_song_set_mode(s, MR_SONG_PATTERN);
    mr_song_select_pat(s, (uint8_t)pat);
    s->plock_pat = (uint8_t)pat; /* armed P-locks follow the selected pattern */
}

/* Edit (delta) and/or show (out) knob k of the song page. Most knobs clamp one byte of the
 * bank (`f`, lo..hi); edits go straight into it (flash: no API copies), then flag the song to
 * re-evaluate. */
static void song_knob(unsigned k, int delta, ui_knob_t *out)
{
    static const char lbl[] = "Mode\0Rec Bars\0Quantize\0Solo Ch\0Pattern\0Repeats\0Delete\0Loop\0"
                              "P-Lock\0Locks\0\0Drums";
    mr_song_t *s = SONG;
    mr_song_bank_t *b = &s->bank;
    mr_song_pat_t *p = &b->pats[ui.song_pat];
    unsigned c = ui.chain_pos, n = b->chain_len, idx = ui.song_page * 4U + k;
    mr_song_chain_step_t *cs = &b->chain[c < n ? c : 0];
    uint8_t *f = NULL, solo = b->solo_port ? (uint8_t)(b->solo_ch + 1U) : 0U, mode = s->mode, bars = 0;
    int lo = 0, hi = 1, v = 0;
    if (out) { out->name[0] = out->val[0] = 0; out->ratio = -1; }
    if (idx == 10 || (c >= n && (idx == 5 || idx == 6))) return;
    while (bars + 1U < MR_SONG_NUM_BAR_OPTS && mr_song_bar_opts[bars] < b->rec_bars) ++bars;
    switch (idx) {
    case 0: f = &mode; hi = MR_SONG_NUM_MODES - 1; break;
    case 1: f = &bars; hi = MR_SONG_NUM_BAR_OPTS - 1; break;
    case 2: f = &b->rec_quantize; hi = MR_SONG_NUM_QUANTS - 1; break;
    case 3: f = &solo; hi = 16; break; /* Off, or channel 1..16 of the FM-1's own engine */
    case 4:
        if (c < n) { f = &cs->pat; hi = MR_SONG_MAX_PATTERNS - 1; break; }
        /* "+ ADD": append the selected pattern */
        if (delta > 0 && n < MR_SONG_CHAIN_MAX) b->chain[b->chain_len++] = (mr_song_chain_step_t){ui.song_pat, 1};
        break;
    case 5: f = &cs->repeats; lo = 1; hi = 16; break;
    case 6: /* turn left: delete the step */
        if (delta < 0) { memmove(cs, cs + 1, (n - c - 1U) * sizeof *cs); b->chain_len--; }
        break;
    case 7: f = &b->chain_loop; break;
    case 8: f = (uint8_t *)&s->plock_armed; s->plock_pat = ui.song_pat; break;
    case 9: f = &p->lock_count; hi = p->lock_count; break; /* turn left: drop the newest lock */
    default: /* the mixer's 808 mutes as they are now, on this pattern */
        if (delta) mr_song_lock_drum_mute(s, ui.song_pat, delta > 0, ui.drum_mute);
        v = p->has_drum_mute;
        break;
    }
    if (f) {
        if (delta) *f = (uint8_t)clamp_i((int)*f + delta, lo, hi);
        v = *f;
    }
    if (delta) {
        if (idx == 0) mr_song_set_mode(s, (mr_song_mode_t)mode);
        else if (idx == 1) b->rec_bars = mr_song_bar_opts[bars];
        else if (idx == 3) { b->solo_port = solo ? MR_FM1_PORT_INTERNAL : 0; if (solo) b->solo_ch = (uint8_t)(solo - 1U); }
    }
    if (out) {
        const char *t = idx == 0 ? nth_str("OFF\0PAT\0SONG", (unsigned)v) : idx == 2 ? mr_song_quant_name((uint8_t)v)
                      : idx == 6 ? "<" : idx == 4 && !f ? "ADD"
                      : (idx >= 7 ? idx != 9 : idx == 3 && !v) ? (v ? "ON" : "OFF") : NULL;
        set_str(out->name, sizeof out->name, nth_str(lbl, idx));
        if (idx == 1) v = b->rec_bars;
        if (t) set_str(out->val, sizeof out->val, t);
        else set_int(out->val, sizeof out->val, v + (idx == 4), false);
        out->ratio = (int16_t)clamp_i(v * 127 / (hi > 0 ? hi : 1), 0, 127);
    }
    if (delta) { s->chain_done = false; s->dirty_eval = s->locks_dirty = true; s->rev++; }
}

static void draw_song(ui_knob_t kn[4])
{
    mr_song_t *s = SONG;
    const mr_song_bank_t *b = &s->bank;
    const mr_song_pat_t *p = &b->pats[ui.song_pat];
    draw_tabs(song_pages, SP_COUNT, ui.song_page);

    uint32_t used = 0;
    for (unsigned i = 0; i < MR_SONG_MAX_PATTERNS; ++i)
        if (b->pats[i].event_count) used |= 1U << i;
    draw_pills(43, MR_SONG_MAX_PATTERNS, ui.song_pat, used);

    int y = 64;
    if (ui.song_page == SP_PLAY) {
        /* The pattern's chords, the playing one lit. */
        bool here = s->playing_active && s->active_pat == ui.song_pat;
        for (unsigned i = 0; i < p->event_count; ++i) {
            const mr_song_event_t *e = &p->events[i];
            chord_harmony_t h;
            char v[16];
            mr_song_event_to_harmony(e, &h);
            mr_panel_chord_name(&h, v, sizeof v);
            bool on = here && s->play_pos >= e->start && s->play_pos < e->start + e->len;
            int x = 4 + (int)(i & 3U) * 58, yy = y + (int)(i >> 2) * 17;
            gfx_rrect(x, yy, WH(56, 15), RC(4, on ? C_TURQ_LT : C_SURF));
            gfx_str(-(x + 28), yy + 4, v, MAXC(9, on ? C_BG : C_TEXT));
        }
    } else if (ui.song_page == SP_CHAIN) {
        /* n  PATTERN p  repeats; the last row appends. */
        unsigned first = ui.chain_pos > 3U ? ui.chain_pos - 3U : 0U;
        for (unsigned i = first; i <= b->chain_len && y < 164; ++i, y += 15) {
            bool sel = i == ui.chain_pos, end = i >= b->chain_len;
            gfx_rrect(4, y, WH(232, 14), RC(4, sel ? C_RAISE : C_SURF));
            gfx_int(11, y + 4, (int)i + 1, sel ? C_TURQ_LT : C_DIM);
            gfx_str(34, y + 4, end ? "+ ADD" : "PATTERN", C_TEXT);
            if (!end) {
                gfx_int(90, y + 4, b->chain[i].pat + 1, C_PURP_LT);
                gfx_int(160, y + 4, b->chain[i].repeats, C_TURQ_LT);
            }
        }
    }
    for (unsigned k = 0; k < 4; ++k) song_knob(k, 0, &kn[k]);
}

/* ---- Menu 2: VOICE (Synth Voices 1..7) --------------------------------------------- */

static const char voice_titles_pool[] =
    "OVERVIEW\0OP TUNE\0OP MODE\0OP RATES\0OP LEVELS\0OP SCALE\0OP CURVE\0"
    "PITCH RT\0PITCH LV\0ADSR ENV\0DX7 LFO\0LFO / TR\0VOICE FX\0"
    "TONE EDIT\0TONE 2\0TONE 3\0TRK LFO\0VOICE FX";

static void ensure_voice_page(void)
{
    bool is_dx7 = groove_source_type(ui.sel_voice) == GROOVE_DX7;
    if (ui.voice_page == VP_HOME) return;
    if (is_dx7 && ui.voice_page >= VP_TONE_1) ui.voice_page = VP_DX7_TUNE;
    if (!is_dx7 && ui.voice_page < VP_TONE_1) ui.voice_page = VP_TONE_1;
}

static void step_voice_page(int delta)
{
    if (groove_source_type(ui.sel_voice) == GROOVE_DX7) {
        int n = VP_DX7_FX + 1;
        ui.voice_page = (uint8_t)((((int)ui.voice_page + delta) % n + n) % n);
    } else {
        unsigned tp = (groove_tone_count(ui.sel_voice, 0) + 3U) / 4U;
        uint8_t seq[6] = {VP_HOME, VP_TONE_1, 0, 0, 0, 0};
        int n = 2, at = 0;
        if (tp > 1) seq[n++] = VP_TONE_2;
        if (tp > 2) seq[n++] = VP_TONE_3;
        seq[n++] = VP_TONE_LFO;
        seq[n++] = VP_TONE_FX;
        for (int i = 0; i < n; ++i) if (seq[i] == ui.voice_page) at = i;
        ui.voice_page = seq[((at + delta) % n + n) % n];
    }
}

static void format_tone_param(unsigned type, unsigned prm, const fm1_param_t *d, unsigned raw, ui_knob_t *out)
{
    set_str(out->name, sizeof out->name, d->name);
    if (strcmp(d->name, "Pan") == 0) fmt_pan(out->val, raw);
    else if (d->names) set_str(out->val, sizeof out->val, d->names[raw <= d->max ? raw : 0]);
    else set_int(out->val, sizeof out->val, (int)raw - ((type == GROOVE_PSG || type == GROOVE_PLUCK) && prm == 2 ? 24 : 0), false);
    out->ratio = (int16_t)(d->max ? (int)raw * 127 / (int)d->max : 127);
}

static void voice_knob(unsigned k, int delta, ui_knob_t *out)
{
    ensure_voice_page();
    unsigned t = ui.sel_voice, type = groove_source_type(t);
    struct groove_view gv;
    struct groove_fm_controls ctl;
    uint8_t tv[GROOVE_TONE_PARAMS];
    if (out) { out->name[0] = out->val[0] = 0; out->ratio = -1; }

    if (ui.voice_page == VP_HOME) {
        if (k == 0) {
            if (delta) { release_keys(); set_synth_engine(t, delta); }
            if (out) {
                unsigned nt = groove_source_type(t);
                set_kv(out, "Engine", src_name(nt), (int)synth_engine_idx(nt) * 42);
            }
            return;
        }
        if (type == GROOVE_DX7) {
            if (delta) {
                if (k < 3) { groove_fm_edit(t, k == 1 ? 134U : 135U, delta); if (k == 1) apply_dx7_cutoff(t); }
                else groove_control_edit(t, 0, delta, 0);
            }
            if (out && !groove_fm_copy(t, ui.tmp_patch, NULL)) {
                groove_get_view(t, 0, &gv);
                set_kvi(out, k == 1 ? "Alg" : k == 2 ? "Fdbk" : "Volume",
                        k == 1 ? (int)ui.tmp_patch[134] + 1 : k == 2 ? (int)ui.tmp_patch[135] : (int)gv.volume,
                        k == 1 ? 32 : k == 2 ? 7 : 127);
            }
            return;
        }
    }

    if (ui.voice_page == VP_HOME || (ui.voice_page >= VP_TONE_1 && ui.voice_page <= VP_TONE_3)) {
        unsigned p = ui.voice_page == VP_HOME ? k - 1U : (ui.voice_page - VP_TONE_1) * 4U + k;
        const fm1_param_t *d = groove_tone_parameter(t, 0, p);
        if (!d) return;
        if (delta) groove_tone_edit(t, 0, p, delta);
        if (out && !groove_tone_copy(t, 0, tv)) format_tone_param(type, p, d, tv[p], out);
        return;
    }

    if (ui.voice_page == VP_DX7_FX || ui.voice_page == VP_TONE_FX) {
        uint8_t sends[2];
        if (k < 2) {
            if (delta) groove_sends_edit(t, k, delta);
            groove_sends_get(t, sends);
            if (out) set_kv127(out, k == 0 ? "RevSend" : "DlySend", sends[k]);
        } else if (k == 2) {
            if (delta) edit_pan(t, delta);
            if (out) { set_str(out->name, sizeof out->name, "Pan"); fmt_pan(out->val, ui.synth_pan[t]); out->ratio = ui.synth_pan[t]; }
        } else {
            if (delta) edit_synth_cutoff(t, type, delta);
            if (out) {
                if (type == GROOVE_DX7) set_kv127(out, "Cutoff", ui.dx7_cut[t]);
                else if (!groove_tone_copy(t, 0, tv)) set_kv127(out, "Cutoff", tv[type == GROOVE_303 ? 0U : 1U]);
            }
        }
        return;
    }

    if (ui.voice_page == VP_TONE_LFO) {
        static const char lfo_pool[] = "Rate\0Depth\0Target\0Wave\0TRI\0SQR\0UP\0DOWN";
        if (delta) groove_lfo_edit(t, k, delta);
        if (out) {
            groove_lfo_copy(t, tv);
            if (k < 2) set_kv127(out, nth_str(lfo_pool, k), tv[k]);
            else if (k == 2) set_kv(out, "Target", tv[2] ? "PAN" : "VOL", tv[2] ? 127 : 0);
            else set_kv(out, "Wave", nth_str(lfo_pool, 4 + (tv[3] & 3U)), (int)(tv[3] & 3U) * 42);
        }
        return;
    }

    if (groove_fm_copy(t, ui.tmp_patch, &ctl)) return;
    unsigned op_off = (5U - ui.sel_op) * 21U;
    if (ui.voice_page == VP_DX7_ENV) {
        if (delta) { groove_adsr_edit(t, k, delta); if (out) groove_fm_copy(t, ui.tmp_patch, &ctl); }
        if (out) set_kvi(out, nth_str("Attack\0Decay\0Sustain\0Release", k), ctl.envelope[k], 99);
        return;
    }
    if (ui.voice_page == VP_DX7_MODE) {
        if (delta) {
            if (k == 0) ui.sel_op = (uint8_t)clamp_i((int)ui.sel_op + delta, 0, 5);
            else if (k == 1) groove_fm_edit(t, op_off + 17U, delta);
            else if (k == 2 && (delta > 0) != !(ctl.operators & (1U << ui.sel_op))) groove_operator_toggle(t, ui.sel_op);
            else if (k == 3) groove_mono_set(t, delta > 0);
            if (out) groove_fm_copy(t, ui.tmp_patch, &ctl);
        }
        if (out) {
            if (k == 0) set_kvi(out, "Operator", (int)ui.sel_op + 1, 6);
            else if (k == 1) set_kv(out, "OscMode", ui.tmp_patch[op_off + 17U] ? "FIXED" : "RATIO", ui.tmp_patch[op_off + 17U] ? 127 : 0);
            else if (k == 2) { bool m = (ctl.operators & (1U << ui.sel_op)) != 0; set_kv(out, "OpState", m ? "MUTE" : "ON", m ? 0 : 127); }
            else set_kv(out, "PolyMode", ctl.mono ? "MONO" : "POLY", ctl.mono ? 127 : 0);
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
        "BreakPt\0L Depth\0R Depth\0RateScl\0"
        "L Curve\0R Curve\0AmpSens\0VelSens\0"
        "Wave\0Speed\0Delay\0PitchMD\0"
        "AmpMD\0PMSens\0KeySync\0Transp";
    static const uint8_t lbl_row[9] = {0, 252, 253, 1, 2, 254, 255, 3, 4};

    unsigned row = ui.voice_page == VP_DX7_TUNE ? 0U
                 : ui.voice_page <= VP_DX7_PLVL ? (unsigned)(ui.voice_page - VP_DX7_RATE + 1U)
                 : (unsigned)(ui.voice_page - VP_DX7_LFO1 + 7U);
    unsigned prm = dx_prms[row][k];
    if (prm < 126U) prm += op_off;

    if (delta) {
        groove_fm_edit(t, prm, delta);
        if (prm < 126U && (prm % 21U) == 16U) {
            groove_fm_copy(t, ui.tmp_patch, NULL);
            ui.dx7_base[t][ui.sel_op] = ui.tmp_patch[prm];
        } else if (out) groove_fm_copy(t, ui.tmp_patch, NULL);
    }
    if (!out) return;
    if (lbl_row[row] >= 252U) {
        set_str(out->name, sizeof out->name, nth_str("Rate  \0Level  \0PRate  \0PLevl  ", lbl_row[row] - 252U));
        out->name[strlen(out->name) - 1] = (char)('1' + k);
    } else set_str(out->name, sizeof out->name, nth_str(dx_lbl_pool, lbl_row[row] * 4U + k));
    unsigned raw = ui.tmp_patch[prm], op_prm = prm < 126U ? prm % 21U : 99U;
    int maxv = 99;
    if (prm == 142U) { raw %= 6U; maxv = 5; set_str(out->val, sizeof out->val, nth_str("TRI\0SAWDN\0SAWUP\0SQR\0SINE\0S/H", raw)); }
    else if (prm == 141U) { raw = raw != 0; maxv = 1; set_str(out->val, sizeof out->val, raw ? "ON" : "OFF"); }
    else if (prm == 144U) { maxv = 48; set_int(out->val, sizeof out->val, (int)raw - 24, true); }
    else if (op_prm == 20U) { maxv = 14; set_int(out->val, sizeof out->val, (int)raw - 7, true); }
    else if (op_prm == 8U) fmt_note(out->val, raw + 9U);
    else if (op_prm == 11U || op_prm == 12U) { raw &= 3U; maxv = 3; set_str(out->val, sizeof out->val, nth_str("-LIN\0-EXP\0+EXP\0+LIN", raw)); }
    else set_int(out->val, sizeof out->val, (int)raw, false);
    out->ratio = (int16_t)clamp_i((int)raw * 127 / maxv, 0, 127);
}

static void draw_adsr(const uint8_t env[4], bool enabled)
{
    gfx_rrect(6, 113, WH(228, 56), RC(5, C_SURF));
    int x1 = 20 + (env[0] >> 1), x2 = x1 + 6 + (env[1] >> 1);
    int sy = 160 - (env[2] * 3 >> 3), x3 = 220 - (env[3] >> 1);
    if (x3 < x2 + 12) x3 = x2 + 12;
    uint8_t px[5] = {14, (uint8_t)x1, (uint8_t)x2, (uint8_t)x3, 226};
    uint8_t py[5] = {160, 121, (uint8_t)sy, (uint8_t)sy, 160};
    uint8_t fill = enabled ? C_TEAL_DK : C_RAISE, edge = enabled ? C_TURQ_LT : C_DIM;
    for (int i = 0; i < 4; ++i) {
        int dx = px[i + 1] - px[i];
        for (int x = px[i]; x < px[i + 1]; ++x) {
            int y = py[i] + ((int)py[i + 1] - (int)py[i]) * (x - px[i]) / dx;
            gfx_rrect(x, y + 1, WH(1, 160 - y), fill);
            gfx_rrect(x, y - 1, WH(1, 2), edge);
        }
    }
    gfx_rrect(180, 117, WH(48, 12), RC(4, fill));
    gfx_str(-204, 120, enabled ? "ENV ON" : "ENV OFF", edge);
}

static void draw_voice(ui_knob_t kn[4])
{
    ensure_voice_page();
    unsigned t = ui.sel_voice;
    struct groove_view gv;
    groove_get_view(t, 0, &gv);
    bool is_dx7 = gv.type == GROOVE_DX7;

    if (is_dx7) draw_tabs(voice_titles_pool, VP_DX7_FX + 1, ui.voice_page);
    else draw_tabs("OVER\0TONE 1\0TONE 2\0LFO\0FX", 5,
                   ui.voice_page == VP_HOME ? 0U : ui.voice_page <= VP_TONE_3 ? (ui.voice_page == VP_TONE_1 ? 1U : 2U)
                   : ui.voice_page == VP_TONE_LFO ? 3U : 4U);

    uint32_t aud_mask = 0;
    for (unsigned i = 0; i < SYNTH_COUNT; ++i) if (synth_audible(i)) aud_mask |= 1U << i;
    draw_pills(43, SYNTH_COUNT, t, aud_mask);

    gfx_rrect(136, 43, WH(34, 14), RC(5, C_PURP));
    gfx_str(-153, 47, src_name(gv.type), C_TEXT);
    if (groove_arp_enabled(t)) {
        gfx_rrect(175, 43, WH(30, 14), RC(5, C_TURQ_LT));
        gfx_str(-190, 47, "ARP", C_BG);
    }

    gfx_rrect(6, 62, WH(228, 22), RC(5, C_SURF));
    bool mono = gv.mono != 0;
    struct groove_fm_controls ctl;
    bool have_fm = is_dx7 && !groove_fm_copy(t, ui.tmp_patch, &ctl);
    char nm[11];
    gfx_str(13, 66, synth_patch_name(t, &gv, nm), S2(C_TEXT));
    if (have_fm) {
        mono = ctl.mono != 0;
        gfx_rrect(194, 66, WH(35, 14), RC(4, C_PURP_DK));
        gfx_str(200, 70, "A", C_TURQ_LT);
        gfx_int(207, 70, (int)ui.tmp_patch[134] + 1, C_TURQ_LT);
    }
    gfx_rrect(154, 66, WH(36, 14), RC(4, C_RAISE));
    gfx_str(-172, 70, mono ? "MONO" : "POLY", C_MID);

    if (have_fm) {
        uint8_t cars = dx7_carriers[ui.tmp_patch[134] & 31U];
        for (unsigned i = 0; i < 6; ++i) {
            int x = 6 + (int)i * 38;
            bool sel = i == ui.sel_op, muted = (ctl.operators & (1U << i)) != 0, car = ((cars >> i) & 1U) != 0;
            uint8_t col = muted ? C_SURF : car ? (sel ? C_TURQ_LT : C_TEAL_DK) : (sel ? C_PURP_LT : C_PURP_DK);
            gfx_rrect(x, 89, WH(34, 18), RC(5, col));
            char lbl[3] = {muted ? '-' : (car ? 'C' : 'M'), (char)('1' + i), 0};
            gfx_str(-(x + 17), 95, lbl, sel && !muted ? C_BG : muted ? C_DIM : C_TEXT);
        }
    }

    for (unsigned k = 0; k < 4; ++k) voice_knob(k, 0, &kn[k]);

    if (have_fm && ui.voice_page == VP_DX7_ENV) draw_adsr(ctl.envelope, ctl.enabled != 0);
    else draw_gauges(kn, have_fm ? 113 : 90, have_fm ? 30 : 40, 2);
}

/* ---- Menu 3: DRUM (Dedicated Track 8 808 Drum Machine & Sequencer) ----------------- */

static unsigned drum_step_first(const struct groove_view *dv)
{
    unsigned len = dv->sequence_length ? dv->sequence_length : 16U;
    return ((ui.drum_follow && dv->playing ? dv->play_step : ui.drum_cursor) % len) & ~15U;
}

static void toggle_drum_step(unsigned step)
{
    if (ui.sel_drum >= GROOVE_DRUMS) ui.sel_drum = 0;
    struct groove_view dv;
    groove_get_view(DRUM_TRACK, step, &dv);
    unsigned on = (dv.step.drums >> ui.sel_drum) & 1U;
    groove_sequence_edit(DRUM_TRACK, step, groove_drum_note(ui.sel_drum), on ? 0U : 100U);
    ui.drum_cursor = (uint8_t)step;
    ui.drum_follow = 0;
}

static void clear_selected_drum(uint32_t now)
{
    static struct groove_step cells[GROOVE_STEPS];
    groove_sequence_read(DRUM_TRACK, 0, cells, GROOVE_STEPS);
    unsigned had = 0;
    uint16_t bit = (uint16_t)(1U << (ui.sel_drum < GROOVE_DRUMS ? ui.sel_drum : 0U));
    for (unsigned i = 0; i < GROOVE_STEPS; ++i)
        if (cells[i].drums & bit) {
            had = 1;
            cells[i].drums &= (uint16_t)~bit;
            if (!cells[i].drums) cells[i].velocity = 0;
        }
    if (had && ui.sel_drum < GROOVE_DRUMS) {
        groove_sequence_replace(DRUM_TRACK, 0, cells, GROOVE_STEPS);
        say("DRUM LANE CLEARED", now);
    } else {
        (void)groove_edit_clear(DRUM_TRACK, 0, 2);
        say("ALL DRUMS CLEARED", now);
    }
}

static void drum_knob(unsigned k, int delta, ui_knob_t *out)
{
    unsigned d = ui.sel_drum <= GROOVE_DRUMS ? ui.sel_drum : 0U;
    uint8_t tv[GROOVE_TONE_PARAMS];
    if (out) { out->name[0] = out->val[0] = 0; out->ratio = -1; }

    if (ui.drum_view == DP_SOUND) {
        unsigned pages = (groove_tone_count(DRUM_TRACK, d) + 3U) / 4U;
        if (!pages) pages = 1;
        if (ui.drum_snd_page >= pages) ui.drum_snd_page = 0;
        unsigned prm = ui.drum_snd_page * 4U + k;
        const fm1_param_t *pd = groove_tone_parameter(DRUM_TRACK, d, prm);
        if (!pd) return;
        if (delta) {
            if (d < GROOVE_DRUMS && prm == 0) edit_drum_level(d, delta, (int)pd->max);
            else groove_tone_edit(DRUM_TRACK, d, prm, delta);
        }
        if (out && !groove_tone_copy(DRUM_TRACK, d, tv))
            format_tone_param(GROOVE_808, prm, pd, (d < GROOVE_DRUMS && prm == 0) ? ui.drum_level[d] : tv[prm], out);
        return;
    }

    if (ui.drum_view == DP_FX) {
        uint8_t sends[2];
        if (k < 2) {
            unsigned sp = d < GROOVE_DRUMS ? find_drum_param(d, k == 1 ? "Dly" : "Rev") : 0xFFU;
            if (sp != 0xFFU && delta) groove_tone_edit(DRUM_TRACK, d, sp, delta);
            if (out) set_kv127(out, k == 0 ? "DrumRev" : "DrumDly",
                               sp != 0xFFU && !groove_tone_copy(DRUM_TRACK, d, tv) ? (int)tv[sp] : -1);
        } else {
            if (delta) groove_sends_edit(DRUM_TRACK, k - 2, delta);
            groove_sends_get(DRUM_TRACK, sends);
            if (out) set_kv127(out, k == 2 ? "KitRev" : "KitDly", sends[k - 2]);
        }
        return;
    }

    unsigned spg = ui.drum_seq_page % 3U, dp = d < GROOVE_DRUMS ? d : 0U;
    if (spg == 0) {
        if (k == 0) {
            if (delta) edit_drum_level(dp, delta, 127);
            if (out) set_kv127(out, "Level", ui.drum_level[dp]);
        } else if (k == 1) {
            unsigned tp = dp <= 1 ? 3U : dp >= 8 ? 2U : 1U;
            if (delta) groove_tone_edit(DRUM_TRACK, dp, tp, delta);
            if (out && !groove_tone_copy(DRUM_TRACK, dp, tv)) set_kv127(out, "Tune", tv[tp]);
        } else if (k == 2) {
            if (delta) {
                int len = clamp_i((int)(groove_sequence_length(DRUM_TRACK) / 16U) + (delta > 0 ? 1 : -1), 1, 4) * 16;
                groove_sequence_length_set(DRUM_TRACK, (unsigned)len);
            }
            if (out) set_kvi(out, "Length", (int)groove_sequence_length(DRUM_TRACK), 64);
        } else {
            struct groove_view dv;
            if (delta) groove_tempo_edit(delta);
            groove_get_view(DRUM_TRACK, 0, &dv);
            if (out) set_kvi(out, "Tempo", dv.tempo, 240);
        }
    } else if (spg == 1) {
        if (k == 0) {
            if (delta) (void)groove_step_setting_edit(DRUM_TRACK, ui.drum_cursor, 0, delta);
            if (out) set_kv127(out, "StepVel", (int)groove_step_setting(DRUM_TRACK, ui.drum_cursor, 0));
        } else if (k == 1) {
            if (delta) (void)groove_step_setting_edit(DRUM_TRACK, ui.drum_cursor, 2, delta);
            if (out) {
                unsigned p = groove_step_setting(DRUM_TRACK, ui.drum_cursor, 2);
                set_kvi(out, "Prob", p ? (int)((p * 100U + 4U) / 8U) : 100, 100);
            }
        } else if (k == 2) {
            if (delta) groove_sequence_setting_edit(0, delta);
            if (out) set_kvi(out, "Swing", (int)groove_sequence_setting(0), 75);
        } else {
            if (delta) groove_sequence_setting_edit(1, delta);
            unsigned cl = groove_sequence_setting(1) % 3U;
            if (out) set_kv(out, "Click", nth_str("OFF\0REC\0ON", cl), (int)cl * 63);
        }
    } else if (k < 3) {
        const fm1_param_t *kd = groove_tone_parameter(DRUM_TRACK, GROOVE_DRUMS, k);
        if (delta) groove_tone_edit(DRUM_TRACK, GROOVE_DRUMS, k, delta);
        if (out && kd && !groove_tone_copy(DRUM_TRACK, GROOVE_DRUMS, tv))
            format_tone_param(GROOVE_808, k, kd, tv[k], out);
    } else if (out) {
        set_kv(out, "", "--", -1); /* was the conductor track (retired: the Song engine, plan/05) */
    }
}

static void draw_drum(ui_knob_t kn[4])
{
    draw_tabs("SEQ\0SOUND\0FX", 3, ui.drum_view);

    struct groove_view dv;
    groove_get_view(DRUM_TRACK, ui.drum_cursor, &dv);
    unsigned len = dv.sequence_length ? dv.sequence_length : 16U;
    if (ui.drum_cursor >= len) ui.drum_cursor = 0;
    unsigned first = drum_step_first(&dv);
    unsigned d = ui.sel_drum <= GROOVE_DRUMS ? ui.sel_drum : 0U;

    gfx_rrect(6, 43, WH(40, 14), RC(5, ui.drum_seq_mode ? C_PURP : C_TURQ_LT));
    gfx_str(-26, 47, ui.drum_seq_mode ? "STEPS" : "PADS", ui.drum_seq_mode ? C_TEXT : C_BG);
    gfx_str(52, 47, groove_pad_name(DRUM_TRACK, d), C_TURQ_LT);

    char rb[16];
    strbuf_t sb = sb_init(rb, sizeof rb);
    sb_int(&sb, (int)first + 1, false); sb_char(&sb, '-'); sb_int(&sb, (int)first + 16, false);
    sb_char(&sb, '/'); sb_int(&sb, (int)len, false);
    gfx_str(146, 47, rb, C_DIM);
    gfx_str(204, 47, "S", C_DIM);
    gfx_int(211, 47, (int)ui.drum_cursor + 1, C_TEXT);

    for (unsigned k = 0; k < 4; ++k) drum_knob(k, 0, &kn[k]);

    if (ui.drum_view == DP_SEQ) {
        uint64_t lane = d < GROOVE_DRUMS ? groove_drum_steps(DRUM_TRACK, d) : dv.active_steps;
        for (unsigned i = 0; i < 16; ++i) {
            unsigned step = first + i, col = i & 7U, row = i >> 3;
            int x = 8 + (int)col * 28 + (col >= 4 ? 6 : 0), y = 64 + (int)row * 38;
            bool on = ((lane >> step) & 1U) != 0, head = dv.playing && dv.play_step == step, cur = step == ui.drum_cursor;
            uint8_t fill = head ? C_MAGE : on ? ((i & 3U) == 0 ? C_TURQ_LT : C_TURQ) : ((i & 3U) == 0 ? C_RAISE : C_SURF);
            gfx_rrect(x, y, WH(24, 28), RC(5, fill));
            gfx_int(-(x + 12), y + 11, (int)step + 1, head || on ? C_BG : C_DIM);
            if (cur) gfx_rrect(x + 4, y + 30, WH(16, 2), RC(1, C_TURQ_LT));
        }
        for (unsigned i = 0; i < GROOVE_DRUMS; ++i) {
            int x = 5 + (int)i * 21;
            bool sel = i == d, aud = drum_audible(i), has = groove_drum_steps(DRUM_TRACK, i) != 0;
            uint8_t fill = sel ? C_TURQ_LT : !aud ? C_SURF : has ? C_PURP : C_RAISE;
            gfx_rrect(x, 146, WH(19, 20), RC(4, fill));
            char lbl[2] = {groove_pad_label(DRUM_TRACK, i)[0], 0};
            gfx_str(-(x + 9), 153, lbl, sel ? C_BG : !aud ? C_DIM : C_TEXT);
        }
    } else draw_gauges(kn, 66, 26, 1);
}

/* ---- Menu 4: MIX (18 Voices: Synth 1..7 + Drum 1..11 + Master FX) ------------------ */

static void mix_toggle_channel(unsigned ch, bool solo)
{
    if (ch < SYNTH_COUNT) {
        uint8_t bit = (uint8_t)(1U << ch);
        if (solo) { ui.synth_solo ^= bit; if (ui.synth_solo & bit) ui.synth_mute &= (uint8_t)~bit; }
        else { ui.synth_mute ^= bit; if (ui.synth_mute & bit) ui.synth_solo &= (uint8_t)~bit; }
    } else if (ch < MIX_CHANNELS) {
        uint16_t bit = (uint16_t)(1U << (ch - SYNTH_COUNT));
        if (solo) { ui.drum_solo ^= bit; if (ui.drum_solo & bit) ui.drum_mute &= (uint16_t)~bit; }
        else { ui.drum_mute ^= bit; if (ui.drum_mute & bit) ui.drum_solo &= (uint16_t)~bit; }
    }
    apply_mix();
}

static void mix_clear_or_restore(uint32_t now)
{
    if (ui.synth_mute || ui.synth_solo || ui.drum_mute || ui.drum_solo) {
        ui.mem_synth_mute = ui.synth_mute; ui.mem_synth_solo = ui.synth_solo;
        ui.mem_drum_mute = ui.drum_mute; ui.mem_drum_solo = ui.drum_solo;
        ui.synth_mute = ui.synth_solo = 0;
        ui.drum_mute = ui.drum_solo = 0;
        say("UNMUTED / UNSOLOED", now);
    } else {
        ui.synth_mute = ui.mem_synth_mute; ui.synth_solo = ui.mem_synth_solo;
        ui.drum_mute = ui.mem_drum_mute; ui.drum_solo = ui.mem_drum_solo;
        say("MIX RESTORED", now);
    }
    apply_mix();
}

typedef struct {
    char lb[8];
    uint8_t g, p, flags; /* bit 0=muted, 1=soloed, 2=audible */
    int8_t cut, rev, dly;
} mix_ch_t;

static void mix_channel_info(unsigned ch, mix_ch_t *o)
{
    uint8_t tv[GROOVE_TONE_PARAMS];
    o->p = 64;
    o->cut = o->rev = o->dly = -1;
    if (ch < SYNTH_COUNT) {
        struct groove_view gv;
        groove_get_view(ch, 0, &gv);
        o->lb[0] = 'V'; o->lb[1] = (char)('1' + ch); o->lb[2] = 0;
        o->flags = (uint8_t)((((ui.synth_mute >> ch) & 1U)) | ((((ui.synth_solo >> ch) & 1U)) << 1) | ((unsigned)synth_audible(ch) << 2));
        o->g = (uint8_t)gv.volume;
        o->p = ui.synth_pan[ch];
        if (gv.type == GROOVE_DX7) o->cut = (int8_t)ui.dx7_cut[ch];
        else if (!groove_tone_copy(ch, 0, tv)) o->cut = (int8_t)tv[gv.type == GROOVE_303 ? 0U : 1U];
        uint8_t sends[2]; groove_sends_get(ch, sends);
        o->rev = (int8_t)sends[0]; o->dly = (int8_t)sends[1];
    } else {
        unsigned d = ch - SYNTH_COUNT;
        set_str(o->lb, sizeof o->lb, groove_pad_label(DRUM_TRACK, d));
        o->flags = (uint8_t)((((ui.drum_mute >> d) & 1U)) | ((((ui.drum_solo >> d) & 1U)) << 1) | ((unsigned)drum_audible(d) << 2));
        o->g = ui.drum_level[d];
        if (!groove_tone_copy(DRUM_TRACK, d, tv)) {
            unsigned pp = find_drum_param(d, "Pan"), rp = find_drum_param(d, "Rev"), dp = find_drum_param(d, "Dly");
            if (pp != 0xFFU) o->p = tv[pp];
            if (d <= 1) o->cut = (int8_t)tv[1];
            if (rp != 0xFFU) o->rev = (int8_t)tv[rp];
            if (dp != 0xFFU) o->dly = (int8_t)tv[dp];
        }
    }
}

static void mix_knob_edit(unsigned k, int delta)
{
    if (ui.mix_fx) {
        if ((ui.mix_fx_page & 1U) == 0) groove_effects_edit(k, delta);
        else if (k == 0) groove_effects_edit(4, delta);
        else if (k == 1 || k == 2) {
            if (ui.mix_ch < SYNTH_COUNT) groove_sends_edit(ui.mix_ch, k - 1, delta);
            else edit_drum_named(ui.mix_ch - SYNTH_COUNT, k == 2 ? "Dly" : "Rev", delta);
        } else groove_tempo_edit(delta);
        return;
    }

    if (ui.mix_ch < SYNTH_COUNT) {
        unsigned t = ui.mix_ch;
        if (k == 0) groove_control_edit(t, 0, delta, 0);
        else if (k == 1) edit_pan(t, delta);
        else if (k == 2) edit_synth_cutoff(t, groove_source_type(t), delta);
        else groove_sends_edit(t, ui.mix_send_dly & 1U, delta);
    } else {
        unsigned d = ui.mix_ch - SYNTH_COUNT;
        if (k == 0) edit_drum_level(d, delta, 127);
        else if (k == 1) edit_drum_named(d, "Pan", delta);
        else if (k == 2 && d <= 1) groove_tone_edit(DRUM_TRACK, d, 1, delta);
        else if (k == 3) edit_drum_named(d, ui.mix_send_dly ? "Dly" : "Rev", delta);
    }
}

static void draw_mix(ui_knob_t kn[4])
{
    unsigned bank = ui.mix_ch < SYNTH_COUNT ? 0U : ui.mix_ch < SYNTH_COUNT + 8U ? 1U : 2U;
    draw_tabs("SYNTH\0DRM 1\0DRM 2\0FX", 4, ui.mix_fx ? 3U : bank);

    mix_ch_t mc;
    mix_channel_info(ui.mix_ch, &mc);

    if (ui.mix_fx) {
        uint8_t fx[4]; groove_effects_get(fx);
        gfx_str(8, 45, (ui.mix_fx_page & 1U) ? "FX 2/2 SYNC+SEND" : "FX 1/2 MASTER", C_TURQ_LT);
        if ((ui.mix_fx_page & 1U) == 0) {
            set_kv127(&kn[0], "RevTime", fx[0]);
            set_str(kn[1].name, sizeof kn[1].name, "DlyTime");
            if (groove_delay_synced(fx[1])) {
                unsigned di = (fx[1] - GROOVE_DELAY_SYNC) % 9U;
                set_str(kn[1].val, sizeof kn[1].val, nth_str("1/32T\0" "1/32\0" "1/16T\0" "1/16\0" "1/8T\0" "1/16D\0" "1/8\0" "1/8D\0" "1/4", di));
                kn[1].ratio = (int16_t)(di * 15);
            } else {
                int ms = fx[1] > GROOVE_DELAY_LAST ? (fx[1] <= 201 ? 360 + ((int)fx[1] - 137) * 10 : 1020 + ((int)fx[1] - 202) * 20) : fx[1];
                set_kvi(&kn[1], "DlyTime", ms, 2400);
            }
            set_kv127(&kn[2], "Feedbk", fx[2]);
            set_kv127(&kn[3], "Return", fx[3]);
        } else {
            gfx_str(158, 45, mc.lb, C_PURP_LT);
            bool sync = groove_delay_synced(fx[1]) != 0;
            set_kv(&kn[0], "DlySync", sync ? "ON" : "OFF", sync ? 127 : 0);
            set_kv127(&kn[1], "RevSend", mc.rev);
            set_kv127(&kn[2], "DlySend", mc.dly);
            struct groove_view tv; groove_get_view(0, 0, &tv);
            set_kvi(&kn[3], "Tempo", tv.tempo, 240);
        }
        draw_gauges(kn, 62, 27, 1);
        return;
    }

    unsigned start = bank == 0 ? 0U : bank == 1 ? SYNTH_COUNT : SYNTH_COUNT + 8U;
    unsigned count = bank == 0 ? SYNTH_COUNT : bank == 1 ? 8U : 3U;

    gfx_str(6, 44, nth_str("SYNTH 1-7\0DRUMS 1-8\0DRUMS 9-11", bank), C_TURQ_LT);
    gfx_str(140, 44, mc.lb, C_TEXT);
    if (ui.mix_ch < SYNTH_COUNT) gfx_str(162, 44, src_name(groove_source_type(ui.mix_ch)), C_PURP_LT);

    int sw = 232 / (int)count;
    for (unsigned i = 0; i < count; ++i) {
        unsigned ch = start + i;
        int x = 4 + (int)i * sw, cw = sw - 3, cx = x + cw / 2;
        mix_ch_t rc;
        mix_channel_info(ch, &rc);
        bool sel = ch == ui.mix_ch, aud = (rc.flags & 4U) != 0;
        gfx_rrect(x, 56, WH(cw, 113), RC(5, sel ? C_RAISE : C_SURF));
        if (sel) gfx_rrect(x + 3, 56, WH(cw - 6, 2), RC(1, C_TURQ_LT));
        gfx_str(-cx, 60, rc.lb, MAXC(3, sel ? C_TURQ_LT : aud ? C_TEXT : C_DIM));
        if (rc.flags & 3U) gfx_rrect(cx - 2, 69, WH(5, 5), RC(2, (rc.flags & 2U) ? C_TURQ_LT : C_MAGE));
        gfx_bar(cx - 6, 76, WH(12, 64), BF(rc.g, 1U | (aud ? 0U : 2U) | (sel ? 4U : 0U)));
        gfx_int(-cx, 144, rc.g, aud ? C_MID : C_DIM);
        int pw = cw - 8, px0 = cx - pw / 2;
        gfx_rrect(px0, 158, WH(pw, 3), RC(1, C_BG));
        gfx_rrect(px0 + (int)rc.p * (pw - 4) / 127, 156, WH(5, 7), RC(2, aud ? (sel ? C_TURQ_LT : C_PURP_LT) : C_DIM));
    }

    set_kv127(&kn[0], "Gain", mc.g);
    set_str(kn[1].name, sizeof kn[1].name, "Pan"); fmt_pan(kn[1].val, mc.p); kn[1].ratio = mc.p;
    set_kv127(&kn[2], "Cutoff", mc.cut);
    set_kv127(&kn[3], ui.mix_send_dly ? "DlySend" : "RevSend", ui.mix_send_dly ? mc.dly : mc.rev);
}

/* ---- Modals: PROJECT & BLUETOOTH --------------------------------------------------- */

static void draw_project(ui_knob_t kn[4])
{
    bool sv = ui.project_save && ui.project_slot > 0;
    draw_tabs("LOAD\0SAVE", 2, sv ? 1U : 0U);
    for (unsigned i = 0; i < 8; ++i) {
        int s = (int)ui.project_slot - 3 + (int)i;
        if (s < 0 || s > GROOVE_PROJECT_SLOTS) continue;
        int y = 44 + (int)i * 16;
        char name[13] = "MIDI RANGER";
        if (s > 0 && groove_project_info((unsigned)s - 1U, name)) memcpy(name, "(empty)", 8);
        bool sel = (unsigned)s == ui.project_slot;
        gfx_rrect(6, y, WH(228, 14), RC(4, sel ? C_PURP_LT : C_SURF));
        uint8_t fg = sel ? C_BG : C_TEXT;
        if (s) gfx_int(14, y + 4, s, fg);
        else gfx_str(14, y + 4, "F", sel ? C_BG : C_TURQ_LT);
        gfx_str(36, y + 4, name, fg);
    }
    set_kv(&kn[0], "Mode", sv ? "SAVE" : "LOAD", sv ? 127 : 0);
    set_kvi(&kn[1], "Slot", ui.project_slot, GROOVE_PROJECT_SLOTS);
}

static void draw_ble(ui_knob_t kn[4])
{
    draw_tabs("BLUETOOTH\0RADIO\0CLOCK", 3, 0);
    struct fm1_ble_status st;
    struct fm1_bluetooth_status bt;
    fm1_ble_get_status(&st);
    fm1_bluetooth_get_status(&bt);
    bool rad = (groove_settings_radio_flags() & GROOVE_RADIO_ON) != 0;
    bool cen = st.role == FM1_BLE_CENTRAL, mclk = groove_clock_mode() != 0;
    static const char ble_lbl[] = "AUDIO\0RADIO\0ROLE\0CLOCK";
    for (unsigned i = 0; i < 4; ++i) {
        int y = 45 + (int)i * 18;
        const char *val = i == 0 ? (bt.audio_playing ? "PLAYING" : bt.audio_connected ? "CONNECTED" : bt.ready ? "READY" : "OFF")
                        : i == 1 ? (rad ? "ON" : "OFF")
                        : i == 2 ? (cen ? "CENTRAL" : "PERIPHERAL")
                        : (mclk ? "MIDI" : "INTERNAL");
        gfx_rrect(6, y, WH(228, 15), RC(4, C_SURF));
        gfx_str(14, y + 4, nth_str(ble_lbl, i), C_MID);
        gfx_str(86, y + 4, val, C_TURQ_LT);
    }
    for (unsigned i = 0; i < st.count && i < 3; ++i) {
        struct fm1_ble_device d;
        if (fm1_ble_get_device(i, &d)) continue;
        d.name[19] = 0;
        int y = 120 + (int)i * 16;
        bool sel = i == ui.ble_device;
        gfx_rrect(6, y, WH(228, 14), RC(4, sel ? C_PURP_LT : C_SURF));
        gfx_str(14, y + 4, d.name, sel ? C_BG : C_TEXT);
    }
    set_kv(&kn[0], "Radio", rad ? "ON" : "OFF", rad ? 127 : 0);
    set_kv(&kn[1], "Role", cen ? "HOST" : "DEV", cen ? 127 : 0);
    set_kv(&kn[2], "Clock", mclk ? "MIDI" : "INT", mclk ? 127 : 0);
    set_kvi(&kn[3], "Device", (int)ui.ble_device + 1, FM1_BLE_MAX_DEVICES);
}

/* ---- Top header + LED backlight driver --------------------------------------------- */

static void update_leds(const struct groove_view *dv, uint32_t held_buttons, uint32_t now)
{
    uint64_t want = 0;
    bool blink = ((now / 250U) & 1U) != 0;

    if (dv->playing) want |= 1ULL << PLAY;
    if (ui.recording || (ui.mr->song.rec_state == MR_SONG_REC_RECORDING || (ui.mr->song.rec_state && blink)))
        want |= 1ULL << REC; /* a song take: blinks while cued */
    if (ui.modal != MODAL_NONE) want |= 1ULL << SAVE;
    if (ui.edit_solo || (ui.menu == M_MIX && (ui.synth_solo | ui.drum_solo))) want |= 1ULL << GLO;

    if (ui.menu == M_DRUM && ui.drum_seq_mode && ui.modal == MODAL_NONE) {
        unsigned len = dv->sequence_length ? dv->sequence_length : 16U, first = drum_step_first(dv);
        if (first > 0) want |= 1ULL << OCT_DOWN;
        if (first + 16U < len) want |= 1ULL << OCT_UP;
    } else if (ui.mr->app.cfg.chord.latch) {
        want |= (1ULL << OCT_DOWN) | (1ULL << OCT_UP);
    } else {
        if (ui.octave < 0) want |= 1ULL << OCT_DOWN;
        if (ui.octave > 0) want |= 1ULL << OCT_UP;
    }

    if (ui.modal == MODAL_NONE) {
        if (ui.menu == M_RANGER) {
            static const uint8_t mr_led[RP_COUNT] = {
                HOME, SCL, EDIT, EDIT, ENV, ENV, ENV, LFO, LFO, EDIT, EDIT, EDIT, FX, EDIT, EDIT
            };
            if (!ui.mr->bypass) want |= 1ULL << ARP;
            want |= 1ULL << mr_led[ui.mr_page];
        } else if (ui.menu == M_VOICE) {
            if (groove_arp_enabled(ui.sel_voice)) want |= 1ULL << ARP;
            want |= 1ULL << (ui.voice_page == VP_HOME ? HOME : ui.voice_page == VP_DX7_ENV ? ENV
                           : (ui.voice_page == VP_DX7_LFO1 || ui.voice_page == VP_DX7_LFO2 || ui.voice_page == VP_TONE_LFO) ? LFO
                           : (ui.voice_page == VP_DX7_SCL || ui.voice_page == VP_DX7_CRV) ? SCL
                           : (ui.voice_page == VP_DX7_FX || ui.voice_page == VP_TONE_FX) ? FX : EDIT);
        } else if (ui.menu == M_SONG) {
            want |= 1ULL << SEQ;
        } else if (ui.menu == M_DRUM) {
            if (ui.drum_seq_mode) want |= 1ULL << SEQ;
            want |= 1ULL << (ui.drum_view == DP_SEQ ? HOME : ui.drum_view == DP_SOUND ? EDIT : FX);
        } else {
            want |= 1ULL << (ui.mix_fx ? FX : HOME);
        }
    }

    uint32_t kbits = 0;
    if (ui.modal == MODAL_NONE && ui.menu == M_MIX && !ui.mix_fx) {
        unsigned sh = ui.mix_ch < SYNTH_COUNT + 8U ? 0U : 8U;
        uint8_t mm = ui.mix_ch < SYNTH_COUNT ? (uint8_t)(ui.synth_mute | (ui.drum_mute == 0x7FFU ? 0x80U : 0U))
                   : (uint8_t)(ui.drum_mute >> sh);
        uint8_t sm = ui.mix_ch < SYNTH_COUNT ? (uint8_t)(ui.synth_solo | (ui.drum_solo == 0x7FFU ? 0x80U : 0U))
                   : (uint8_t)(ui.drum_solo >> sh);
        for (unsigned i = 0; i < 8; ++i) {
            if ((mm >> i) & 1U) kbits |= 1U << white_keys[i];
            if ((sm >> i) & 1U) kbits |= 1U << white_keys[i + 8];
        }
    } else if (ui.modal == MODAL_NONE && ui.menu == M_SONG) {
        /* Patterns 1..8: lit = has chords, the playing one blinks. */
        const mr_song_t *sg = SONG;
        for (unsigned i = 0; i < MR_SONG_MAX_PATTERNS; ++i) {
            bool on = sg->bank.pats[i].event_count != 0;
            if (sg->playing_active && sg->active_pat == i && blink) on = !on;
            if (on) kbits |= 1U << white_keys[i];
        }
    } else if (ui.modal == MODAL_NONE && ui.menu == M_DRUM && ui.drum_seq_mode && !ui.recording) {
        unsigned first = drum_step_first(dv);
        uint64_t lane = ui.sel_drum < GROOVE_DRUMS ? groove_drum_steps(DRUM_TRACK, ui.sel_drum) : dv->active_steps;
        for (unsigned i = 0; i < 16; ++i)
            if ((lane >> (first + i)) & 1U) kbits |= 1U << white_keys[i];
        if (dv->playing && (dv->play_step & ~15U) == first)
            kbits ^= 1U << white_keys[dv->play_step & 15U];
    } else {
        if (ui.modal == MODAL_NONE && ui.menu == M_DRUM && ui.sel_drum < GROOVE_DRUMS) kbits |= 1U << ui.sel_drum;
        for (unsigned k = 0; k < 27; ++k) if (ui.key_note[k] != 0xFFU) kbits |= 1U << k;
        if (ui.modal == MODAL_NONE && ui.menu == M_VOICE && (held_buttons & BTN(EDIT)) &&
            groove_source_type(ui.sel_voice) == GROOVE_DX7) {
            struct groove_fm_controls ctl;
            if (!groove_fm_copy(ui.sel_voice, ui.tmp_patch, &ctl)) {
                for (unsigned i = 0; i < 10; ++i) kbits &= ~(1U << edit_keys[i]);
                for (unsigned i = 0; i < 6; ++i)
                    if (!(ctl.operators & (1U << i))) kbits |= 1U << edit_keys[i];
                if (ui.sel_op < 6) {
                    if (blink) kbits &= ~(1U << edit_keys[ui.sel_op]);
                    else kbits |= 1U << edit_keys[ui.sel_op];
                }
                kbits |= 1U << edit_keys[ctl.mono ? 8 : 9];
            }
        }
    }

    want |= (uint64_t)kbits << 14;
    uint64_t diff = want ^ ui.leds_shown;
    for (unsigned l = 0; l < 41; ++l)
        if ((diff >> l) & 1U) fm1_led_set(l, (int)((want >> l) & 1U));
    ui.leds_shown = want;
}

static void draw(uint32_t held_buttons, uint32_t now)
{
    memset(fb, C_BG, sizeof fb);
#ifdef FM1_HOST_TEST
    memset(host_rows, ' ', sizeof host_rows);
    for (unsigned r = 0; r < BANDS; ++r) host_rows[r][40] = 0;
#endif
    struct groove_view dv;
    groove_get_view(DRUM_TRACK, ui.drum_cursor, &dv);

    /* JIANT-style Top Status Bar (y = 0..21) */
    gfx_rrect(4, 3, WH(15, 15), RC(7, C_TURQ_LT));
    char badge[2] = {ui.menu == M_DRUM ? 'D' : ui.menu == M_MIX ? 'M' : ui.menu == M_SONG ? 'S'
                   : (ui.menu == M_RANGER && is_ranger_global()) ? 'G'
                   : (char)('1' + (ui.menu == M_VOICE ? ui.sel_voice : ui.mr->edit_part % 9U)), 0};
    gfx_str(-11, 7, badge, C_BG);

    if (dv.playing) {
        for (int r = 0; r < 9; ++r)
            gfx_rrect(23, 6 + r, WH((r < 4 ? r : 8 - r) * 2 + 1, 1), C_PURP_LT);
    } else gfx_rrect(23, 7, WH(7, 7), RC(1, C_DIM));

    gfx_int(33, 4, dv.tempo, S2(C_PURP_LT));

    char title[20];
    strbuf_t tb = sb_init(title, sizeof title);
    const char *t1 = ui.modal == MODAL_PROJECT ? "PROJECT" : ui.modal == MODAL_BLE ? "BLUETOOTH"
                   : ui.menu == M_RANGER ? "MR:" : ui.menu == M_SONG ? "SONG:" : ui.menu == M_VOICE ? "VC:"
                   : ui.menu == M_DRUM ? nth_str("DR:SEQ\0DR:SOUND\0DR:FX", ui.drum_view)
                   : ui.mix_fx ? "MIX:FX" : "MIX";
    sb_str(&tb, t1);
    if (ui.modal == MODAL_NONE && ui.menu <= M_VOICE)
        sb_str(&tb, ui.menu == M_RANGER ? nth_str(ranger_titles, ui.mr_page)
                  : ui.menu == M_SONG ? nth_str(song_pages, ui.song_page)
                  : nth_str(voice_titles_pool, ui.voice_page));

    const char *pill = (ui.edit_solo || (ui.menu == M_MIX && (ui.synth_solo | ui.drum_solo))) ? "SOLO"
                     : ui.mr->bypass ? "BYP" : ui.mr->song.plock_armed ? "PLK"
                     : ui.mr->app.cfg.chord.latch ? "HOLD" : NULL;

#ifdef FM1_HOST_TEST
    for (size_t i = 0; title[i] && i < 15; ++i) host_rows[0][i] = title[i];
    if (pill) for (size_t i = 0; pill[i] && 15 + i < 20; ++i) host_rows[0][15 + i] = pill[i];
    if (ui.notice && (int32_t)(ui.notice_until - now) > 0)
        for (size_t i = 0; ui.notice[i] && 21 + i < 40; ++i) host_rows[0][21 + i] = ui.notice[i];
#endif

    if (ui.notice && (int32_t)(ui.notice_until - now) > 0) {
        gfx_rrect(72, 3, WH(164, 15), RC(7, C_TURQ_LT));
        gfx_str(-154, 7, ui.notice, C_BG);
    } else {
        gfx_str(74, 7, title, MAXC(18, C_MID));
        if (ui.recording || ui.mr->song.rec_state) gfx_rrect(186, 6, WH(9, 9), RC(4, C_MAGE));
        if (pill) {
            gfx_rrect(198, 4, WH(38, 13), RC(6, pill[0] == 'H' ? C_TURQ_LT : C_MAGE));
            gfx_str(-217, 7, pill, C_BG);
        } else {
            for (unsigned m = 0; m < M_COUNT; ++m)
                gfx_rrect(198 + (int)m * 8, 8, WH(5, 5), RC(2, m == ui.menu ? C_TURQ_LT : C_RAISE));
        }
    }
    gfx_rrect(0, 22, WH(FM1_SCREEN_WIDTH, 1), C_LINE);

    ui_knob_t kn[4];
    memset(kn, 0, sizeof kn);
    if (ui.modal == MODAL_PROJECT) draw_project(kn);
    else if (ui.modal == MODAL_BLE) draw_ble(kn);
    else if (ui.menu == M_RANGER) draw_ranger(kn);
    else if (ui.menu == M_SONG) draw_song(kn);
    else if (ui.menu == M_VOICE) draw_voice(kn);
    else if (ui.menu == M_DRUM) draw_drum(kn);
    else draw_mix(kn);
    draw_knobs(kn);

    flush();
    update_leds(&dv, held_buttons, now);
}

/* ---- Flash persistence (live auto-save A/B + per-slot MR sidecars) ----------------- */

enum {
    MR_FLASH_BASE      = GROOVE_SAMPLE_OFFSET + FM1_FLASH_SECTOR_BYTES,
    MR_LIVE_PROJ_A     = MR_FLASH_BASE + 0U * FM1_FLASH_SECTOR_BYTES,
    MR_LIVE_PROJ_B     = MR_FLASH_BASE + 1U * FM1_FLASH_SECTOR_BYTES,
    MR_LIVE_STATE_A    = MR_FLASH_BASE + 2U * FM1_FLASH_SECTOR_BYTES,
    MR_LIVE_STATE_B    = MR_FLASH_BASE + 3U * FM1_FLASH_SECTOR_BYTES,
    MR_SLOT_STATE_BASE = MR_FLASH_BASE + 4U * FM1_FLASH_SECTOR_BYTES,
    /* The song bank (plan/05): live A/B, then one per project slot. */
    MR_LIVE_SONG_A     = MR_SLOT_STATE_BASE + GROOVE_PROJECT_SLOTS * FM1_FLASH_SECTOR_BYTES,
    MR_LIVE_SONG_B     = MR_LIVE_SONG_A + FM1_FLASH_SECTOR_BYTES,
    MR_SLOT_SONG_BASE  = MR_LIVE_SONG_B + FM1_FLASH_SECTOR_BYTES,
    MR_FLASH_END       = MR_SLOT_SONG_BASE + GROOVE_PROJECT_SLOTS * FM1_FLASH_SECTOR_BYTES,
    MR_PROJ_MAGIC      = 0x5250524DU, /* "MRPR" */
    MR_STATE_MAGIC     = 0x5453524DU, /* "MRST" */
    MR_SONG_MAGIC      = 0x4753524DU, /* "MRSG" */
    MR_STATE_VER       = 1U
};
_Static_assert(MR_FLASH_END <= GROOVE_LIBRARY_OFFSET, "MR persistence fits before DX7 library");

typedef struct {
    uint32_t magic, generation, crc, commit;
} mr_rec_hdr_t;

typedef struct {
    uint8_t ver, flags, edit_part;
    int8_t octave;
    uint8_t conductor, synth_mute, synth_solo, pad0;
    uint16_t drum_mute, drum_solo, cfg_size, pad1;
    uint8_t drum_level[GROOVE_DRUMS];
    uint8_t synth_pan[SYNTH_COUNT];
    uint8_t dx7_cut[SYNTH_COUNT];
    uint8_t dx7_base[SYNTH_COUNT][6];
    chord_shape_t memory;
    uint8_t pad2[3];
} mr_ui_persist_t;

typedef struct {
    mr_rec_hdr_t hdr;
    struct groove_project project;
} mr_proj_rec_t;

typedef struct {
    mr_rec_hdr_t hdr;
    mr_ui_persist_t ui_state;
    app_config_t cfg;
} mr_state_rec_t;

typedef struct {
    mr_rec_hdr_t hdr;
    mr_song_bank_t bank;
} mr_song_rec_t;

_Static_assert(sizeof(mr_proj_rec_t) <= FM1_FLASH_SECTOR_BYTES, "live project fits 1 sector");
_Static_assert(sizeof(mr_state_rec_t) <= FM1_FLASH_SECTOR_BYTES, "MR state fits 1 sector");
_Static_assert(sizeof(mr_song_rec_t) <= FM1_FLASH_SECTOR_BYTES, "song bank fits 1 sector");

static union {
    mr_proj_rec_t proj;
    mr_state_rec_t state;
    mr_song_rec_t song;
} persist_buf;
typedef struct { uint32_t addr, gen, crc; } persist_meta_t;
static persist_meta_t persist_meta[3]; /* 0 = live proj, 1 = live state, 2 = live song */
static const struct { uint32_t a, b, magic, total; } persist_desc[3] = {
    {MR_LIVE_PROJ_A, MR_LIVE_PROJ_B, MR_PROJ_MAGIC, sizeof(mr_proj_rec_t)},
    {MR_LIVE_STATE_A, MR_LIVE_STATE_B, MR_STATE_MAGIC, sizeof(mr_state_rec_t)},
    {MR_LIVE_SONG_A, MR_LIVE_SONG_B, MR_SONG_MAGIC, sizeof(mr_song_rec_t)}
};

static int persist_read_rec(uint32_t addr, uint32_t magic, uint32_t total_bytes)
{
    if (fm1_flash_size() < MR_FLASH_END) return FM1_FLASH_UNAVAILABLE;
    int r = fm1_flash_read(addr, &persist_buf, total_bytes);
    if (r) return r;
    const mr_rec_hdr_t *h = &persist_buf.proj.hdr;
    if (h->magic != magic || h->commit != 0U) return GROOVE_PROJECT_EMPTY;
    const uint8_t *body = (const uint8_t *)&persist_buf + sizeof *h;
    if (~groove_crc32(~0U, body, total_bytes - (uint32_t)sizeof *h) != h->crc)
        return GROOVE_PROJECT_EMPTY;
    if (magic == MR_PROJ_MAGIC ? !groove_project_valid(&persist_buf.proj.project)
        : magic == MR_SONG_MAGIC ? persist_buf.song.bank.ver != MR_SONG_BANK_VER
        : (persist_buf.state.ui_state.ver != MR_STATE_VER ||
           persist_buf.state.ui_state.cfg_size != sizeof(app_config_t)))
        return GROOVE_PROJECT_EMPTY;
    return 0;
}

static int persist_write_rec(uint32_t addr, uint32_t magic, uint32_t total_bytes)
{
    if (fm1_flash_size() < MR_FLASH_END) return FM1_FLASH_UNAVAILABLE;
    persist_buf.proj.hdr.commit = ~0U;
    int r = fm1_flash_erase(addr);
    if (!r) r = fm1_flash_write(addr, &persist_buf, total_bytes);
    if (!r) {
        uint32_t commit = 0U;
        r = fm1_flash_write(addr + offsetof(mr_rec_hdr_t, commit), &commit, sizeof commit);
    }
    if (!r) r = persist_read_rec(addr, magic, total_bytes);
    return r == GROOVE_PROJECT_EMPTY ? FM1_FLASH_IO : r;
}

static int persist_find_pair(unsigned which)
{
    unsigned found = 0;
    uint32_t best_addr = persist_desc[which].a, best_gen = 0, best_crc = 0;
    for (unsigned i = 0; i < 2; ++i) {
        uint32_t addr = i ? persist_desc[which].b : persist_desc[which].a;
        int r = persist_read_rec(addr, persist_desc[which].magic, persist_desc[which].total);
        if (r < 0) return r;
        if (!r) {
            uint32_t g = persist_buf.proj.hdr.generation, d = g - best_gen;
            if (!found || (d && d < 0x80000000U)) {
                best_addr = addr; best_gen = g; best_crc = persist_buf.proj.hdr.crc; found = 1;
            }
        }
    }
    if (!found) return GROOVE_PROJECT_EMPTY;
    int r = persist_read_rec(best_addr, persist_desc[which].magic, persist_desc[which].total);
    if (!r) persist_meta[which] = (persist_meta_t){best_addr, best_gen, best_crc};
    return r;
}

static void persist_fill_ui(mr_ui_persist_t *u)
{
    memset(u, 0, sizeof *u);
    u->ver = MR_STATE_VER;
    u->cfg_size = (uint16_t)sizeof(app_config_t);
    u->flags = ui.mr->bypass ? 1U : 0U;
    u->edit_part = ui.mr->edit_part;
    u->octave = ui.octave;
    u->conductor = 0xFFU; /* reserved: was the conductor track (retired, plan/05) */
    u->synth_mute = ui.synth_mute;
    u->synth_solo = ui.synth_solo;
    u->drum_mute = ui.drum_mute;
    u->drum_solo = ui.drum_solo;
    memcpy(u->drum_level, ui.drum_level, sizeof u->drum_level);
    memcpy(u->synth_pan, ui.synth_pan, sizeof u->synth_pan);
    memcpy(u->dx7_cut, ui.dx7_cut, sizeof u->dx7_cut);
    memcpy(u->dx7_base, ui.dx7_base, sizeof u->dx7_base);
    u->memory = *app_memory(&ui.mr->app);
}

static void persist_pack_state(void)
{
    mr_state_rec_t *s = &persist_buf.state;
    persist_fill_ui(&s->ui_state);
    mr_fm1_base_config(ui.mr, &s->cfg); /* the Base Rig, not a song's P-locks */
    s->hdr.magic = MR_STATE_MAGIC;
    s->hdr.crc = ~groove_crc32(~0U, &s->ui_state, sizeof(mr_state_rec_t) - sizeof s->hdr);
    s->hdr.commit = 0U;
}

static void persist_apply_state(void)
{
    mr_ui_persist_t u = persist_buf.state.ui_state;
    mr_fm1_apply_settings(ui.mr, &persist_buf.state.cfg);
    if (u.memory.count <= CHORD_MAX_VOICES) app_set_memory(&ui.mr->app, &u.memory);
    mr_fm1_set_bypass(ui.mr, (u.flags & 1U) != 0);
    ui.mr->edit_part = u.edit_part < CHORD_MAX_PARTS ? u.edit_part : 0;
    ui.octave = (int8_t)clamp_i(u.octave, -2, 2);
    ui.synth_mute = u.synth_mute & 0x7FU;
    ui.synth_solo = u.synth_solo & 0x7FU;
    ui.drum_mute = u.drum_mute & 0x7FFU;
    ui.drum_solo = u.drum_solo & 0x7FFU;
    memcpy(ui.drum_level, u.drum_level, sizeof ui.drum_level);
    memcpy(ui.dx7_cut, u.dx7_cut, sizeof ui.dx7_cut);
    memcpy(ui.dx7_base, u.dx7_base, sizeof ui.dx7_base);
    for (unsigned t = 0; t < SYNTH_COUNT; ++t) send_pan(t, u.synth_pan[t] & 127U);
    apply_mix();
}

static uint32_t persist_state_hash(void)
{
    mr_ui_persist_t u;
    persist_fill_ui(&u);
    uint32_t c = groove_crc32(~0U, &u, sizeof u);
    /* The Base Rig (a song's P-locks coming and going aren't edits); persist_buf is free here. */
    mr_fm1_base_config(ui.mr, &persist_buf.state.cfg);
    return ~groove_crc32(c, &persist_buf.state.cfg, sizeof(app_config_t));
}

static uint32_t persist_song_hash(void)
{
    return ~groove_crc32(~0U, &ui.mr->song.bank, sizeof(mr_song_bank_t));
}

static void persist_pack_song(void)
{
    mr_song_rec_t *s = &persist_buf.song;
    s->bank = ui.mr->song.bank;
    s->hdr.magic = MR_SONG_MAGIC;
    s->hdr.crc = persist_song_hash();
    s->hdr.commit = 0U;
}

/* The song read into persist_buf (ok) or none: load it (stops the song). */
static void persist_load_song(bool ok)
{
    mr_song_t *s = SONG;
    if (!ok) mr_song_bank_defaults(&persist_buf.song.bank);
    mr_song_stop(s);
    s->bank = persist_buf.song.bank; /* CRC- and version-checked, sanitized when it was saved */
    s->dirty_eval = s->locks_dirty = true;
    ui.seen_song_hash = persist_song_hash();
}

static void persist_factory_reset_mr(void)
{
    mr_fm1_default_config(&persist_buf.state.cfg);
    mr_fm1_apply_settings(ui.mr, &persist_buf.state.cfg);
    chord_shape_t empty = {0};
    app_set_memory(&ui.mr->app, &empty);
    mr_fm1_set_bypass(ui.mr, false);
    ui.mr->edit_part = 0;
    ui.octave = 0;
    persist_load_song(false);
}

static int persist_save_slot_state(unsigned slot)
{
    if (slot >= GROOVE_PROJECT_SLOTS) return GROOVE_PROJECT_INVALID;
    persist_pack_state();
    persist_buf.state.hdr.generation = 1U;
    int r = persist_write_rec(MR_SLOT_STATE_BASE + slot * FM1_FLASH_SECTOR_BYTES, MR_STATE_MAGIC, sizeof(mr_state_rec_t));
    if (r) return r;
    persist_pack_song();
    persist_buf.song.hdr.generation = 1U;
    return persist_write_rec(MR_SLOT_SONG_BASE + slot * FM1_FLASH_SECTOR_BYTES, MR_SONG_MAGIC, sizeof(mr_song_rec_t));
}

static void persist_load_slot_state(unsigned slot)
{
    if (slot >= GROOVE_PROJECT_SLOTS) return;
    if (!persist_read_rec(MR_SLOT_STATE_BASE + slot * FM1_FLASH_SECTOR_BYTES, MR_STATE_MAGIC, sizeof(mr_state_rec_t)))
        persist_apply_state();
    persist_load_song(!persist_read_rec(MR_SLOT_SONG_BASE + slot * FM1_FLASH_SECTOR_BYTES, MR_SONG_MAGIC, sizeof(mr_song_rec_t)));
}

int mr_fm1_persist_boot_proj(void)
{
    memset(&persist_meta[0], 0, sizeof persist_meta[0]);
    int r = persist_find_pair(0);
    if (!r) r = groove_project_apply(&persist_buf.proj.project);
    return r;
}

unsigned mr_fm1_ui_export_size(void) { return sizeof(mr_state_rec_t); }

int mr_fm1_ui_export_state(uint8_t *dst, unsigned cap)
{
    if (!ui.mr) ui.mr = mr_fm1_glue();
    if (!dst || cap < sizeof(mr_state_rec_t)) return GROOVE_PROJECT_INVALID;
    persist_pack_state();
    memcpy(dst, &persist_buf.state, sizeof(mr_state_rec_t));
    return 0;
}

static void persist_sync_revs(void)
{
    ui.seen_project_rev = groove_project_revision();
    ui.seen_edit_rev = groove_edit_revision();
    ui.seen_state_hash = persist_state_hash();
    ui.seen_song_hash = persist_song_hash();
}

static void persist_save_pair(unsigned which, uint8_t *dirty, uint32_t now, uint32_t wait_ms)
{
    persist_meta_t *m = &persist_meta[which];
    uint32_t crc = persist_buf.proj.hdr.crc;
    if (m->gen && crc == m->crc) { *dirty = 0; return; }
    uint32_t dst = m->addr == persist_desc[which].a ? persist_desc[which].b : persist_desc[which].a;
    uint32_t gen = m->gen + 1U;
    persist_buf.proj.hdr.magic = persist_desc[which].magic;
    persist_buf.proj.hdr.generation = gen;
    int r = persist_write_rec(dst, persist_desc[which].magic, persist_desc[which].total);
    if (!r) { *m = (persist_meta_t){dst, gen, crc}; *dirty = 0; }
    else if (r == FM1_FLASH_BUSY) ui.dirty_since = now - wait_ms + 250U;
    else *dirty = 0;
}

static void persist_poll(uint32_t now, uint32_t keys_raw)
{
    uint32_t prev = groove_project_revision();
    if (ui.boot_state) {
        if (!prev && now < 2000U) return;
        sync_from_engine();
        int r = persist_find_pair(1);
        if (r == FM1_FLASH_BUSY) return;
        if (!r) persist_apply_state();
        else apply_mix();
        r = persist_find_pair(2);
        if (r != FM1_FLASH_BUSY) persist_load_song(!r);
        ui.boot_state = ui.proj_dirty = ui.state_dirty = 0;
        persist_sync_revs();
        return;
    }

    uint32_t erev = groove_edit_revision();
    if (prev != ui.seen_project_rev) {
        sync_from_engine();
        apply_mix();
        ui.seen_project_rev = prev;
        ui.seen_edit_rev = erev;
        ui.proj_dirty = 1;
        ui.dirty_since = now;
    } else if (!ui.edit_solo && erev != ui.seen_edit_rev) {
        ui.seen_edit_rev = erev;
        ui.proj_dirty = 1;
        ui.dirty_since = now;
    }

    if (!ui.edit_solo && now - ui.hash_at >= 250U) {
        ui.hash_at = now;
        uint32_t h = persist_state_hash();
        if (h != ui.seen_state_hash) {
            ui.seen_state_hash = h;
            ui.state_dirty = 1;
            ui.dirty_since = now;
        }
        h = persist_song_hash();
        if (h != ui.seen_song_hash) {
            ui.seen_song_hash = h;
            ui.song_dirty = 1;
            ui.dirty_since = now;
        }
    }

    struct groove_view dv;
    groove_get_view(DRUM_TRACK, 0, &dv);
    if (ui.was_playing && !dv.playing && (ui.proj_dirty || ui.state_dirty))
        ui.dirty_since = now - 1100U;
    ui.was_playing = dv.playing;

    if (ui.modal != MODAL_NONE || ui.recording || ui.mr->song.rec_state || ui.edit_solo ||
        (!ui.proj_dirty && !ui.state_dirty && !ui.song_dirty))
        return;

    bool quiet = !dv.playing && !keys_raw && app_harmony(&ui.mr->app)->count == 0;
    uint32_t wait_ms = quiet ? 1500U : 5000U;
    if (now - ui.dirty_since < wait_ms) return;

    if (ui.state_dirty) {
        persist_pack_state();
        persist_save_pair(1, &ui.state_dirty, now, wait_ms);
    } else if (ui.song_dirty) {
        persist_pack_song();
        persist_save_pair(2, &ui.song_dirty, now, wait_ms);
    } else if (!groove_arrangement_capture(&persist_buf.proj.project)) {
        persist_buf.proj.hdr.crc = ~groove_crc32(~0U, &persist_buf.proj.project, sizeof persist_buf.proj.project);
        persist_save_pair(0, &ui.proj_dirty, now, wait_ms);
    } else ui.proj_dirty = 0;
}

/* ---- Input: encoders, buttons & keys ----------------------------------------------- */

static void set_menu(unsigned m, uint32_t keys_now, uint32_t now)
{
    release_keys();
    ui.blocked_keys |= keys_now;
    stop_recording();
    set_edit_solo(false);
    ui.modal = MODAL_NONE;
    ui.mix_fx = 0;
    ui.menu = (uint8_t)(m % M_COUNT);
    if (ui.menu == M_RANGER && ui.mr_page != RP_DEST && ui.mr->edit_part >= PART_COUNT)
        ui.mr->edit_part = PART_COUNT - 1;
    apply_mix();
    say(nth_str("MIDI-RANGER\0SONG\0VOICE\0DRUM\0MIX", ui.menu), now);
}

static void handle_encoders(const struct fm1_controls *c)
{
    if (ui.modal == MODAL_PROJECT) {
        int d = c->encoders[0] + c->encoders[3] + c->encoders[6];
        if (d) ui.project_slot = (uint8_t)clamp_i((int)ui.project_slot + d, 0, GROOVE_PROJECT_SLOTS);
        int m = c->encoders[1] + c->encoders[2];
        if (m) ui.project_save = (uint8_t)(m > 0);
        return;
    }
    if (ui.modal == MODAL_BLE) {
        unsigned flags = groove_settings_radio_flags(), role = groove_settings_role_value();
        if (c->encoders[2]) flags = c->encoders[2] > 0 ? GROOVE_RADIO_ALL : 0;
        if (c->encoders[3]) role = c->encoders[3] > 0 ? FM1_BLE_CENTRAL : FM1_BLE_PERIPHERAL;
        if (c->encoders[2] || c->encoders[3]) (void)groove_settings_radio(flags, role);
        if (c->encoders[4]) groove_settings_clock(c->encoders[4] > 0 ? GROOVE_CLOCK_MIDI : GROOVE_CLOCK_INTERNAL);
        if (c->encoders[5] || c->encoders[0])
            ui.ble_device = (uint8_t)clamp_i((int)ui.ble_device + c->encoders[5] + c->encoders[0], 0, FM1_BLE_MAX_DEVICES - 1);
        return;
    }

    if (ui.menu == M_RANGER) {
        if (c->encoders[0] && !is_ranger_global()) {
            int max_p = ui.mr_page == RP_DEST ? CHORD_MAX_PARTS - 1 : PART_COUNT - 1;
            ui.mr->edit_part = (uint8_t)clamp_i((int)ui.mr->edit_part + c->encoders[0], 0, max_p);
            unsigned pv = part_voice(ui.mr->edit_part);
            if (pv < SYNTH_COUNT) ui.sel_voice = (uint8_t)pv;
            if (ui.edit_solo) apply_ranger_edit_solo(true);
        }
        if (c->encoders[1]) {
            int p = ((int)ui.mr_page + c->encoders[1]) % RP_COUNT;
            set_ranger_page((uint8_t)(p < 0 ? p + RP_COUNT : p));
        }
        if (c->encoders[6] && !is_ranger_global()) {
            unsigned pv = part_voice(ui.mr->edit_part);
            if (pv < SYNTH_COUNT) { groove_control_edit(pv, c->encoders[6], 0, 0); capture_dx7_base(pv); }
        }
    } else if (ui.menu == M_SONG) {
        int d = c->encoders[0];
        if (d && ui.song_page == SP_CHAIN)
            ui.chain_pos = (uint8_t)clamp_i((int)ui.chain_pos + d, 0, ui.mr->song.bank.chain_len);
        else if (d) {
            ui.song_pat = (uint8_t)clamp_i((int)ui.song_pat + d, 0, MR_SONG_MAX_PATTERNS - 1);
            ui.mr->song.plock_pat = ui.song_pat; /* armed P-locks follow the selected pattern */
        }
        if (c->encoders[1]) ui.song_page = (uint8_t)((ui.song_page + (unsigned)(c->encoders[1] + 300)) % SP_COUNT);
    } else if (ui.menu == M_VOICE) {
        if (c->encoders[0]) {
            uint8_t old = ui.sel_voice;
            ui.sel_voice = (uint8_t)clamp_i((int)ui.sel_voice + c->encoders[0], 0, SYNTH_COUNT - 1);
            if (ui.sel_voice != old) { release_keys(); ensure_voice_page(); if (ui.edit_solo) apply_mix(); }
        }
        if (c->encoders[1]) step_voice_page(c->encoders[1]);
        if (c->encoders[6]) {
            if (ui.voice_page == VP_DX7_ENV && groove_source_type(ui.sel_voice) == GROOVE_DX7)
                groove_adsr_enable(ui.sel_voice, c->encoders[6] > 0);
            else { release_keys(); groove_control_edit(ui.sel_voice, c->encoders[6], 0, 0); capture_dx7_base(ui.sel_voice); }
        }
    } else if (ui.menu == M_DRUM) {
        if (c->encoders[0]) {
            ui.sel_drum = (uint8_t)clamp_i((int)ui.sel_drum + c->encoders[0], 0, ui.drum_view == DP_SOUND ? GROOVE_DRUMS : GROOVE_DRUMS - 1);
            if (ui.edit_solo) apply_mix();
        }
        if (c->encoders[1]) {
            if (ui.drum_view == DP_SEQ) ui.drum_seq_page = (uint8_t)((ui.drum_seq_page + (unsigned)(c->encoders[1] + 300)) % 3U);
            else if (ui.drum_view == DP_SOUND) {
                unsigned pages = (groove_tone_count(DRUM_TRACK, ui.sel_drum) + 3U) / 4U;
                if (!pages) pages = 1;
                ui.drum_snd_page = (uint8_t)((ui.drum_snd_page + (unsigned)(c->encoders[1] + 300)) % pages);
            }
        }
        if (c->encoders[6]) {
            unsigned len = groove_sequence_length(DRUM_TRACK);
            ui.drum_cursor = (uint8_t)clamp_i((int)ui.drum_cursor + c->encoders[6], 0, (int)(len ? len : 16U) - 1);
            ui.drum_follow = 0;
        }
    } else {
        if (c->encoders[0]) ui.mix_ch = (uint8_t)clamp_i((int)ui.mix_ch + c->encoders[0], 0, MIX_CHANNELS - 1);
        if (c->encoders[1]) { if (ui.mix_fx) ui.mix_fx_page ^= 1U; else ui.mix_send_dly ^= 1U; }
        if (c->encoders[6]) {
            if (ui.mix_fx) ui.mix_fx_page ^= 1U;
            else ui.mix_ch = c->encoders[6] > 0 ? (ui.mix_ch < SYNTH_COUNT ? SYNTH_COUNT : SYNTH_COUNT + 8U)
                                             : (ui.mix_ch >= SYNTH_COUNT + 8U ? SYNTH_COUNT : 0U);
        }
    }
    for (unsigned k = 0; k < 4; ++k) {
        int d = c->encoders[2 + k];
        if (!d) continue;
        if (ui.menu == M_RANGER) ranger_knob_edit(k, d);
        else if (ui.menu == M_SONG) song_knob(k, d, NULL);
        else if (ui.menu == M_VOICE) voice_knob(k, d, NULL);
        else if (ui.menu == M_DRUM) drum_knob(k, d, NULL);
        else mix_knob_edit(k, d);
    }
}

static void toggle_vp(unsigned want)
{
    ui.voice_page = ui.voice_page == want ? VP_HOME : (uint8_t)want;
}

static void handle_fx_tap(void)
{
    ui.modal = MODAL_NONE;
    if (ui.menu == M_RANGER) set_ranger_page(ui.mr_page == RP_DEST ? RP_PART : RP_DEST);
    else if (ui.menu == M_VOICE) toggle_vp(groove_source_type(ui.sel_voice) == GROOVE_DX7 ? VP_DX7_FX : VP_TONE_FX);
    else if (ui.menu == M_DRUM) ui.drum_view = ui.drum_view == DP_FX ? DP_SEQ : DP_FX;
    else if (ui.menu == M_MIX) ui.mix_fx ^= 1U;
}

static void handle_glo_tap(uint32_t now)
{
    ui.modal = MODAL_NONE;
    if (ui.menu == M_MIX) { mix_toggle_channel(ui.mix_ch, true); return; }
    if (ui.menu == M_SONG) return;
    set_edit_solo(!ui.edit_solo);
    say(ui.edit_solo ? "SOLO ON" : "SOLO OFF", now);
}

static void handle_save(uint32_t now)
{
    if (ui.modal == MODAL_PROJECT) {
        set_edit_solo(false);
        bool saving = ui.project_save && ui.project_slot > 0;
        int r;
        if (ui.project_slot == 0) {
            r = groove_factory_load(0);
            if (!r) { persist_factory_reset_mr(); sync_from_engine(); apply_mix(); }
        } else if (saving) {
            uint16_t dm = ui.drum_mute, ds = ui.drum_solo;
            uint8_t ss = ui.synth_solo;
            ui.drum_mute = ui.drum_solo = 0; ui.synth_solo = 0;
            apply_mix();
            r = groove_project_save_slot(ui.project_slot - 1U);
            ui.drum_mute = dm; ui.drum_solo = ds; ui.synth_solo = ss;
            apply_mix();
            if (!r) (void)persist_save_slot_state(ui.project_slot - 1U);
        } else {
            r = groove_project_load_slot(ui.project_slot - 1U);
            if (!r) {
                sync_from_engine();
                persist_load_slot_state(ui.project_slot - 1U);
                apply_mix();
            }
        }
        if (!r) {
            persist_sync_revs();
            ui.proj_dirty = ui.state_dirty = ui.song_dirty = 1;
            ui.dirty_since = now - 5000U;
            ui.modal = MODAL_NONE;
        }
        const char *msg = !r ? (ui.project_slot == 0 ? "FACTORY LOADED" : saving ? "PROJECT SAVED" : "PROJECT LOADED")
                        : r == GROOVE_PROJECT_EMPTY ? "EMPTY SLOT"
                        : r == FM1_FLASH_BUSY ? "FLASH BUSY"
                        : saving ? "SAVE FAILED" : "LOAD FAILED";
        say(msg, now);
    } else if (ui.modal == MODAL_BLE) {
        struct fm1_ble_status st;
        fm1_ble_get_status(&st);
        if (st.state == FM1_BLE_CONNECTED || st.state == FM1_BLE_READY) (void)fm1_ble_disconnect();
        else if (st.role == FM1_BLE_CENTRAL && ui.ble_device < st.count) (void)fm1_ble_connect(ui.ble_device);
        else (void)fm1_ble_scan();
    } else {
        release_keys();
        ui.modal = MODAL_PROJECT;
        ui.project_slot = (uint8_t)(groove_project_slot() + 1U);
        ui.project_save = 1;
    }
}

static void handle_buttons(uint32_t held, uint32_t pressed, uint32_t keys_now, uint32_t now)
{
    uint32_t released = ui.prev_buttons & ~held;

    if ((held & (BTN(FX) | BTN(GLO))) == (BTN(FX) | BTN(GLO))) {
        if (!ui.fg_used) { ui.fg_used = 1; set_menu(ui.menu + 1U, keys_now, now); }
        return;
    }

    if (held & BTN(HOME)) {
        if (pressed & (BTN(PLAY) | BTN(SEQ) | BTN(GLO))) ui.home_used = 1;
        if (pressed & BTN(PLAY)) {
            release_keys(); stop_recording(); mr_fm1_panic(ui.mr);
            const uint8_t reset = 0xFF;
            (void)groove_midi_local_direct(&reset, 1);
            say("PANIC", now);
            return;
        }
        if (pressed & BTN(SEQ)) { UI_ENTRY(tap)(now); return; }
        if (pressed & BTN(GLO)) { ui.fg_used = 1; release_keys(); ui.modal = MODAL_BLE; return; }
    }
    if (pressed & BTN(HOME)) ui.home_used = 0;

    if ((released & BTN(FX)) && !ui.fg_used) handle_fx_tap();
    if ((released & BTN(GLO)) && !ui.fg_used && !ui.home_used) handle_glo_tap(now);
    if (!(held & (BTN(FX) | BTN(GLO)))) ui.fg_used = 0;

    if ((released & BTN(HOME)) && !ui.home_used) {
        if (ui.modal != MODAL_NONE) { ui.modal = MODAL_NONE; return; }
        if (ui.menu == M_RANGER) set_ranger_page(RP_PART);
        else if (ui.menu == M_VOICE) ui.voice_page = VP_HOME;
        else if (ui.menu == M_DRUM) { ui.drum_view = DP_SEQ; ui.drum_follow = 1; }
        else if (ui.menu == M_SONG) ui.song_page = SP_PLAY;
        else if (ui.mix_fx) ui.mix_fx = 0;
        else mix_clear_or_restore(now);
    }

    if (pressed & BTN(SAVE)) handle_save(now);

    if ((pressed & BTN(PLAY)) && !(held & BTN(HOME))) {
        struct groove_view gv; groove_get_view(DRUM_TRACK, 0, &gv);
        const uint8_t m = gv.playing ? 0xFC : 0xFA;
        (void)groove_midi_local(&m, 1);
    }

    if (pressed & BTN(ARP)) { ui.arp_down = 1; ui.arp_used = 0; ui.arp_ms = now; }
    if (ui.arp_down && !ui.arp_used && now - ui.arp_ms >= HOLD_MS) {
        ui.arp_used = 1; release_keys();
        mr_fm1_set_bypass(ui.mr, !ui.mr->bypass);
        say(ui.mr->bypass ? "RANGER BYPASS" : "RANGER ACTIVE", now);
    }
    if (ui.arp_down && !(held & BTN(ARP))) {
        if (!ui.arp_used && ui.modal == MODAL_NONE) {
            if (ui.menu == M_RANGER) {
                uint16_t id = (uint16_t)(PARAM_ID_PART_MUTE + ui.mr->edit_part);
                uint8_t muted = !mr_fm1_param_get(ui.mr, id);
                mr_fm1_param_set(ui.mr, id, muted);
                say(muted ? "PART DISABLED" : "PART ENABLED", now);
            } else if (ui.menu == M_VOICE) {
                unsigned en = !groove_arp_enabled(ui.sel_voice);
                groove_arp_set(ui.sel_voice, en);
                say(en ? "VOICE ARP ON" : "VOICE ARP OFF", now);
            } else if (ui.menu == M_MIX && !ui.mix_fx) mix_toggle_channel(ui.mix_ch, false);
        }
        ui.arp_down = 0;
    }

    if (ui.modal != MODAL_NONE) return;

    if (pressed & BTN(REC)) {
        if (held & BTN(EDIT)) { ui.edit_used = 1; clear_selected_drum(now); }
        else if (ui.menu == M_DRUM) {
            release_keys();
            ui.recording ^= 1U;
            groove_edit_record(ui.recording, DRUM_TRACK, ui.drum_cursor);
            say(ui.recording ? "DRUM REC ON" : "DRUM REC OFF", now);
        } else if (ui.menu <= M_SONG) song_rec_toggle(now);
    }

    if ((held & (BTN(OCT_DOWN) | BTN(OCT_UP))) == (BTN(OCT_DOWN) | BTN(OCT_UP))) {
        if (!ui.oct_used) {
            ui.oct_used = 1;
            uint8_t on = !mr_fm1_param_get(ui.mr, PARAM_ID_LATCH);
            mr_fm1_param_set(ui.mr, PARAM_ID_LATCH, on);
            say(on ? "HOLD ON" : "HOLD OFF", now);
        }
    }
    if ((released & (BTN(OCT_DOWN) | BTN(OCT_UP))) && !ui.oct_used) {
        int dir = (released & BTN(OCT_UP)) ? 1 : -1;
        if (ui.menu == M_DRUM && ui.drum_seq_mode && !ui.recording) {
            unsigned len = groove_sequence_length(DRUM_TRACK);
            int pg = clamp_i((int)(ui.drum_cursor / 16U) + dir, 0, (int)((len ? len : 16U) / 16U) - 1);
            ui.drum_cursor = (uint8_t)(pg * 16 + (ui.drum_cursor & 15U));
            ui.drum_follow = 0;
        } else { release_keys(); ui.octave = (int8_t)clamp_i((int)ui.octave + dir, -2, 2); }
    }
    if (!(held & (BTN(OCT_DOWN) | BTN(OCT_UP)))) ui.oct_used = 0;

    bool dx7 = ui.menu == M_VOICE && groove_source_type(ui.sel_voice) == GROOVE_DX7;
    if (pressed & BTN(EDIT)) ui.edit_used = 0;
    if ((released & BTN(EDIT)) && !ui.edit_used) {
        if (ui.menu == M_RANGER) set_ranger_page(ui.mr_page == RP_VOICE1 ? RP_VOICE2 : RP_VOICE1);
        else if (ui.menu == M_VOICE) toggle_vp(dx7 ? VP_DX7_TUNE : VP_TONE_1);
        else if (ui.menu == M_DRUM) ui.drum_view = ui.drum_view == DP_SOUND ? DP_SEQ : DP_SOUND;
        else if (ui.menu == M_MIX && !ui.mix_fx) mix_toggle_channel(ui.mix_ch, false);
    }

    if (pressed & BTN(SCL)) {
        if (ui.menu == M_RANGER) set_ranger_page(ui.mr_page == RP_DETECT ? RP_PART : RP_DETECT);
        else if (ui.menu == M_VOICE)
            ui.voice_page = dx7 ? (ui.voice_page == VP_DX7_SCL ? VP_DX7_CRV : VP_DX7_SCL) : VP_TONE_2;
    }
    if (pressed & BTN(ENV)) {
        if (ui.menu == M_RANGER) set_ranger_page(ui.mr_page == RP_RHYTHM ? RP_FEEL : RP_RHYTHM);
        else if (ui.menu == M_VOICE) toggle_vp(dx7 ? VP_DX7_ENV : VP_TONE_1);
        else if (ui.menu == M_DRUM) ui.drum_view = DP_SOUND;
    }
    if (pressed & BTN(LFO)) {
        if (ui.menu == M_RANGER) set_ranger_page(ui.mr_page == RP_CHANCE ? RP_RANDOM : RP_CHANCE);
        else if (ui.menu == M_VOICE) {
            if (dx7) ui.voice_page = ui.voice_page == VP_DX7_LFO1 ? VP_DX7_LFO2 : VP_DX7_LFO1;
            else toggle_vp(VP_TONE_LFO);
        }
    }
    if ((pressed & BTN(SEQ)) && !(held & BTN(HOME))) {
        if (ui.menu == M_DRUM) {
            release_keys(); ui.blocked_keys |= keys_now;
            ui.drum_seq_mode ^= 1U;
            if (ui.drum_seq_mode) ui.drum_follow = 1;
            say(ui.drum_seq_mode ? "STEP MODE" : "LIVE PADS", now);
        } else if (ui.menu <= M_SONG) set_menu(ui.menu ^ 1U, keys_now, now); /* MIDI-RANGER <-> SONG */
    }
}

static void handle_keys(uint32_t keys_raw, uint32_t held_buttons, uint32_t now)
{
    ui.blocked_keys &= keys_raw;
    uint32_t keys = keys_raw & ~ui.blocked_keys, down = keys & ~ui.prev_keys;

    if (ui.modal != MODAL_NONE) { release_keys(); return; }

    if (ui.menu == M_MIX) {
        release_keys();
        if (ui.mix_fx) return;
        for (unsigned i = 0; i < 16; ++i) {
            if (!(down & (1U << white_keys[i]))) continue;
            bool solo = i >= 8;
            unsigned slot = i & 7U;
            if (ui.mix_ch < SYNTH_COUNT) {
                if (slot < SYNTH_COUNT) mix_toggle_channel(slot, solo);
                else {
                    if (solo) ui.drum_solo = ui.drum_solo ? 0 : 0x7FFU;
                    else ui.drum_mute = ui.drum_mute ? 0 : 0x7FFU;
                    apply_mix();
                }
            } else if (ui.mix_ch < SYNTH_COUNT + 8U) mix_toggle_channel(SYNTH_COUNT + slot, solo);
            else if (slot < 3U) mix_toggle_channel(SYNTH_COUNT + 8U + slot, solo);
        }
        return;
    }

    if (ui.menu == M_DRUM) {
        if (ui.drum_seq_mode && !ui.recording) {
            release_keys();
            struct groove_view dv; groove_get_view(DRUM_TRACK, ui.drum_cursor, &dv);
            unsigned first = drum_step_first(&dv);
            for (unsigned i = 0; i < 16; ++i)
                if (down & (1U << white_keys[i])) toggle_drum_step(first + i);
            return;
        }
        uint8_t dch = (uint8_t)(groove_midi_input_channel(DRUM_TRACK) & 15U);
        for (unsigned k = 0; k < 27; ++k) {
            bool is_down = ((keys >> k) & 1U) != 0;
            if (!is_down) release_key(k);
            else if (ui.key_note[k] == 0xFFU && k < GROOVE_DRUMS) {
                uint8_t note = (uint8_t)groove_drum_note(k);
                ui.sel_drum = (uint8_t)k;
                if (ui.edit_solo) apply_mix();
                ui.key_chan[k] = (uint8_t)(0x80U | dch);
                ui.key_note[k] = note;
                send_key_msg((uint8_t)(0x90U | dch), note, 100, true);
            }
        }
        return;
    }

    if (ui.menu == M_SONG) { /* white keys 1..8 launch patterns; the rest play */
        for (unsigned i = 0; i < MR_SONG_MAX_PATTERNS; ++i) {
            uint32_t bit = 1U << white_keys[i];
            if (down & bit) song_launch(i);
            keys &= ~bit;
        }
    }

    if (ui.menu == M_VOICE && (held_buttons & BTN(EDIT))) {
        unsigned type = groove_source_type(ui.sel_voice);
        for (unsigned i = 0; i < 10; ++i) {
            uint32_t bit = 1U << edit_keys[i];
            if (down & bit) {
                ui.edit_used = 1;
                ui.blocked_keys |= bit;
                if (type == GROOVE_DX7) {
                    if (i < 6) {
                        ui.sel_op = ui.op_hold_idx = (uint8_t)i;
                        ui.op_hold_ms = now; ui.op_hold_done = 0;
                        if (ui.voice_page == VP_HOME) ui.voice_page = VP_DX7_TUNE;
                    } else if (i == 6) ui.voice_page = VP_DX7_PRATE;
                    else if (i == 7) ui.voice_page = VP_HOME;
                    else groove_mono_set(ui.sel_voice, i == 8);
                } else if (type == GROOVE_303 && i >= 8) groove_mono_set(ui.sel_voice, i == 8);
            }
        }
        if (type == GROOVE_DX7 && ui.op_hold_idx < 6) {
            if (!(keys_raw & (1U << edit_keys[ui.op_hold_idx]))) ui.op_hold_idx = 0xFFU;
            else if (!ui.op_hold_done && now - ui.op_hold_ms >= 500U) {
                groove_operator_toggle(ui.sel_voice, ui.op_hold_idx);
                ui.op_hold_done = 1;
            }
        }
        keys = keys_raw & ~ui.blocked_keys;
    } else ui.op_hold_idx = 0xFFU;

    bool direct = (ui.menu == M_VOICE);
    unsigned pv = part_voice(ui.mr->edit_part);
    unsigned target_track = direct ? ui.sel_voice : (pv < SYNTH_COUNT ? pv : 0U);
    uint8_t ch = (uint8_t)(groove_midi_input_channel(target_track) & 15U);
    for (unsigned k = 0; k < 27; ++k) {
        bool is_down = ((keys >> k) & 1U) != 0;
        if (!is_down) release_key(k);
        else if (ui.key_note[k] == 0xFFU) {
            int n = 53 + (int)k + 12 * (int)ui.octave;
            if (n < 0 || n > 127) continue;
            ui.key_chan[k] = (uint8_t)((direct ? 0x80U : 0U) | ch);
            ui.key_note[k] = (uint8_t)n;
            send_key_msg((uint8_t)(0x90U | ch), (uint8_t)n, 100, direct);
        }
    }
}

/* ---- FM1 Open screen entry points -------------------------------------------------- */

void UI_ENTRY(init)(void)
{
    fm1_controls_init();
    fm1_screen_init();
    fm1_screen_fill(0, 0, FM1_SCREEN_WIDTH, FM1_SCREEN_HEIGHT, pal[C_BG]);
    memset(&ui, 0, sizeof ui);
    memset(&persist_meta, 0, sizeof persist_meta);
    memset(ui.key_note, 0xFF, sizeof ui.key_note);
    memset(band_sum, 0, sizeof band_sum);
    ui.mr = mr_fm1_glue();
    ui.mr->board.drum_mute = song_drums;
    ui.drum_seq_mode = ui.drum_follow = ui.boot_state = 1;
    ui.dest_part = ui.op_hold_idx = 0xFFU;
    ui.dest_port = MR_FM1_PORT_INTERNAL;
    sync_from_engine();
    apply_mix();
    persist_sync_revs();
    for (unsigned l = 0; l < 41; ++l) fm1_led_set(l, 0);
}

void UI_ENTRY(control)(void)
{
    struct fm1_controls c;
    fm1_controls_read(&c);
    uint32_t now = fm1_millis(), keys_raw = c.keys & ((1U << 27) - 1U), pressed = c.buttons & ~ui.prev_buttons;

    if (ui.boot_state) persist_poll(now, keys_raw);

    if (groove_master_update(c.knob)) {
        unsigned lvl = (groove_master_state() >> 16) & 127U;
        strbuf_t s = sb_init(ui.master_buf, sizeof ui.master_buf);
        sb_str(&s, "MASTER "); sb_int(&s, (int)((lvl * 100U + 63U) / 127U), false); sb_char(&s, '%');
        say(ui.master_buf, now);
    }

    if (ui.recording && !groove_edit_recording()) ui.recording = 0;
    if (ui.recording) ui.drum_cursor = (uint8_t)groove_edit_cursor();

    handle_buttons(c.buttons, pressed, keys_raw, now);
    handle_encoders(&c);
    handle_keys(keys_raw, c.buttons, now);
    persist_poll(now, keys_raw);

    ui.prev_keys = keys_raw & ~ui.blocked_keys;
    ui.prev_buttons = c.buttons;
    draw(c.buttons, now);
}

void UI_ENTRY(tap)(uint32_t now)
{
    if (groove_tempo_tap(now) > 0) say("TAP TEMPO", now);
}

void UI_ENTRY(mmc)(unsigned command)
{
    uint8_t m = command == 1 || command == 9 ? 0xFC : command == 2 || command == 3 || command == 6 ? 0xFB : 0;
    if (command == 6 || command == 7) {
        ui.recording = command == 6;
        groove_edit_record(ui.recording, DRUM_TRACK, ui.drum_cursor);
    }
    if (m) (void)groove_midi_local(&m, 1);
}

void UI_ENTRY(snapshot)(uint8_t state[8])
{
    memset(state, 0, 8);
    state[0] = ui.menu == M_DRUM ? DRUM_TRACK : ui.sel_voice;
    state[1] = ui.menu;
    state[2] = ui.drum_cursor;
    state[3] = ui.sel_drum;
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
const char *fm1_ui_row(unsigned row) { return row < BANDS ? host_rows[row] : ""; }
unsigned fm1_ui_menu(void) { return ui.menu; }
unsigned fm1_ui_page(void)
{
    if (ui.modal != MODAL_NONE) return 100U + ui.modal;
    return ui.menu == M_RANGER ? ui.mr_page : ui.menu == M_SONG ? ui.song_page : ui.menu == M_VOICE ? ui.voice_page : ui.menu == M_DRUM ? ui.drum_view : ui.mix_fx;
}
#endif
