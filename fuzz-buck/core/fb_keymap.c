#include "fb_keymap.h"

#include <string.h>

#include "fb_engine.h"
#include "fb_patches.h"
#include "gf_dsp.h"

void fb_keymap_init(fb_keymap_t *km)
{
    memset(km, 0, sizeof *km);
    for (int p = 0; p < GF_PARTS; p++) km->rng[p] = gf_seed(0x300u + (uint32_t)p);
}

int fb_keymap_add_zone(fb_keymap_t *km, uint8_t part, fb_zone_t z)
{
    if (part >= GF_PARTS || km->zones[part] >= FB_ZONES) return -1;
    z.flags |= FB_ZONE_ON;
    if (z.vlo == 0 && z.vhi == 0) z.vhi = 127;
    if (z.group >= FB_RR_GROUPS) z.group = 0;
    if (z.lock > FB_LOCKS) z.lock = 0;
    km->zone[part][km->zones[part]] = z;
    return km->zones[part]++;
}

void fb_keymap_clear_part(fb_keymap_t *km, uint8_t part)
{
    if (part >= GF_PARTS) return;
    km->zones[part] = 0;
    memset(km->zone[part], 0, sizeof km->zone[part]);
    memset(km->rr[part], 0, sizeof km->rr[part]);
}

uint8_t fb_keymap_new_lock(fb_keymap_t *km, uint8_t kind, uint8_t patch)
{
    for (uint8_t i = 0; i < FB_LOCKS; i++) {
        if (km->lock[i].kind == FB_LOCK_NONE) {
            memset(&km->lock[i], 0, sizeof km->lock[i]);
            km->lock[i].kind = kind;
            km->lock[i].patch = patch < FB_PATCH_COUNT ? patch : 0;
            return (uint8_t)(i + 1);
        }
    }
    return 0;
}

bool fb_keymap_set_override(fb_keymap_t *km, uint8_t lock, const char *key, float plain)
{
    const gf_param_t *p = gf_param_by_key(&fb_params, key);
    if (!p || !(p->flags & GF_PF_VOICE) || lock == 0 || lock > FB_LOCKS) return false;
    fb_lock_t *l = &km->lock[lock - 1];
    if (l->kind != FB_LOCK_OVERRIDES_KIND) return false;
    for (uint8_t i = 0; i < l->count; i++) {
        if (l->slot[i] == p->slot) {
            l->value[i] = gf_param_clamp(p, plain);
            return true;
        }
    }
    if (l->count >= FB_LOCK_OVERRIDES) return false;
    l->slot[l->count] = (uint8_t)p->slot;
    l->value[l->count++] = gf_param_clamp(p, plain);
    return true;
}

static bool matches(const fb_zone_t *z, uint8_t note, uint8_t vel)
{
    return (z->flags & FB_ZONE_ON) && note >= z->lo && note <= z->hi && vel >= z->vlo && vel <= z->vhi;
}

/* Zone i matched and is in a group: pick the group's next member (among the zones that match). */
static const fb_zone_t *round_robin(fb_keymap_t *km, uint8_t part, const fb_zone_t *first, uint8_t note, uint8_t vel)
{
    uint8_t g = first->group, idx[FB_ZONES], n = 0;
    for (uint8_t i = 0; i < km->zones[part]; i++) {
        const fb_zone_t *z = &km->zone[part][i];
        if (z->group == g && matches(z, note, vel)) idx[n++] = i;
    }
    if (n <= 1) return first;
    uint8_t last = km->rr[part][g]; /* 1 + member last played, 0 = none */
    uint8_t pick;
    if (first->flags & FB_ZONE_RR_RANDOM) {
        pick = (uint8_t)(gf_rng_next(&km->rng[part]) % n);
        if (last && idx[pick] == last - 1) pick = (uint8_t)((pick + 1 + gf_rng_next(&km->rng[part]) % (n - 1)) % n);
    } else {
        pick = 0;
        for (uint8_t k = 0; k < n; k++) {
            if (last && idx[k] == last - 1) pick = (uint8_t)((k + 1) % n);
        }
    }
    km->rr[part][g] = (uint8_t)(idx[pick] + 1);
    return &km->zone[part][idx[pick]];
}

uint8_t fb_keymap_resolve(fb_keymap_t *km, uint8_t part, uint8_t note, uint8_t vel, uint8_t locks[FB_KM_HITS])
{
    if (part >= GF_PARTS) return 0;
    uint8_t hits = 0;
    bool groups_done[FB_RR_GROUPS] = {false};
    for (uint8_t i = 0; i < km->zones[part] && hits < FB_KM_HITS; i++) {
        const fb_zone_t *z = &km->zone[part][i];
        if (!matches(z, note, vel)) continue;
        if (z->group) {
            if (groups_done[z->group]) continue; /* one member per group per note */
            groups_done[z->group] = true;
            z = round_robin(km, part, z, note, vel);
        }
        locks[hits++] = z->lock;
        if (!(km->zone[part][i].flags & FB_ZONE_LAYER)) break;
    }
    return hits;
}

bool fb_keymap_learn(fb_keymap_t *km, uint8_t part, uint8_t note, const char *key, float plain)
{
    if (part >= GF_PARTS || note > 127) return false;
    for (uint8_t i = 0; i < km->zones[part]; i++) {
        fb_zone_t *z = &km->zone[part][i];
        if (z->lo == note && z->hi == note && z->vlo <= 1 && z->vhi == 127 && !z->group && z->lock &&
            km->lock[z->lock - 1].kind == FB_LOCK_OVERRIDES_KIND)
            return fb_keymap_set_override(km, z->lock, key, plain);
    }
    if (km->zones[part] >= FB_ZONES) return false;
    uint8_t lock = fb_keymap_new_lock(km, FB_LOCK_OVERRIDES_KIND, 0);
    if (!lock) return false;
    if (!fb_keymap_set_override(km, lock, key, plain)) {
        km->lock[lock - 1].kind = FB_LOCK_NONE;
        return false;
    }
    /* at the front: a learned key wins over wider zones */
    memmove(&km->zone[part][1], &km->zone[part][0], sizeof(fb_zone_t) * km->zones[part]);
    km->zone[part][0] = (fb_zone_t){note, note, 1, 127, 0, lock, FB_ZONE_ON, 0};
    km->zones[part]++;
    return true;
}

/* ---- bytes ---- */

size_t fb_keymap_write(const fb_keymap_t *km, uint8_t *buf, size_t cap)
{
    size_t o = 0;
#define PUT(v)                       \
    do {                             \
        if (o >= cap) return 0;      \
        buf[o++] = (uint8_t)(v);     \
    } while (0)
    PUT('K');
    PUT('M');
    PUT(1);
    PUT(GF_PARTS);
    for (int p = 0; p < GF_PARTS; p++) {
        PUT(km->zones[p]);
        for (int i = 0; i < km->zones[p]; i++) {
            const fb_zone_t *z = &km->zone[p][i];
            PUT(z->lo);
            PUT(z->hi);
            PUT(z->vlo);
            PUT(z->vhi);
            PUT(z->group);
            PUT(z->lock);
            PUT(z->flags);
        }
    }
    for (int i = 0; i < FB_LOCKS; i++) {
        const fb_lock_t *l = &km->lock[i];
        PUT(l->kind);
        PUT(l->patch);
        PUT(l->count);
        for (int k = 0; k < l->count; k++) {
            PUT(l->slot[k]);
            uint32_t u;
            memcpy(&u, &l->value[k], 4);
            PUT(u);
            PUT(u >> 8);
            PUT(u >> 16);
            PUT(u >> 24);
        }
    }
#undef PUT
    return o;
}

bool fb_keymap_read(fb_keymap_t *km, const uint8_t *buf, size_t len)
{
    size_t o = 0;
    fb_keymap_t next;
    fb_keymap_init(&next);
#define GET(dst)                     \
    do {                             \
        if (o >= len) return false;  \
        (dst) = buf[o++];            \
    } while (0)
    uint8_t k0, k1, ver, parts;
    GET(k0);
    GET(k1);
    GET(ver);
    GET(parts);
    if (k0 != 'K' || k1 != 'M' || ver < 1 || parts > GF_PARTS) return false;
    for (int p = 0; p < parts; p++) {
        uint8_t n;
        GET(n);
        if (n > FB_ZONES) return false;
        next.zones[p] = n;
        for (int i = 0; i < n; i++) {
            fb_zone_t *z = &next.zone[p][i];
            GET(z->lo);
            GET(z->hi);
            GET(z->vlo);
            GET(z->vhi);
            GET(z->group);
            GET(z->lock);
            GET(z->flags);
            if (z->group >= FB_RR_GROUPS || z->lock > FB_LOCKS) return false;
        }
    }
    for (int i = 0; i < FB_LOCKS; i++) {
        fb_lock_t *l = &next.lock[i];
        GET(l->kind);
        GET(l->patch);
        GET(l->count);
        if (l->count > FB_LOCK_OVERRIDES || l->patch >= FB_PATCH_COUNT) return false;
        for (int k = 0; k < l->count; k++) {
            uint8_t b[4];
            GET(l->slot[k]);
            GET(b[0]);
            GET(b[1]);
            GET(b[2]);
            GET(b[3]);
            uint32_t u = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
            memcpy(&l->value[k], &u, 4);
            if (l->slot[k] >= FB_NP || !(l->value[k] == l->value[k])) return false;
        }
    }
#undef GET
    *km = next;
    return true;
}
