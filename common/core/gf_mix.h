/*
 * gf_mix.h - A multitimbral synth's mixer rules for its parts: enable, mute, solo, solo safe.
 *
 *   - a disabled part ("part.on" off) is off: no voices, no processing, notes ignored;
 *   - a soloed part is heard, even if it's muted (solo wins over mute: user, 2026-11-24);
 *   - while any part is soloed, only soloed parts and unmuted solo-safe parts are heard; any
 *     number can be soloed; with nothing soloed, every enabled, unmuted part is heard.
 *
 * Every family engine has "part.on", "part.mute", "part.solo" and "part.safe" (per-part toggles,
 * mixer settings: not in patches) and applies them with these, at its part gain. Muted and
 * soloed-out parts still play their voices at gain 0, so un-muting / un-soloing brings held notes
 * straight back; a disabled part plays nothing. test_conformance.c checks every engine.
 *
 * UNSOLO and UNMUTE (buttons, a board's CCs) toggle: each clears its solos / mutes and remembers
 * them, and the next press with none set brings them back (gf_solo_toggle, gf_mute_toggle).
 *
 * C11, header-only, no heap, no hardware.
 */
#ifndef GF_MIX_H
#define GF_MIX_H

#include <stdbool.h>
#include <stdint.h>

#include "gf_params.h"

/* The mask (bit p = Part p + 1) with `part` set or cleared. */
static inline uint16_t gf_solo_set(uint16_t mask, uint8_t part, bool on)
{
    uint16_t bit = (uint16_t)(1u << (part & (GF_PARTS - 1)));
    return on ? (uint16_t)(mask | bit) : (uint16_t)(mask & ~bit);
}

/* Is `part` heard, given its enable / mute / solo-safe and every part's solo? */
static inline bool gf_part_audible(bool on, bool mute, bool safe, uint16_t solo, uint8_t part)
{
    if (!on) return false;
    if ((solo >> part) & 1u) return true; /* solo wins over mute */
    return !mute && (solo == 0 || safe);
}

/* UNSOLO / UNMUTE pressed: the mask to set. Any set: clear them (remembered in *memory). None
 * set: bring the remembered ones back. */
static inline uint16_t gf_mask_toggle(uint16_t mask, uint16_t *memory)
{
    if (mask) {
        *memory = mask;
        return 0;
    }
    return *memory;
}
static inline uint16_t gf_solo_toggle(uint16_t solo, uint16_t *memory) { return gf_mask_toggle(solo, memory); }
static inline uint16_t gf_mute_toggle(uint16_t mute, uint16_t *memory) { return gf_mask_toggle(mute, memory); }

#endif /* GF_MIX_H */
