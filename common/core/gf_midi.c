#include "gf_midi.h"

#include "gf_mix.h"

void gf_midi_to_part(const synth_engine_t *eng, void *st, uint8_t part, uint8_t status, uint8_t d1, uint8_t d2)
{
    status &= 0xF0;
    if (status == 0x90 && d2 == 0) status = 0x80;
    switch (status) {
    case 0x90: eng->note_on(st, part, d1, d2); break;
    case 0x80: eng->note_off(st, part, d1); break;
    case 0xB0: eng->cc(st, part, d1, d2); break;
    case 0xD0: eng->pressure(st, part, d1); break;
    case 0xE0: eng->bend(st, part, (int16_t)(((int)d2 << 7 | d1) - 8192)); break;
    default: break;
    }
}

void gf_midi_dispatch(const synth_engine_t *eng, void *st, const uint8_t channel[GF_PARTS], const uint8_t *msg,
                      uint8_t len)
{
    if (len < 1 || msg[0] < 0x80 || msg[0] >= 0xF0) return;
    uint8_t ch = msg[0] & 0x0F;
    uint8_t d1 = len > 1 ? msg[1] & 0x7F : 0, d2 = len > 2 ? msg[2] & 0x7F : 0;
    for (uint8_t p = 0; p < GF_PARTS; p++) {
        if (channel[p] == ch) gf_midi_to_part(eng, st, p, msg[0], d1, d2);
    }
}

static void set_toggle(const synth_engine_t *eng, void *st, const gf_param_t *p, uint8_t part, bool on)
{
    if (p) eng->set_param(st, (uint16_t)(p->id + part), on ? 1.f : 0.f);
}

bool gf_midi_mixer(const synth_engine_t *eng, void *st, const uint8_t channel[GF_PARTS], const uint8_t *msg,
                   uint8_t len, gf_mix_memory_t *mem)
{
    if (len < 3 || (msg[0] & 0xF0) != 0xB0) return false;
    uint8_t ch = msg[0] & 0x0F, ctrl = msg[1] & 0x7F;
    bool on = (msg[2] & 0x7F) >= 64;
    const char *key = ctrl == GF_CC_PART_ON     ? "part.on"
                      : ctrl == GF_CC_SOLO      ? "part.solo"
                      : ctrl == GF_CC_SOLO_SAFE ? "part.safe"
                      : ctrl == GF_CC_MUTE      ? "part.mute"
                                                : NULL;
    if (key) {
        const gf_param_t *p = gf_param_by_key(eng->params, key);
        for (uint8_t part = 0; part < GF_PARTS; part++)
            if (channel[part] == ch) set_toggle(eng, st, p, part, on);
        return true;
    }
    if (ctrl != GF_CC_UNSOLO && ctrl != GF_CC_UNMUTE) return false;
    if (!on) return true; /* the button's release */
    bool solo = ctrl == GF_CC_UNSOLO;
    const gf_param_t *p = gf_param_by_key(eng->params, solo ? "part.solo" : "part.mute");
    if (!p) return true;
    uint16_t now = 0;
    for (uint8_t part = 0; part < GF_PARTS; part++)
        now = gf_solo_set(now, part, eng->get_param(st, (uint16_t)(p->id + part)) >= 0.5f);
    uint16_t want = gf_mask_toggle(now, solo ? &mem->solo : &mem->mute);
    for (uint8_t part = 0; part < GF_PARTS; part++) set_toggle(eng, st, p, part, (want >> part) & 1u);
    return true;
}
