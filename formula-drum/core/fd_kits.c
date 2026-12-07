/*
 * fd_kits.c - Formula Drum's factory content: track sounds ("part.patch": a track's 4 voices and
 * its own settings) and kits (16 sounds, a mix, tempo and swing, patterns). Kits are named after
 * circuits. Patterns are written as step strings:
 *   X accent   x hit   o ghost   r roll (3 hits)   f fill only   ? 50 %   2 every 2nd loop   . rest
 */
#include <string.h>

#include "fd_engine.h"

typedef struct {
    const char *key;
    float value;
} kv_t;
typedef struct {
    const kv_t *values;
    uint8_t count;
} sound_t;

#define SOUND(...) {(const kv_t[]){__VA_ARGS__}, (uint8_t)(sizeof((const kv_t[]){__VA_ARGS__}) / sizeof(kv_t))}

/* models, for readability */
#define BOOM FD_BOOM
#define SNAP FD_SNAP
#define CLAP FD_CLAP
#define METAL FD_METAL
#define MODAL FD_MODAL
#define TUBE FD_TUBE
#define FM FD_FM
#define GRIT FD_GRIT
#define SUB FD_SUB

const char *const fd_sound_names[FD_SOUND_COUNT] = {
    "INIT",       "808_BOOM",    "PUNCH_KICK",  "DIST_KICK",   "SUB_808",     "SNARE_ANALOG", "SNARE_TIGHT", "CLAP_808",
    "CLAP_WIDE",  "HAT_CLOSED",  "HAT_OPEN",    "RIDE",        "CRASH",       "RIM_WOOD",     "COWBELL",     "TOM_LOW",
    "TOM_MID",    "TOM_HIGH",    "CONGA",       "BONGO",       "SHAKER",      "CLAVE",        "FM_ZAP",      "FM_BELL",
    "GLITCH_BURST", "NOISE_HAT", "METAL_HIT",   "GLASS_PERC",  "TUBE_PLUCK",  "ACID_SUB",     "IND_SNARE",   "SWELL_CYMBAL"};

static const sound_t k_sounds[FD_SOUND_COUNT] = {
    /* INIT */ SOUND({"v1.model", BOOM}),
    /* 808_BOOM */
    SOUND({"v1.model", BOOM}, {"v1.tune", -2}, {"v1.decay", 1.4f}, {"v1.sweep", 14}, {"v1.sweep.time", 0.05f},
          {"v1.color", 0.85f}, {"v1.snap", 0.35f}, {"v1.tone", 0.4f}, {"v1.drive", 0.15f}, {"track.punch", 0.3f}),
    /* PUNCH_KICK */
    SOUND({"v1.model", BOOM}, {"v1.tune", 2}, {"v1.decay", 0.38f}, {"v1.sweep", 24}, {"v1.sweep.time", 0.025f},
          {"v1.color", 0.2f}, {"v1.snap", 0.7f}, {"v1.tone", 0.7f}, {"v1.drive", 0.35f}, {"v2.on", 1}, {"v2.model", GRIT},
          {"v2.decay", 0.03f}, {"v2.tone", 0.9f}, {"v2.color", 1}, {"v2.level", -14}, {"v2.snap", 0}, {"track.punch", 0.5f}),
    /* DIST_KICK */
    SOUND({"v1.model", BOOM}, {"v1.decay", 0.6f}, {"v1.sweep", 30}, {"v1.sweep.time", 0.03f}, {"v1.color", 0.5f},
          {"v1.drive", 0.9f}, {"v1.snap", 0.6f}, {"v2.on", 1}, {"v2.model", GRIT}, {"v2.decay", 0.15f}, {"v2.color", 0.6f},
          {"v2.snap", 0.4f}, {"v2.level", -9}, {"track.vintage", 0.4f}, {"comp.ratio", 4}, {"comp.threshold", -18},
          {"comp.makeup", 4}),
    /* SUB_808 */
    SOUND({"v1.model", SUB}, {"v1.decay", 2.2f}, {"v1.sweep", 5}, {"v1.sweep.time", 0.06f}, {"v1.color", 0.2f},
          {"v1.drive", 0.3f}, {"v1.tone", 0.2f}),
    /* SNARE_ANALOG */
    SOUND({"v1.model", SNAP}, {"v1.decay", 0.26f}, {"v1.color", 0.55f}, {"v1.tone", 0.55f}, {"v1.snap", 0.5f},
          {"v1.sweep", 7}, {"v1.sweep.time", 0.02f}, {"track.reverb", 0.12f}),
    /* SNARE_TIGHT */
    SOUND({"v1.model", SNAP}, {"v1.decay", 0.14f}, {"v1.color", 0.7f}, {"v1.tone", 0.75f}, {"v1.snap", 0.8f},
          {"v1.drive", 0.3f}, {"v1.tune", 3}, {"v2.on", 1}, {"v2.model", CLAP}, {"v2.decay", 0.1f}, {"v2.level", -10}),
    /* CLAP_808 */
    SOUND({"v1.model", CLAP}, {"v1.decay", 0.3f}, {"v1.tone", 0.45f}, {"v1.color", 0.45f}, {"v1.snap", 0.3f},
          {"track.reverb", 0.2f}),
    /* CLAP_WIDE */
    SOUND({"v1.model", CLAP}, {"v1.decay", 0.5f}, {"v1.color", 0.8f}, {"v1.snap", 0.8f}, {"v1.tone", 0.55f},
          {"v1.pan", -0.5f}, {"v2.on", 1}, {"v2.model", CLAP}, {"v2.tune", 5}, {"v2.pan", 0.5f}, {"v2.level", -4},
          {"v2.decay", 0.45f}, {"track.reverb", 0.3f}, {"track.reverb.size", 0.7f}),
    /* HAT_CLOSED */
    SOUND({"v1.model", METAL}, {"v1.decay", 0.06f}, {"v1.tone", 0.7f}, {"v1.color", 0.2f}, {"v1.snap", 0.3f},
          {"v1.sweep", 0}, {"track.choke", 1}),
    /* HAT_OPEN */
    SOUND({"v1.model", METAL}, {"v1.decay", 0.45f}, {"v1.tone", 0.65f}, {"v1.color", 0.25f}, {"v1.sweep", 0},
          {"track.choke", 1}),
    /* RIDE */
    SOUND({"v1.model", METAL}, {"v1.tune", -5}, {"v1.decay", 2.2f}, {"v1.tone", 0.4f}, {"v1.color", 0.45f},
          {"v1.sweep", 0}, {"v2.on", 1}, {"v2.model", MODAL}, {"v2.color", 1}, {"v2.tune", 24}, {"v2.decay", 1.5f},
          {"v2.level", -14}, {"v2.sweep", 0}),
    /* CRASH */
    SOUND({"v1.model", METAL}, {"v1.decay", 3}, {"v1.color", 0.8f}, {"v1.tone", 0.5f}, {"v1.snap", 0.6f}, {"v1.sweep", 0},
          {"track.reverb", 0.25f}),
    /* RIM_WOOD */
    SOUND({"v1.model", MODAL}, {"v1.color", 0}, {"v1.tune", 14}, {"v1.decay", 0.08f}, {"v1.tone", 0.8f}, {"v1.snap", 0.1f},
          {"v1.sweep", 0}),
    /* COWBELL */
    SOUND({"v1.model", MODAL}, {"v1.color", 0.67f}, {"v1.tune", 19}, {"v1.decay", 0.35f}, {"v1.tone", 0.6f},
          {"v1.snap", 0.05f}, {"v1.sweep", 0}, {"v1.filter", FD_FILTER_BP}, {"v1.cutoff", 1400}, {"v1.reso", 0.3f}),
    /* TOM_LOW */
    SOUND({"v1.model", MODAL}, {"v1.color", 0.33f}, {"v1.tune", -5}, {"v1.decay", 0.6f}, {"v1.tone", 0.4f},
          {"v1.snap", 0.3f}, {"v1.sweep", 5}, {"v1.sweep.time", 0.1f}, {"v2.on", 1}, {"v2.model", BOOM}, {"v2.tune", 7},
          {"v2.decay", 0.5f}, {"v2.sweep", 7}, {"v2.level", -6}, {"v2.color", 0.6f}),
    /* TOM_MID */
    SOUND({"v1.model", MODAL}, {"v1.color", 0.33f}, {"v1.tune", 2}, {"v1.decay", 0.5f}, {"v1.tone", 0.45f},
          {"v1.snap", 0.3f}, {"v1.sweep", 5}, {"v1.sweep.time", 0.08f}, {"v2.on", 1}, {"v2.model", BOOM}, {"v2.tune", 14},
          {"v2.decay", 0.4f}, {"v2.sweep", 7}, {"v2.level", -6}, {"v2.color", 0.6f}),
    /* TOM_HIGH */
    SOUND({"v1.model", MODAL}, {"v1.color", 0.33f}, {"v1.tune", 8}, {"v1.decay", 0.4f}, {"v1.tone", 0.5f},
          {"v1.snap", 0.3f}, {"v1.sweep", 5}, {"v1.sweep.time", 0.06f}, {"v2.on", 1}, {"v2.model", BOOM}, {"v2.tune", 20},
          {"v2.decay", 0.3f}, {"v2.sweep", 7}, {"v2.level", -6}, {"v2.color", 0.6f}),
    /* CONGA */
    SOUND({"v1.model", TUBE}, {"v1.tune", 17}, {"v1.decay", 0.35f}, {"v1.color", 0.5f}, {"v1.snap", 0.4f},
          {"v1.tone", 0.4f}, {"v1.sweep", 3}, {"v1.sweep.time", 0.03f}),
    /* BONGO */
    SOUND({"v1.model", TUBE}, {"v1.tune", 24}, {"v1.decay", 0.2f}, {"v1.color", 0.4f}, {"v1.snap", 0.5f},
          {"v1.sweep", 2}),
    /* SHAKER */
    SOUND({"v1.model", GRIT}, {"v1.color", 1}, {"v1.tone", 1}, {"v1.drive", 0}, {"v1.decay", 0.09f}, {"v1.attack", 0.015f},
          {"v1.snap", 0}, {"v1.sweep", 0}, {"v1.filter", FD_FILTER_HP}, {"v1.cutoff", 5000}, {"v1.level", -4}),
    /* CLAVE */
    SOUND({"v1.model", MODAL}, {"v1.color", 0.1f}, {"v1.tune", 31}, {"v1.decay", 0.12f}, {"v1.tone", 0.9f}, {"v1.sweep", 0},
          {"v1.snap", 0}),
    /* FM_ZAP */
    SOUND({"v1.model", FM}, {"v1.color", 0.5f}, {"v1.tone", 1}, {"v1.snap", 0.8f}, {"v1.sweep", 36},
          {"v1.sweep.time", 0.03f}, {"v1.decay", 0.25f}),
    /* FM_BELL */
    SOUND({"v1.model", FM}, {"v1.color", 0.66f}, {"v1.tone", 0.6f}, {"v1.snap", 0.2f}, {"v1.decay", 1.2f},
          {"v1.tune", 24}, {"v1.sweep", 0}, {"v1.delay", 0.25f}),
    /* GLITCH_BURST */
    SOUND({"v1.model", GRIT}, {"v1.color", 0.5f}, {"v1.tone", 0.3f}, {"v1.snap", 0.9f}, {"v1.drive", 0.7f},
          {"v1.decay", 0.4f}, {"v1.sweep", 18}),
    /* NOISE_HAT */
    SOUND({"v1.model", GRIT}, {"v1.color", 1}, {"v1.tone", 1}, {"v1.decay", 0.05f}, {"v1.drive", 0.2f}, {"v1.snap", 0},
          {"v1.sweep", 0}, {"v1.filter", FD_FILTER_HP}, {"v1.cutoff", 8000}, {"track.choke", 1}),
    /* METAL_HIT */
    SOUND({"v1.model", MODAL}, {"v1.color", 0.67f}, {"v1.tune", 12}, {"v1.decay", 0.8f}, {"v1.tone", 0.7f},
          {"v1.snap", 0.3f}, {"v1.sweep", 0}, {"v2.on", 1}, {"v2.model", GRIT}, {"v2.decay", 0.1f}, {"v2.level", -10}),
    /* GLASS_PERC */
    SOUND({"v1.model", MODAL}, {"v1.color", 1}, {"v1.tune", 19}, {"v1.decay", 0.6f}, {"v1.tone", 0.8f}, {"v1.sweep", 0},
          {"v1.reverb", 0.2f}),
    /* TUBE_PLUCK */
    SOUND({"v1.model", TUBE}, {"v1.tune", 12}, {"v1.decay", 0.8f}, {"v1.color", 0.3f}, {"v1.snap", 0.3f},
          {"v1.tone", 0.6f}, {"v1.sweep", 0}),
    /* ACID_SUB */
    SOUND({"v1.model", SUB}, {"v1.color", 0.8f}, {"v1.tone", 0.4f}, {"v1.drive", 0.6f}, {"v1.decay", 0.5f},
          {"v1.sweep", 12}, {"v1.sweep.time", 0.05f}, {"v1.filter", FD_FILTER_LP}, {"v1.cutoff", 1200}, {"v1.reso", 0.6f}),
    /* IND_SNARE */
    SOUND({"v1.model", SNAP}, {"v1.drive", 0.8f}, {"v1.color", 0.8f}, {"v1.decay", 0.3f}, {"v1.snap", 0.7f},
          {"v2.on", 1}, {"v2.model", GRIT}, {"v2.snap", 0.7f}, {"v2.decay", 0.2f}, {"v2.level", -6},
          {"track.vintage", 0.5f}),
    /* SWELL_CYMBAL */
    SOUND({"v1.model", METAL}, {"v1.attack", 0.1f}, {"v1.decay", 0.4f}, {"v1.color", 0.9f}, {"v1.sweep", 0},
          {"track.reverb", 0.5f}, {"track.reverb.size", 0.8f}),
};

bool fd_sound_valid(uint8_t index)
{
    if (index >= FD_SOUND_COUNT) return false;
    const sound_t *s = &k_sounds[index];
    for (uint8_t i = 0; i < s->count; i++) {
        const gf_param_t *p = gf_param_by_key(&fd_params, s->values[i].key);
        if (!p || !fd_param_in_sound(p) || s->values[i].value < p->min || s->values[i].value > p->max) return false;
    }
    return true;
}

void fd_sound_values(uint8_t index, void (*set)(void *ctx, const struct gf_param *p, float plain), void *ctx)
{
    if (index >= FD_SOUND_COUNT) return;
    for (size_t i = 0; i < fd_params.count; i++) { /* everything a sound has, back to default */
        const gf_param_t *p = &fd_params.params[i];
        if (fd_param_in_sound(p)) set(ctx, p, p->def);
    }
    const sound_t *s = &k_sounds[index];
    for (uint8_t i = 0; i < s->count; i++) {
        const gf_param_t *p = gf_param_by_key(&fd_params, s->values[i].key);
        if (p) set(ctx, p, s->values[i].value);
    }
}

/* ---- kits ------------------------------------------------------------------------------------ */
enum {
    S_INIT, S_808, S_PUNCH, S_DIST, S_SUB, S_SNARE, S_TIGHT, S_CLAP, S_CLAPW, S_CH, S_OH, S_RIDE, S_CRASH, S_RIM, S_COW,
    S_TOML, S_TOMM, S_TOMH, S_CONGA, S_BONGO, S_SHAKER, S_CLAVE, S_ZAP, S_BELL, S_GLITCH, S_NHAT, S_METAL, S_GLASS,
    S_PLUCK, S_ACID, S_INDSN, S_SWELL
};

typedef struct {
    uint8_t pat, track;
    const char *steps;
} row_t;
typedef struct {
    uint8_t pat, track, pulses, length, rotate;
    int8_t density;
    uint8_t variation;
} gen_t;
typedef struct {
    float bpm, swing, comp, drive;
    uint8_t sounds[FD_TRACKS];
    float level[FD_TRACKS];
    const row_t *rows;
    const gen_t *gens;
    uint8_t chain_len;
    uint8_t chain[4];
} kit_t;

const char *const fd_kit_names[FD_KIT_COUNT] = {"SUZUKA_90",   "MONZA_GP",    "SPA_RAIN",   "IMOLA_DUSK",
                                                "NURBURG_IND", "MONACO_GLAM", "SILVER_808", "INTERLAGOS"};

/* track order: kick, snare, closed hat, open hat, clap, toms x3, crash, ride, rim, cowbell, shaker, conga, perc, bass */
static const row_t k_suzuka[] = {
    {0, 0, "X...x...X...x..."}, {0, 1, "....X.......X..."}, {0, 2, "x.x.x.x.x.x.x.xo"}, {0, 3, "..x...x...x...x."},
    {0, 4, "....x.......x..f"}, {0, 10, "...o..o....o..o."}, {0, 12, "..o...o...o...o."}, {0, 15, "x.....x...x....."},
    {1, 0, "X...x...X...x.o."}, {1, 1, "....X.......X.o."}, {1, 2, "xxxoxxxoxxxoxxxr"}, {1, 3, "..x...x...x...x."},
    {1, 4, "....x.......x..x"}, {1, 8, "X..............."}, {1, 13, "..x..x....x..x.."}, {1, 15, "x..x..x...x..x.."},
    {1, 14, "........f.f.r.rr"},
    {2, 0, "X.......X......."}, {2, 9, "x.x.x.x.x.x.x.x."}, {2, 15, "x...............x..............."},
    {2, 5, "............rxxX"}, {2, 6, "........ooxx...."}, {2, 7, "....xx.........."},
    {0xFF, 0, NULL}};
static const gen_t k_suzuka_gen[] = {{3, 0, 4, 16, 0, 0, 10}, {3, 2, 11, 16, 2, 20, 30}, {3, 13, 5, 16, 3, 0, 40},
                                     {3, 1, 2, 16, 4, 0, 0},  {0xFF, 0, 0, 0, 0, 0, 0}};

static const row_t k_monza[] = {
    {0, 0, "X...X...X...X..."}, {0, 1, "....x.......x..."}, {0, 2, "..x...x...x...x."}, {0, 3, "..o...o...o...o."},
    {0, 4, "....X.......X..."}, {0, 14, "..x.....x..x...."}, {0, 15, "..x...x...x...xx"},
    {1, 0, "X...X...X...X.o."}, {1, 1, "....x.......x.r."}, {1, 2, "xxxxxxxxxxxxxxxx"}, {1, 4, "....X.......X..."},
    {1, 14, "x..x..x..x..x..."}, {1, 15, "..x...x...x...xx"}, {1, 8, "X..............."},
    {0xFF, 0, NULL}};
static const gen_t k_monza_gen[] = {{2, 0, 4, 16, 0, 0, 0}, {2, 2, 7, 16, 1, 30, 50}, {2, 14, 3, 8, 1, 0, 60},
                                    {2, 15, 5, 16, 2, 0, 30}, {0xFF, 0, 0, 0, 0, 0, 0}};

static const row_t k_spa[] = {
    {0, 0, "X......x..x....."}, {0, 1, "....X.......X..o"}, {0, 2, "x.xox.x.x.xox.x."}, {0, 10, "..o.....o..o...."},
    {0, 11, "......x........."}, {0, 13, "x..x..x...x..x.."}, {0, 12, "...o......o....."}, {0, 15, "x......x..x....."},
    {1, 0, "X......x..x...x."}, {1, 1, "....X..o....X..o"}, {1, 9, "x.xxx.xxx.xxx.xx"}, {1, 13, "x..x..x.x.x..x.."},
    {1, 14, "....x......x...."}, {1, 15, "x.......x......."},
    {0xFF, 0, NULL}};
static const gen_t k_spa_gen[] = {{2, 13, 5, 12, 0, 0, 40}, {2, 14, 3, 7, 2, 0, 40}, {2, 0, 3, 8, 0, 0, 0},
                                  {2, 2, 9, 16, 0, 30, 60}, {0xFF, 0, 0, 0, 0, 0, 0}};

static const row_t k_imola[] = {
    {0, 0, "X......xX.x....."}, {0, 1, "....X.......X..."}, {0, 2, "x.x.x.x.x.x.x.x."}, {0, 4, "....x.......x..."},
    {0, 15, "x......xx.x....."}, {0, 10, ".......o.....o.."},
    {1, 0, "X......xX.x...x."}, {1, 1, "....X..o....X..r"}, {1, 2, "xxx.xxx.xrx.xxx."}, {1, 3, "..............x."},
    {1, 15, "x......xx.x...x."},
    {0xFF, 0, NULL}};
static const gen_t k_imola_gen[] = {{2, 2, 6, 16, 1, 40, 70}, {2, 0, 3, 16, 0, 0, 30}, {0xFF, 0, 0, 0, 0, 0, 0}};

static const row_t k_nurburg[] = {
    {0, 0, "X..xX...X..xX..."}, {0, 1, "....X.......X..."}, {0, 2, "xoxoxoxoxoxoxoxo"}, {0, 14, ".x..x..x..x..x.."},
    {0, 4, "....x..x....x..."}, {0, 15, "x.x...x.x...x.xx"},
    {1, 0, "X..xX..xX..xX.xx"}, {1, 1, "....X..r....X.rr"}, {1, 2, "xxxxxxxxxxxxxxxx"}, {1, 14, "x.x.x.x.x.x.x.x."},
    {0xFF, 0, NULL}};
static const gen_t k_nurburg_gen[] = {{2, 0, 5, 16, 0, 0, 20}, {2, 14, 7, 16, 3, 0, 80}, {2, 2, 13, 16, 0, -20, 50},
                                      {2, 15, 6, 16, 1, 0, 40}, {0xFF, 0, 0, 0, 0, 0, 0}};

static const row_t k_monaco[] = {
    {0, 0, "X...X...X...X..."}, {0, 1, "....X.......X..."}, {0, 3, "..x...x...x...x."}, {0, 2, "x.o.x.o.x.o.x.o."},
    {0, 12, "x.x.x.x.x.x.x.x."}, {0, 13, "...x..x....x..x."}, {0, 15, "x..x..x.x..x..x."},
    {1, 0, "X...X...X...X..."}, {1, 1, "....X.......X.o."}, {1, 3, "..x...x...x...x."}, {1, 4, "....x.......x..."},
    {1, 9, "x.xxx.xxx.xxx.xx"}, {1, 15, "x..x..x.x..x.xx."}, {1, 8, "X..............."},
    {0xFF, 0, NULL}};
static const gen_t k_monaco_gen[] = {{2, 13, 5, 16, 1, 0, 40}, {0xFF, 0, 0, 0, 0, 0, 0}};

static const row_t k_silver[] = {
    {0, 0, "X..x..x...x....."}, {0, 1, "....X.......X..."}, {0, 2, "xxxxxxxxxxxxxxxx"}, {0, 4, "....x.......x..."},
    {0, 11, "..x..x.....x..x."}, {0, 15, "X..x..x...x...x."},
    {1, 0, "X..x..x...x..x.."}, {1, 1, "....X.......X.rr"}, {1, 2, "x.xxx.xxx.xxx.xr"}, {1, 3, "..............x."},
    {1, 5, "..........x....."}, {1, 6, "............x..."}, {1, 7, "..............x."},
    {0xFF, 0, NULL}};
static const gen_t k_silver_gen[] = {{2, 0, 5, 16, 0, 0, 20}, {2, 2, 12, 16, 0, 0, 30}, {2, 11, 3, 8, 3, 0, 0},
                                     {0xFF, 0, 0, 0, 0, 0, 0}};

static const row_t k_interlagos[] = {
    {0, 0, "X..x..x.X..x..x."}, {0, 12, "xxoxxxoxxxoxxxox"}, {0, 13, "..x..x.x..x..x.x"}, {0, 14, "x....x....x..x.."},
    {0, 10, "x..x..x...x.x..."}, {0, 1, "....o.......o..."}, {0, 11, "..x...x...x...xx"},
    {0xFF, 0, NULL}};
static const gen_t k_interlagos_gen[] = {{1, 13, 7, 16, 0, 0, 40}, {1, 14, 5, 16, 2, 0, 40}, {1, 10, 5, 12, 0, 0, 20},
                                         {1, 12, 13, 16, 0, 20, 50}, {1, 0, 4, 16, 0, 0, 0},  {0xFF, 0, 0, 0, 0, 0, 0}};

static const kit_t k_kits[FD_KIT_COUNT] = {
    {124, 0.54f, 0.3f, 0.15f,
     {S_PUNCH, S_SNARE, S_CH, S_OH, S_CLAP, S_TOML, S_TOMM, S_TOMH, S_CRASH, S_RIDE, S_RIM, S_COW, S_SHAKER, S_CONGA, S_ZAP, S_SUB},
     {0, -2, -6, -8, -4, -4, -4, -4, -10, -10, -6, -10, -12, -6, -10, -6}, k_suzuka, k_suzuka_gen, 0, {0}},
    {132, 0.5f, 0.45f, 0.35f,
     {S_DIST, S_INDSN, S_NHAT, S_OH, S_CLAPW, S_TOML, S_TOMM, S_TOMH, S_CRASH, S_RIDE, S_RIM, S_METAL, S_SHAKER, S_GLITCH, S_ZAP, S_ACID},
     {0, -3, -8, -10, -4, -6, -6, -6, -12, -12, -8, -8, -12, -8, -10, -5}, k_monza, k_monza_gen, 0, {0}},
    {92, 0.58f, 0.25f, 0.1f,
     {S_808, S_TIGHT, S_CH, S_OH, S_CLAP, S_TOML, S_TOMM, S_TOMH, S_CRASH, S_RIDE, S_RIM, S_CLAVE, S_SHAKER, S_CONGA, S_BONGO, S_PLUCK},
     {0, -3, -7, -9, -5, -4, -4, -4, -12, -10, -5, -6, -10, -4, -5, -8}, k_spa, k_spa_gen, 0, {0}},
    {88, 0.62f, 0.35f, 0.2f,
     {S_808, S_SNARE, S_CH, S_OH, S_CLAP, S_TOML, S_TOMM, S_TOMH, S_CRASH, S_RIDE, S_RIM, S_COW, S_SHAKER, S_CONGA, S_BELL, S_SUB},
     {0, -2, -7, -9, -4, -4, -4, -4, -12, -10, -6, -10, -12, -6, -10, -4}, k_imola, k_imola_gen, 0, {0}},
    {140, 0.5f, 0.55f, 0.5f,
     {S_DIST, S_INDSN, S_NHAT, S_OH, S_CLAPW, S_TOML, S_TOMM, S_TOMH, S_CRASH, S_RIDE, S_RIM, S_METAL, S_SHAKER, S_GLITCH, S_METAL, S_ACID},
     {0, -2, -8, -10, -5, -6, -6, -6, -12, -12, -8, -8, -12, -6, -8, -5}, k_nurburg, k_nurburg_gen, 0, {0}},
    {118, 0.52f, 0.3f, 0.1f,
     {S_PUNCH, S_SNARE, S_CH, S_OH, S_CLAPW, S_TOML, S_TOMM, S_TOMH, S_CRASH, S_RIDE, S_RIM, S_COW, S_SHAKER, S_CONGA, S_BELL, S_SUB},
     {0, -2, -7, -8, -4, -4, -4, -4, -10, -10, -6, -10, -10, -6, -10, -6}, k_monaco, k_monaco_gen, 2, {0, 1}},
    {128, 0.5f, 0.3f, 0.2f,
     {S_808, S_SNARE, S_CH, S_OH, S_CLAP, S_TOML, S_TOMM, S_TOMH, S_CRASH, S_RIDE, S_RIM, S_COW, S_SHAKER, S_CONGA, S_ZAP, S_SUB},
     {0, -2, -8, -9, -4, -4, -4, -4, -12, -10, -6, -8, -12, -6, -10, -4}, k_silver, k_silver_gen, 0, {0}},
    {104, 0.56f, 0.25f, 0.1f,
     {S_808, S_TIGHT, S_CH, S_OH, S_CLAP, S_TOML, S_TOMM, S_TOMH, S_CRASH, S_RIDE, S_RIM, S_COW, S_SHAKER, S_CONGA, S_BONGO, S_SUB},
     {0, -4, -7, -9, -5, -4, -4, -4, -12, -10, -4, -6, -8, -3, -4, -6}, k_interlagos, k_interlagos_gen, 0, {0}},
};

typedef struct {
    void (*set)(void *ctx, const struct gf_param *p, uint8_t inst, float plain);
    void *ctx;
    uint8_t inst;
} kit_ctx_t;

static void sound_to_track(void *c, const struct gf_param *p, float plain)
{
    kit_ctx_t *k = c;
    k->set(k->ctx, p, k->inst, plain);
}

static void set_key(const kit_ctx_t *k, const char *key, uint8_t inst, float v)
{
    const gf_param_t *p = gf_param_by_key(&fd_params, key);
    if (p) k->set(k->ctx, p, inst, v);
}

void fd_kit_values(uint8_t index, void (*set)(void *ctx, const struct gf_param *p, uint8_t inst, float plain), void *ctx)
{
    if (index >= FD_KIT_COUNT) return;
    const kit_t *kit = &k_kits[index];
    kit_ctx_t k = {set, ctx, 0};
    for (uint8_t t = 0; t < FD_TRACKS; t++) {
        k.inst = t;
        fd_sound_values(kit->sounds[t], sound_to_track, &k);
        set_key(&k, "part.patch", t, kit->sounds[t]);
        set_key(&k, "part.level", t, kit->level[t]);
        set_key(&k, "part.pan", t, 0.f);
        set_key(&k, "part.on", t, 1.f);
    }
    set_key(&k, "seq.bpm", 0, kit->bpm);
    set_key(&k, "seq.swing", 0, kit->swing);
    set_key(&k, "master.comp", 0, kit->comp);
    set_key(&k, "master.drive", 0, kit->drive);
    set_key(&k, "seq.pattern", 0, 0);
    set_key(&k, "kit", 0, index);
}

/* The role a fill gives each track of the standard layout. */
static uint8_t role_of(uint8_t t)
{
    static const uint8_t r[FD_TRACKS] = {GF_ROLE_KICK, GF_ROLE_SNARE, GF_ROLE_HAT,  GF_ROLE_HAT,  GF_ROLE_SNARE, GF_ROLE_PERC,
                                         GF_ROLE_PERC, GF_ROLE_PERC,  GF_ROLE_CYMBAL, GF_ROLE_HAT, GF_ROLE_PERC, GF_ROLE_PERC,
                                         GF_ROLE_HAT,  GF_ROLE_PERC,  GF_ROLE_PERC, GF_ROLE_NONE};
    return r[t % FD_TRACKS];
}

void fd_kit_data(uint8_t index, gf_seq_data_t *d)
{
    gf_seq_data_init(d);
    if (index >= FD_KIT_COUNT) return;
    const kit_t *kit = &k_kits[index];
    for (int p = 0; p < 4; p++)
        for (uint8_t t = 0; t < FD_TRACKS; t++) d->pat[p].trk[t].role = role_of(t);
    for (const row_t *r = kit->rows; r->steps; r++) {
        if (r->pat >= GF_SEQ_PATTERNS || r->track >= GF_SEQ_TRACKS) continue;
        gf_seq_pattern_t *p = &d->pat[r->pat];
        size_t n = strlen(r->steps);
        if (n > GF_SEQ_STEPS) n = GF_SEQ_STEPS;
        p->trk[r->track].length = (uint8_t)n;
        for (size_t k = 0; k < n; k++) {
            gf_seq_step_t s = gf_seq_step_default();
            switch (r->steps[k]) {
            case 'X': s.flags = GF_STEP_TRIG | GF_STEP_ACCENT, s.vel = 120; break;
            case 'x': s.flags = GF_STEP_TRIG, s.vel = 100; break;
            case 'o': s.flags = GF_STEP_TRIG, s.vel = 55; break;
            case 'r': s.flags = GF_STEP_TRIG, s.vel = 95, s.retrig = 3, s.rrate = 2, s.rcurve = 50; break;
            case 'f': s.flags = GF_STEP_TRIG, s.vel = 105, s.cond = GF_COND_FILL; break;
            case '?': s.flags = GF_STEP_TRIG, s.vel = 90, s.prob = 50; break;
            case '2': s.flags = GF_STEP_TRIG, s.vel = 100, s.cond = GF_COND_AB + 1; break; /* 2:2 */
            default: break;
            }
            p->step[r->track][k] = s;
        }
    }
    for (const gen_t *g = kit->gens; g->pat != 0xFF; g++) {
        gf_seq_track_t *t = &d->pat[g->pat].trk[g->track];
        t->pulses = g->pulses;
        t->length = g->length;
        t->rotate = g->rotate;
        t->density = g->density;
        t->variation = g->variation;
        t->seed = (uint8_t)(index * 16 + g->track);
    }
    d->chain_len = kit->chain_len;
    for (int i = 0; i < kit->chain_len && i < 4; i++) d->chain[i] = kit->chain[i];
}
