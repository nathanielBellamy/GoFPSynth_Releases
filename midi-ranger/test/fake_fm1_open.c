/*
 * fake_fm1_open.c - Host stand-in for M-VAVE's FM1 Open SDK & engine APIs
 * used by fm1_ui.c and mr_fm1_glue.c during unit tests (test_fm1_ui.c).
 */
#include <string.h>

#include "fake_fm1_open.h"
#include "midi_ranger/mr_fm1_glue.h"

fake_fm1_t fake_fm1;
uint8_t fake_fm1_flash[GROOVE_FLASH_BYTES];
static struct groove_project fake_slots[GROOVE_PROJECT_SLOTS];
static uint8_t fake_slot_used[GROOVE_PROJECT_SLOTS];

static const char *const fake_waves[] = {"Saw", "Sqr"};
static const fm1_param_t fake_synth_params[7] = {
    {"Cutoff", 127, 64, NULL}, {"Reso", 127, 64, NULL}, {"EnvMod", 127, 64, NULL},
    {"Decay", 127, 64, NULL},  {"Accent", 127, 64, NULL}, {"Tune", 48, 24, NULL},
    {"Wave", 1, 0, fake_waves}
};
static const fm1_param_t fake_drum_params[8] = {
    {"Level", 127, 70, NULL}, {"Tone", 127, 64, NULL}, {"Decay", 127, 80, NULL},
    {"Tune", 127, 64, NULL},  {"Drive", 127, 0, NULL}, {"Rev", 127, 10, NULL},
    {"Dly", 127, 0, NULL},    {"Pan", 127, 64, NULL}
};
static const char *const fake_choke[] = {"OFF", "CH>OH", "BOTH"};
static const fm1_param_t fake_kit_params[3] = {
    {"Level", 127, 100, NULL}, {"Accent", 127, 127, NULL}, {"Choke", 2, 1, fake_choke}
};

void fake_fm1_reboot(void)
{
    memset(&fake_fm1, 0, sizeof fake_fm1);
    static const uint8_t def_types[GROOVE_TRACKS] = {
        GROOVE_DX7, GROOVE_303, GROOVE_DX7, GROOVE_DX7,
        GROOVE_DX7, GROOVE_DX7, GROOVE_PLUCK, GROOVE_808
    };
    for (unsigned t = 0; t < GROOVE_TRACKS; ++t) {
        fake_fm1.volume[t] = 90;
        fake_fm1.length[t] = 16;
        fake_fm1.type[t] = def_types[t];
        fake_fm1.pan[t] = 64;
        memcpy(&fake_fm1.patch[t][145], "SUB BASS  ", 10);
        fake_fm1.patch[t][134] = 0;  /* Alg 1: OP1,3 carriers; OP2,4,5,6 modulators */
        fake_fm1.patch[t][144] = 24; /* Transpose 0 */
        for (unsigned op = 0; op < 6; ++op) {
            fake_fm1.patch[t][(5U - op) * 21U + 16U] = 80; /* Level 80 */
            fake_fm1.patch[t][(5U - op) * 21U + 20U] = 7;  /* Detune 0 */
        }
        for (unsigned p = 0; p < 7; ++p) fake_fm1.tone[t][p] = fake_synth_params[p].def;
    }
    for (unsigned d = 0; d < GROOVE_DRUMS; ++d)
        for (unsigned p = 0; p < 8; ++p) fake_fm1.drum_tone[d][p] = fake_drum_params[p].def;
    for (unsigned p = 0; p < 3; ++p) fake_fm1.drum_tone[GROOVE_DRUMS][p] = fake_kit_params[p].def;

    /* Default 16-step beat on Track 8 (index 7) */
    for (unsigned i = 0; i < 16; ++i) {
        uint16_t d = 0;
        if (0x1111U & (1U << i)) d |= 1U << 0;  /* BD */
        if (0x1010U & (1U << i)) d |= 1U << 6;  /* CP */
        if (0x1555U & (1U << i)) d |= 1U << 10; /* CH */
        if (d) { fake_fm1.steps[7][i].drums = d; fake_fm1.steps[7][i].velocity = 100; }
    }
    fake_fm1.tempo = 120;
    fake_fm1.revision = 1;
    fake_fm1.master_adc = 800;
    fake_fm1.radio_flags = GROOVE_RADIO_ALL;
    fake_fm1.record_track = -1;
    fake_fm1.ready = 6;
    fake_fm1.effects[0] = 70;
    fake_fm1.effects[1] = GROOVE_DELAY_DEFAULT;
    fake_fm1.effects[2] = 34;
    fake_fm1.effects[3] = 76;
}

void fake_fm1_reset(void)
{
    memset(fake_fm1_flash, 0xFF, sizeof fake_fm1_flash);
    memset(fake_slots, 0, sizeof fake_slots);
    memset(fake_slot_used, 0, sizeof fake_slot_used);
    fake_fm1_reboot();
}

/* ---- NOR Flash simulation (enforces 1->0 transitions and 4 KiB sector erases) ------- */

uint32_t fm1_flash_size(void) { return sizeof fake_fm1_flash; }
int fm1_flash_read(uint32_t offset, void *data, size_t bytes)
{
    if (fake_fm1.flash_busy) { fake_fm1.flash_busy--; return FM1_FLASH_BUSY; }
    if (!data || offset > sizeof fake_fm1_flash || bytes > sizeof fake_fm1_flash - offset) return FM1_FLASH_INVALID;
    memcpy(data, fake_fm1_flash + offset, bytes);
    return FM1_FLASH_OK;
}
int fm1_flash_erase(uint32_t offset)
{
    if (fake_fm1.flash_busy) { fake_fm1.flash_busy--; return FM1_FLASH_BUSY; }
    if ((offset & (FM1_FLASH_SECTOR_BYTES - 1U)) || offset + FM1_FLASH_SECTOR_BYTES > sizeof fake_fm1_flash)
        return FM1_FLASH_INVALID;
    memset(fake_fm1_flash + offset, 0xFF, FM1_FLASH_SECTOR_BYTES);
    fake_fm1.flash_erases++;
    return FM1_FLASH_OK;
}
int fm1_flash_write(uint32_t offset, const void *data, size_t bytes)
{
    if (fake_fm1.flash_busy) { fake_fm1.flash_busy--; return FM1_FLASH_BUSY; }
    if (!data || offset > sizeof fake_fm1_flash || bytes > sizeof fake_fm1_flash - offset) return FM1_FLASH_INVALID;
    const uint8_t *src = data;
    for (size_t i = 0; i < bytes; ++i)
        if ((src[i] & ~fake_fm1_flash[offset + i]) != 0) return FM1_FLASH_NEEDS_ERASE;
    for (size_t i = 0; i < bytes; ++i) fake_fm1_flash[offset + i] &= src[i];
    fake_fm1.flash_writes++;
    return FM1_FLASH_OK;
}

uint32_t groove_crc32(uint32_t crc, const void *data, unsigned bytes)
{
    static const uint32_t table[16] = {
        0x00000000U, 0x1db71064U, 0x3b6e20c8U, 0x26d930acU,
        0x76dc4190U, 0x6b6b51f4U, 0x4db26158U, 0x5005713cU,
        0xedb88320U, 0xf00f9344U, 0xd6d6a3e8U, 0xcb61b38cU,
        0x9b64c2b0U, 0x86d3d2d4U, 0xa00ae278U, 0xbdbdf21cU
    };
    const uint8_t *p = data;
    while (bytes--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ table[crc & 15U];
        crc = (crc >> 4) ^ table[crc & 15U];
    }
    return crc;
}
uint32_t groove_edit_revision(void) { return fake_fm1.edit_rev; }

int groove_arrangement_capture(struct groove_project *p)
{
    memset(p, 0, sizeof *p);
    memcpy(p->step, fake_fm1.steps, sizeof p->step);
    memcpy(p->name, "MIDI RANGER ", 12);
    p->tempo = fake_fm1.tempo;
    p->mute = fake_fm1.muted;
    p->solo = fake_fm1.solo;
    memcpy(p->effects, fake_fm1.effects, 4);
    for (unsigned t = 0; t < GROOVE_TRACKS; ++t) {
        p->preset[t].type = fake_fm1.type[t];
        p->preset[t].volume = fake_fm1.volume[t];
        p->preset[t].program = fake_fm1.program[t];
        p->preset[t].sequence_pages = (uint8_t)((fake_fm1.length[t] / 16U) & 3U);
        p->preset[t].controls.mono = fake_fm1.mono[t];
        p->preset[t].controls.operators = fake_fm1.op_mute[t];
        p->preset[t].controls.enabled = fake_fm1.adsr_on[t];
        memcpy(p->preset[t].controls.envelope, fake_fm1.adsr[t], 4);
        if (fake_fm1.type[t] == GROOVE_DX7) memcpy(p->preset[t].data, fake_fm1.patch[t], 156);
        else if (fake_fm1.type[t] == GROOVE_808) memcpy(p->preset[t].data, fake_fm1.drum_tone, sizeof fake_fm1.drum_tone);
        else memcpy(p->preset[t].data, fake_fm1.tone[t], GROOVE_TONE_PARAMS);
        p->preset[t].data[209] = (uint8_t)((fake_fm1.fx_sends[t][0] & 15U) | ((fake_fm1.fx_sends[t][1] & 15U) << 4));
    }
    return 0;
}
int groove_project_valid(const struct groove_project *p)
{
    return p && p->tempo >= 30 && p->tempo <= 300;
}
int groove_project_apply(const struct groove_project *p)
{
    if (!groove_project_valid(p)) return GROOVE_PROJECT_INVALID;
    memcpy(fake_fm1.steps, p->step, sizeof fake_fm1.steps);
    fake_fm1.tempo = p->tempo;
    fake_fm1.muted = p->mute;
    fake_fm1.solo = p->solo;
    memcpy(fake_fm1.effects, p->effects, 4);
    for (unsigned t = 0; t < GROOVE_TRACKS; ++t) {
        fake_fm1.type[t] = p->preset[t].type;
        fake_fm1.volume[t] = p->preset[t].volume;
        fake_fm1.program[t] = p->preset[t].program;
        fake_fm1.length[t] = (uint8_t)(p->preset[t].sequence_pages ? p->preset[t].sequence_pages * 16U : 64U);
        fake_fm1.mono[t] = p->preset[t].controls.mono;
        fake_fm1.op_mute[t] = p->preset[t].controls.operators;
        fake_fm1.adsr_on[t] = p->preset[t].controls.enabled;
        memcpy(fake_fm1.adsr[t], p->preset[t].controls.envelope, 4);
        if (fake_fm1.type[t] == GROOVE_DX7) memcpy(fake_fm1.patch[t], p->preset[t].data, 156);
        else if (fake_fm1.type[t] == GROOVE_808) memcpy(fake_fm1.drum_tone, p->preset[t].data, sizeof fake_fm1.drum_tone);
        else memcpy(fake_fm1.tone[t], p->preset[t].data, GROOVE_TONE_PARAMS);
        fake_fm1.fx_sends[t][0] = p->preset[t].data[209] & 15U;
        fake_fm1.fx_sends[t][1] = p->preset[t].data[209] >> 4;
    }
    fake_fm1.revision++;
    return 0;
}

uint32_t fm1_millis(void) { return fake_fm1.now_ms; }
void fm1_control_request(void) {}
void fm1_controls_init(void) {}
void fm1_controls_read(struct fm1_controls *state)
{
    *state = fake_fm1.controls;
    memset(fake_fm1.controls.encoders, 0, sizeof fake_fm1.controls.encoders);
}
void fm1_led_set(unsigned key, int on)
{
    if (key < 64) fake_fm1.leds = on ? (fake_fm1.leds | (1ULL << key)) : (fake_fm1.leds & ~(1ULL << key));
}
void fm1_screen_init(void) {}
void fm1_screen_fill(unsigned x, unsigned y, unsigned w, unsigned h, uint16_t rgb565)
{
    for (unsigned j = y; j < y + h && j < 240; ++j)
        for (unsigned i = x; i < x + w && i < 240; ++i) fake_fm1.screen[j][i] = rgb565;
}
int fm1_screen_blit(unsigned x, unsigned y, unsigned w, unsigned h, const uint16_t *pixels, size_t count)
{
    if (x + w > 240 || y + h > 240 || count < (size_t)w * h) return -1;
    for (unsigned j = 0; j < h; ++j) memcpy(&fake_fm1.screen[y + j][x], pixels + j * w, w * sizeof *pixels);
    fake_fm1.blits++;
    return 0;
}
void fm1_ble_get_status(struct fm1_ble_status *status)
{
    memset(status, 0, sizeof *status);
    status->role = (uint8_t)fake_fm1.radio_role;
}
void fm1_bluetooth_get_status(struct fm1_bluetooth_status *status)
{
    memset(status, 0, sizeof *status);
    status->ready = 1;
    status->audio_connected = fake_fm1.bt_audio;
}
int fm1_ble_get_device(unsigned index, struct fm1_ble_device *device)
{
    (void)index;
    memset(device, 0, sizeof *device);
    return -1;
}
unsigned fm1_midi_ready_ports(void) { return fake_fm1.ready; }
int fm1_midi_send_port(unsigned port, const uint8_t *message, size_t bytes)
{
    if (port > 2 || !bytes || bytes > 3) return -1;
    if (!((fake_fm1.ready >> port) & 1U)) return -1;
    if (fake_fm1.sends >= FAKE_FM1_POSTS) return -2;
    fake_fm1.sent_link[fake_fm1.sends] = (uint8_t)port;
    memset(fake_fm1.sent[fake_fm1.sends], 0, 3);
    memcpy(fake_fm1.sent[fake_fm1.sends], message, bytes);
    fake_fm1.sends++;
    return 0;
}
int fm1_ble_scan(void) { return 0; }
int fm1_ble_connect(unsigned index) { (void)index; return 0; }
int fm1_ble_disconnect(void) { return 0; }

/* ---- Instrument API ----------------------------------------------------------------- */

unsigned groove_midi_input_channel(unsigned track) { return track == 7 ? 9U : track; }

void groove_get_view(unsigned track, unsigned step, struct groove_view *view)
{
    unsigned t = track & 7U;
    memset(view, 0, sizeof *view);
    view->volume = fake_fm1.volume[t];
    view->program = fake_fm1.program[t];
    view->muted = (uint8_t)((fake_fm1.muted >> t) & 1U);
    view->solo = (uint8_t)((fake_fm1.solo >> t) & 1U);
    view->audible = !view->muted && (!fake_fm1.solo || view->solo);
    view->playing = fake_fm1.playing;
    view->tempo = fake_fm1.tempo;
    view->sequence_length = fake_fm1.length[t];
    view->next_length = fake_fm1.length[t];
    view->type = fake_fm1.type[t];
    view->mono = fake_fm1.mono[t];
    view->clock_mode = fake_fm1.clock_mode;
    if (step < GROOVE_STEPS) view->step = fake_fm1.steps[t][step];
    for (unsigned s = 0; s < GROOVE_STEPS; ++s)
        if (fake_fm1.steps[t][s].drums || fake_fm1.steps[t][s].velocity)
            view->active_steps |= 1ULL << s;
}

unsigned groove_key_note(unsigned track, unsigned key, int octave)
{
    if (fake_fm1.type[track & 7U] == GROOVE_808) return groove_drum_note(key);
    return (unsigned)(53 + (int)key + 12 * octave);
}

int groove_master_update(unsigned adc)
{
    if (adc > 1023U || adc == fake_fm1.master_adc) return 0;
    fake_fm1.master_adc = adc;
    return 1;
}
uint32_t groove_master_state(void)
{
    unsigned lvl = (fake_fm1.master_adc * 127U + 511U) / 1023U;
    return fake_fm1.master_adc | (lvl << 16);
}

int groove_midi_local(const uint8_t *message, size_t bytes)
{
    if (mr_fm1_glue_local(message, bytes)) return 0;
    return groove_midi_local_direct(message, bytes);
}

int groove_midi_local_direct(const uint8_t *message, size_t bytes)
{
    if (fake_fm1.posts < FAKE_FM1_POSTS) {
        memset(fake_fm1.post[fake_fm1.posts], 0, 3);
        memcpy(fake_fm1.post[fake_fm1.posts], message, bytes > 3 ? 3 : bytes);
        fake_fm1.posts++;
    }
    if (bytes == 3 && (message[0] & 0xF0U) == 0xB0U && message[1] == 10U) {
        unsigned ch = message[0] & 0x0FU;
        for (unsigned t = 0; t < GROOVE_TRACKS; ++t)
            if (groove_midi_input_channel(t) == ch) fake_fm1.pan[t] = message[2];
    }
    if (bytes == 1 && message[0] == 0xFA) fake_fm1.playing = 1;
    if (bytes == 1 && message[0] == 0xFC) fake_fm1.playing = 0;
    return 0;
}

static uint8_t clamp_u8(int v, int lo, int hi) { return (uint8_t)(v < lo ? lo : v > hi ? hi : v); }

void groove_control_edit(unsigned track, int program_steps, int volume_steps, int cutoff_steps)
{
    unsigned t = track & 7U, type = fake_fm1.type[t];
    int count = type == GROOVE_DX7 ? 128 : type == GROOVE_PSG ? 4 : type == GROOVE_303 ? 2 : 1;
    if (program_steps) {
        fake_fm1.program[t] = (uint8_t)(((int)fake_fm1.program[t] + program_steps % count + count) % count);
        if (type == GROOVE_DX7) {
            for (unsigned op = 0; op < 6; ++op)
                fake_fm1.patch[t][(5U - op) * 21U + 16U] = 80;
        }
    }
    if (volume_steps) fake_fm1.volume[t] = clamp_u8((int)fake_fm1.volume[t] + volume_steps, 0, 127);
    if (cutoff_steps && type == GROOVE_303)
        fake_fm1.tone[t][0] = clamp_u8((int)fake_fm1.tone[t][0] + cutoff_steps, 0, 127);
    fake_fm1.edit_rev++;
}

void groove_mix_toggle(unsigned track, int solo)
{
    unsigned bit = 1U << (track & 7U);
    if (solo) { fake_fm1.solo ^= (uint8_t)bit; if (fake_fm1.solo & bit) fake_fm1.muted &= (uint8_t)~bit; }
    else { fake_fm1.muted ^= (uint8_t)bit; if (fake_fm1.muted & bit) fake_fm1.solo &= (uint8_t)~bit; }
}

void groove_edit_record(unsigned enabled, unsigned track, unsigned step)
{
    fake_fm1.record_track = enabled ? (int)track : -1;
    fake_fm1.record_cursor = step;
}
unsigned groove_edit_recording(void) { return fake_fm1.record_track >= 0; }
unsigned groove_edit_cursor(void) { return fake_fm1.record_cursor; }

int groove_edit_clear(unsigned track, unsigned step, unsigned scope)
{
    (void)step;
    memset(fake_fm1.steps[track & 7U], 0, sizeof fake_fm1.steps[0]);
    fake_fm1.cleared = (int)(track + 1U) * 10 + (int)scope;
    return 0;
}

unsigned groove_sequence_length(unsigned track) { return fake_fm1.length[track & 7U]; }
void groove_sequence_length_set(unsigned track, unsigned steps) { fake_fm1.length[track & 7U] = (uint8_t)steps; fake_fm1.edit_rev++; }
void groove_tempo_edit(int delta) { fake_fm1.tempo = (uint16_t)clamp_u8((int)fake_fm1.tempo + delta, 30, 250); fake_fm1.edit_rev++; }
int groove_tempo_tap(uint32_t now) { (void)now; return 120; }

static const uint8_t drum_notes_map[GROOVE_DRUMS] = {36, 38, 41, 45, 48, 37, 39, 56, 49, 46, 42};
unsigned groove_drum_note(unsigned drum) { return drum_notes_map[drum % GROOVE_DRUMS]; }
int groove_drum_index(unsigned note)
{
    for (unsigned i = 0; i < GROOVE_DRUMS; ++i)
        if (drum_notes_map[i] == note) return (int)i;
    return -1;
}
const char *groove_pad_name(unsigned track, unsigned pad)
{
    static const char *const names[GROOVE_DRUMS + 1] = {
        "KICK", "SNARE", "LOW TOM", "MID TOM", "HIGH TOM", "RIM",
        "CLAP", "COWBELL", "CYMBAL", "OPEN HAT", "CLOSED HAT", "KIT"
    };
    (void)track;
    return pad <= GROOVE_DRUMS ? names[pad] : "KIT";
}
const char *groove_pad_label(unsigned track, unsigned pad)
{
    static const char *const labels[GROOVE_DRUMS + 1] = {
        "BD", "SD", "LT", "MT", "HT", "RIM", "CLAP", "COW", "CYM", "OH", "CH", "KIT"
    };
    (void)track;
    return pad <= GROOVE_DRUMS ? labels[pad] : "";
}
uint64_t groove_drum_steps(unsigned track, unsigned drum)
{
    uint64_t m = 0;
    unsigned t = track & 7U;
    if (drum >= GROOVE_DRUMS) return 0;
    for (unsigned s = 0; s < GROOVE_STEPS; ++s)
        if ((fake_fm1.steps[t][s].drums >> drum) & 1U) m |= 1ULL << s;
    return m;
}
void groove_sequence_edit(unsigned track, unsigned step, unsigned note, unsigned velocity)
{
    unsigned t = track & 7U;
    if (step >= GROOVE_STEPS) return;
    if (fake_fm1.type[t] == GROOVE_808) {
        int d = groove_drum_index(note);
        if (d < 0) return;
        if (velocity) {
            fake_fm1.steps[t][step].drums |= (uint16_t)(1U << d);
            fake_fm1.steps[t][step].velocity = (uint8_t)velocity;
        } else {
            fake_fm1.steps[t][step].drums &= (uint16_t)~(1U << d);
            if (!fake_fm1.steps[t][step].drums) fake_fm1.steps[t][step].velocity = 0;
        }
    } else {
        fake_fm1.steps[t][step].note = (uint8_t)note;
        fake_fm1.steps[t][step].velocity = (uint8_t)velocity;
    }
    fake_fm1.edit_rev++;
}
void groove_sequence_read(unsigned track, unsigned first, struct groove_step *cells, unsigned count)
{
    unsigned t = track & 7U;
    for (unsigned i = 0; i < count && first + i < GROOVE_STEPS; ++i)
        cells[i] = fake_fm1.steps[t][first + i];
}
void groove_sequence_replace(unsigned track, unsigned first, const struct groove_step *cells, unsigned count)
{
    unsigned t = track & 7U;
    for (unsigned i = 0; i < count && first + i < GROOVE_STEPS; ++i)
        fake_fm1.steps[t][first + i] = cells[i];
}
unsigned groove_step_setting(unsigned track, unsigned step, unsigned setting)
{
    unsigned t = track & 7U;
    if (step >= GROOVE_STEPS) return 0;
    if (setting == 0) return fake_fm1.steps[t][step].velocity ? fake_fm1.steps[t][step].velocity : 100;
    if (setting == 2) return fake_fm1.step_prob[step];
    return 0;
}
int groove_step_setting_edit(unsigned track, unsigned step, unsigned setting, int delta)
{
    unsigned t = track & 7U;
    if (step >= GROOVE_STEPS) return -1;
    if (setting == 0) fake_fm1.steps[t][step].velocity = clamp_u8((int)groove_step_setting(t, step, 0) + delta, 1, 127);
    else if (setting == 2) fake_fm1.step_prob[step] = clamp_u8((int)fake_fm1.step_prob[step] + delta, 0, 7);
    return 0;
}
unsigned groove_sequence_setting(unsigned setting) { return setting < 3 ? fake_fm1.seq_settings[setting] : 0; }
void groove_sequence_setting_edit(unsigned setting, int delta)
{
    if (setting < 3) fake_fm1.seq_settings[setting] = clamp_u8((int)fake_fm1.seq_settings[setting] + delta, 0, setting == 0 ? 50 : 2);
}

int groove_project_info(unsigned slot, char name[13])
{
    if (slot >= GROOVE_PROJECT_SLOTS || !fake_slot_used[slot]) return GROOVE_PROJECT_EMPTY;
    memcpy(name, fake_slots[slot].name, 12);
    name[12] = 0;
    return 0;
}
unsigned groove_project_slot(void) { return fake_fm1.cur_slot; }
uint32_t groove_project_revision(void) { return fake_fm1.revision; }
int groove_project_load_slot(unsigned slot)
{
    if (slot >= GROOVE_PROJECT_SLOTS || !fake_slot_used[slot]) return GROOVE_PROJECT_EMPTY;
    fake_fm1.loaded = (int)slot + 1;
    fake_fm1.cur_slot = (uint8_t)slot;
    return groove_project_apply(&fake_slots[slot]);
}
int groove_project_save_slot(unsigned slot)
{
    if (slot >= GROOVE_PROJECT_SLOTS) return GROOVE_PROJECT_INVALID;
    groove_arrangement_capture(&fake_slots[slot]);
    fake_slot_used[slot] = 1;
    fake_fm1.saved = (int)slot + 1;
    fake_fm1.cur_slot = (uint8_t)slot;
    fake_fm1.revision++;
    return 0;
}
int groove_factory_load(unsigned index)
{
    uint32_t rev = fake_fm1.revision + 1U;
    fake_fm1_reboot();
    fake_fm1.revision = rev;
    fake_fm1.factory = (int)index + 1;
    return 0;
}

unsigned groove_clock_mode(void) { return fake_fm1.clock_mode; }
void groove_settings_clock(unsigned mode) { fake_fm1.clock_mode = (uint8_t)(mode != 0); }
unsigned groove_settings_radio_flags(void) { return fake_fm1.radio_flags; }
unsigned groove_settings_role_value(void) { return fake_fm1.radio_role; }
int groove_settings_radio(unsigned flags, unsigned role)
{
    fake_fm1.radio_flags = flags;
    fake_fm1.radio_role = role;
    return 0;
}
unsigned groove_midi_setting(unsigned track, unsigned parameter)
{
    return parameter == 0 ? fake_fm1.midi_mode[track & 7U] : 0;
}
void groove_settings_midi(unsigned track, unsigned parameter, int delta)
{
    if (parameter == 0) fake_fm1.midi_mode[track & 7U] = (uint8_t)(fake_fm1.midi_mode[track & 7U] + delta);
}

/* ---- Sound & Synthesis Editing ------------------------------------------------------ */

unsigned groove_source_type(unsigned track) { return fake_fm1.type[track & 7U]; }
int groove_source_set(unsigned track, unsigned type)
{
    if (track >= GROOVE_TRACKS || type >= GROOVE_SOURCES) return -1;
    fake_fm1.type[track] = (uint8_t)type;
    fake_fm1.program[track] = 0;
    fake_fm1.pan[track] = 64;
    return 0;
}
unsigned groove_pad_count(unsigned track) { return fake_fm1.type[track & 7U] == GROOVE_808 ? GROOVE_DRUMS : 0; }
unsigned groove_arp_enabled(unsigned track) { return fake_fm1.arp[track & 7U]; }
void groove_arp_set(unsigned track, unsigned enabled) { fake_fm1.arp[track & 7U] = (uint8_t)(enabled != 0); }

unsigned groove_tone_count(unsigned track, unsigned part)
{
    if (fake_fm1.type[track & 7U] == GROOVE_808) return part == GROOVE_DRUMS ? 3U : part < GROOVE_DRUMS ? 8U : 0U;
    return part == 0 ? 7U : 0U;
}
const fm1_param_t *groove_tone_parameter(unsigned track, unsigned part, unsigned parameter)
{
    if (fake_fm1.type[track & 7U] == GROOVE_808) {
        if (part == GROOVE_DRUMS) return parameter < 3 ? &fake_kit_params[parameter] : NULL;
        return (part < GROOVE_DRUMS && parameter < 8) ? &fake_drum_params[parameter] : NULL;
    }
    return (part == 0 && parameter < 7) ? &fake_synth_params[parameter] : NULL;
}
int groove_tone_copy(unsigned track, unsigned part, uint8_t values[GROOVE_TONE_PARAMS])
{
    memset(values, 0, GROOVE_TONE_PARAMS);
    if (fake_fm1.type[track & 7U] == GROOVE_808) {
        if (part > GROOVE_DRUMS) return -1;
        memcpy(values, fake_fm1.drum_tone[part], GROOVE_TONE_PARAMS);
        return 0;
    }
    memcpy(values, fake_fm1.tone[track & 7U], GROOVE_TONE_PARAMS);
    return 0;
}
void groove_tone_edit(unsigned track, unsigned part, unsigned parameter, int delta)
{
    const fm1_param_t *d = groove_tone_parameter(track, part, parameter);
    if (!d) return;
    fake_fm1.tone_part = (int)part;
    if (fake_fm1.type[track & 7U] == GROOVE_808) {
        fake_fm1.drum_tone[part][parameter] = clamp_u8((int)fake_fm1.drum_tone[part][parameter] + delta, 0, d->max);
    } else {
        fake_fm1.tone[track & 7U][parameter] = clamp_u8((int)fake_fm1.tone[track & 7U][parameter] + delta, 0, d->max);
    }
    fake_fm1.edit_rev++;
}

int groove_fm_copy(unsigned track, uint8_t patch[156], struct groove_fm_controls *controls)
{
    unsigned t = track & 7U;
    if (fake_fm1.type[t] != GROOVE_DX7) return -1;
    if (patch) memcpy(patch, fake_fm1.patch[t], 156);
    if (controls) {
        memset(controls, 0, sizeof *controls);
        memcpy(controls->envelope, fake_fm1.adsr[t], 4);
        controls->enabled = fake_fm1.adsr_on[t];
        controls->operators = fake_fm1.op_mute[t];
        controls->mono = fake_fm1.mono[t];
    }
    return 0;
}
void groove_fm_edit(unsigned track, unsigned parameter, int delta)
{
    unsigned t = track & 7U;
    if (parameter >= 145) return;
    int max = parameter == 134 ? 31 : parameter == 135 ? 7 : parameter == 144 ? 48 :
              (parameter < 126 && (parameter % 21) == 17) ? 1 : 99;
    fake_fm1.patch[t][parameter] = clamp_u8((int)fake_fm1.patch[t][parameter] + delta, 0, max);
    fake_fm1.edit_rev++;
}
void groove_adsr_edit(unsigned track, unsigned parameter, int delta)
{
    unsigned t = track & 7U;
    fake_fm1.adsr[t][parameter & 3U] = clamp_u8((int)fake_fm1.adsr[t][parameter & 3U] + delta, 0, 100);
    fake_fm1.adsr_on[t] = 1;
}
void groove_adsr_enable(unsigned track, int enabled) { fake_fm1.adsr_on[track & 7U] = (uint8_t)(enabled != 0); }
void groove_operator_toggle(unsigned track, unsigned op)
{
    if (op < 6) fake_fm1.op_mute[track & 7U] ^= (uint8_t)(1U << op);
}
void groove_mono_set(unsigned track, unsigned mono) { fake_fm1.mono[track & 7U] = (uint8_t)(mono != 0); }
void groove_lfo_copy(unsigned track, uint8_t values[4]) { memcpy(values, fake_fm1.lfo[track & 7U], 4); }
void groove_lfo_edit(unsigned track, unsigned parameter, int delta)
{
    unsigned t = track & 7U, p = parameter & 3U;
    fake_fm1.lfo[t][p] = clamp_u8((int)fake_fm1.lfo[t][p] + delta, 0, p < 2 ? 100 : p == 2 ? 1 : 3);
}
void groove_sends_get(unsigned track, uint8_t values[2]) { memcpy(values, fake_fm1.fx_sends[track & 7U], 2); }
void groove_sends_edit(unsigned track, unsigned parameter, int delta)
{
    unsigned t = track & 7U, p = parameter & 1U;
    fake_fm1.fx_sends[t][p] = clamp_u8((int)fake_fm1.fx_sends[t][p] + delta, 0, 15);
}
void groove_effects_get(uint8_t values[4]) { memcpy(values, fake_fm1.effects, 4); }
void groove_effects_edit(unsigned parameter, int delta)
{
    if (parameter == 4) {
        fake_fm1.effects[1] = delta > 0 ? GROOVE_DELAY_DEFAULT : 80;
    } else if (parameter < 4) {
        int max = parameter == 1 ? GROOVE_DELAY_FREE_LAST : 127;
        fake_fm1.effects[parameter] = clamp_u8((int)fake_fm1.effects[parameter] + delta, 0, max);
    }
    fake_fm1.edit_rev++;
}
