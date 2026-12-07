/*
 * gf_midi.h - One MIDI channel message to the engine's parts. Shared by the host adapter
 * (plug-ins) and the boards.
 */
#ifndef GF_MIDI_H
#define GF_MIDI_H

#include <stdbool.h>
#include <stdint.h>

#include "gf_engine.h"

/* Note on / off, CC, channel pressure, bend to part `part`. Velocity-0 note-ons are note-offs. */
void gf_midi_to_part(const synth_engine_t *eng, void *st, uint8_t part, uint8_t status, uint8_t d1, uint8_t d2);

/* A message (status byte first, len 1..3) to every part whose channel (0..15; 16 = off) matches. */
void gf_midi_dispatch(const synth_engine_t *eng, void *st, const uint8_t channel[GF_PARTS], const uint8_t *msg,
                      uint8_t len);

/*
 * The mixer by MIDI, for boards (no mixer panel; docs/midi.md). Controllers 102..107 are
 * undefined in the MIDI spec. On a part's channel (every part listening there):
 *   CC 102  Part on / off      (>= 64: enabled)
 *   CC 103  Solo               (>= 64: soloed)
 *   CC 104  Solo safe          (>= 64: safe)
 *   CC 106  Mute               (>= 64: muted)
 * On any channel:
 *   CC 105  UNSOLO / recall    (>= 64: a press; gf_solo_toggle, remembered in mem->solo)
 *   CC 107  UNMUTE / recall    (>= 64: a press; gf_mute_toggle, remembered in mem->mute)
 * Returns true if the message was one of these (it is then not for the engine). The plug-ins
 * don't use it: there the host owns the settings (buttons, automation).
 */
#define GF_CC_PART_ON 102
#define GF_CC_SOLO 103
#define GF_CC_SOLO_SAFE 104
#define GF_CC_UNSOLO 105
#define GF_CC_MUTE 106
#define GF_CC_UNMUTE 107

/* Scenes by MIDI (Octatrack-style crossfader + 16 slots, VST3 IMidiMapping + STM32 boards). */
#define GF_CC_SCENE_XFADE 48 /* 0..127 -> 0..100% Scene A <-> Scene B crossfader */
#define GF_CC_SCENE_A 108    /* 0..15  -> select Scene A slot (1..16) */
#define GF_CC_SCENE_B 109    /* 0..15  -> select Scene B slot (1..16) */
#define GF_CC_SCENE_SAVE 110 /* >= 64  -> copy Scene A -> Scene B */

typedef struct {
    uint16_t solo; /* what UNSOLO cleared */
    uint16_t mute; /* what UNMUTE cleared */
} gf_mix_memory_t;

bool gf_midi_mixer(const synth_engine_t *eng, void *st, const uint8_t channel[GF_PARTS], const uint8_t *msg,
                   uint8_t len, gf_mix_memory_t *mem);

#endif /* GF_MIDI_H */
