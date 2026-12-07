/*
 * fb_keymap.h - Preset-to-note locking (plan "To explore", S3b): the key map.
 *
 * Per part, an ordered list of zones. A zone matches a note range (one key, a split, the whole
 * keyboard), a velocity range and optionally a round-robin group, and points at a lock. At
 * note-on the first matching zone wins:
 *   - per-note lock     a zone with a one-key range
 *   - split / zone      a wider range
 *   - velocity layers   same notes, different velocity ranges
 *   - round-robin       zones in one group (1..15): a cursor per (part, group) advances each
 *                       note-on, in order or at random with no immediate repeat (the part's
 *                       own key-map rng: never shared)
 *   - layers            FB_ZONE_LAYER on a zone: matching continues, so one note-on starts
 *                       several voices. They come from the same pool (stealing as usual).
 * A lock is either a factory patch (the voice plays that patch) or a sparse list of
 * (setting, value) overrides on top of the part's live settings. Only voice-level settings
 * (GF_PF_VOICE) can be locked; part fx and the mixer stay with the part.
 *
 * Locks never add CPU per sample: a locked voice reads its settings through its own overlay,
 * refreshed at the control rate. A part with no zones plays exactly as before.
 *
 * Edit the key map between renders (it's the engine's state: the audio thread).
 */
#ifndef FB_KEYMAP_H
#define FB_KEYMAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gf_params.h"

#define FB_ZONES 32           /* per part */
#define FB_LOCKS 32           /* shared by every part */
#define FB_LOCK_OVERRIDES 12  /* settings one lock can change */
#define FB_KM_HITS 4          /* voices one note-on can start (layers) */
#define FB_RR_GROUPS 16

#define FB_ZONE_ON 0x01u
#define FB_ZONE_LAYER 0x02u   /* keep matching after this zone */
#define FB_ZONE_RR_RANDOM 0x04u /* its group picks at random (no immediate repeat), else in order */

enum { FB_LOCK_NONE = 0, FB_LOCK_OVERRIDES_KIND, FB_LOCK_PATCH };

typedef struct {
    uint8_t lo, hi;   /* notes, inclusive */
    uint8_t vlo, vhi; /* velocities 1..127, inclusive */
    uint8_t group;    /* 0 = none, 1..15 = round-robin group */
    uint8_t lock;     /* 1..FB_LOCKS = that lock; 0 = the part's own sound */
    uint8_t flags;
    uint8_t pad;
} fb_zone_t;

typedef struct {
    uint8_t kind;  /* FB_LOCK_* */
    uint8_t patch; /* FB_LOCK_PATCH: factory patch index */
    uint8_t count; /* FB_LOCK_OVERRIDES_KIND: used entries */
    uint8_t slot[FB_LOCK_OVERRIDES];
    float value[FB_LOCK_OVERRIDES]; /* plain */
} fb_lock_t;

typedef struct {
    fb_zone_t zone[GF_PARTS][FB_ZONES];
    uint8_t zones[GF_PARTS];
    fb_lock_t lock[FB_LOCKS];
    uint8_t rr[GF_PARTS][FB_RR_GROUPS]; /* round-robin cursors (last played) */
    uint32_t rng[GF_PARTS];
} fb_keymap_t;

/* The engine's key map (st = a fb_engine state). */
fb_keymap_t *fb_keymap(void *st);

void fb_keymap_init(fb_keymap_t *km);
/* Append a zone to a part (FB_ZONE_ON is set for you). Index, or -1 if the part is full. */
int fb_keymap_add_zone(fb_keymap_t *km, uint8_t part, fb_zone_t z);
void fb_keymap_clear_part(fb_keymap_t *km, uint8_t part);
/* A free lock (1..FB_LOCKS), set up as `kind`; 0 if the pool is full. */
uint8_t fb_keymap_new_lock(fb_keymap_t *km, uint8_t kind, uint8_t patch);
/* Set one override on a lock, by fb_params key (voice-level settings only). */
bool fb_keymap_set_override(fb_keymap_t *km, uint8_t lock, const char *key, float plain);

/* Which locks a note-on plays (0 = the part's sound). Advances round-robin cursors. Returns
 * the number of voices to start (0 = no zone matched: play the part's sound as usual). */
uint8_t fb_keymap_resolve(fb_keymap_t *km, uint8_t part, uint8_t note, uint8_t vel, uint8_t locks[FB_KM_HITS]);

/* Learn (plan: hold a key, touch a knob): the one-key zone for `note` on `part` (made if
 * missing, at the front so it wins) gets the override. False if zones or locks ran out. */
bool fb_keymap_learn(fb_keymap_t *km, uint8_t part, uint8_t note, const char *key, float plain);

/* Bytes, for presets and projects ("KM" + version, field by field). 0 = cap too small. */
size_t fb_keymap_write(const fb_keymap_t *km, uint8_t *buf, size_t cap);
bool fb_keymap_read(fb_keymap_t *km, const uint8_t *buf, size_t len);
#define FB_KEYMAP_MAX_BYTES (4 + GF_PARTS * (1 + FB_ZONES * 7) + FB_LOCKS * (3 + FB_LOCK_OVERRIDES * 5))

#endif /* FB_KEYMAP_H */
