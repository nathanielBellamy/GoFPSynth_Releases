/*
 * fb_patches.h - Fuzz Buck's factory patches.
 *
 * A patch is one part's sound: a name and the per-part settings that differ from the
 * defaults. Loading one into a part resets the part's sound to the defaults first, but not
 * its mixer (level, pan, mute: fb_param_in_patch). "part.patch" remembers which one is
 * loaded, so the LCD can show its name. Append only: projects store the index.
 */
#ifndef FB_PATCHES_H
#define FB_PATCHES_H

#include <stdint.h>

#define FB_PATCH_COUNT 25

typedef struct {
    const char *key; /* fb_params key, e.g. "filter.cutoff" */
    float value;     /* plain */
} fb_kv_t;

typedef struct {
    const char *name; /* <= 16 chars, LCD style: "CYBER_FUZZ_01" */
    const fb_kv_t *values;
    uint8_t count;
} fb_patch_t;

extern const fb_patch_t fb_patches[FB_PATCH_COUNT];
extern const char *const fb_patch_names[FB_PATCH_COUNT];

/*
 * The plain value every per-part setting of the sound gets when patch `index` loads into a
 * part: calls set(ctx, key-descriptor, value) once per in-patch parameter (the defaults,
 * overridden by the patch). part.patch itself is set last. The caller turns these into
 * engine calls or host edits.
 */
struct gf_param;
void fb_patch_values(uint8_t index, void (*set)(void *ctx, const struct gf_param *p, float plain), void *ctx);

#endif /* FB_PATCHES_H */
