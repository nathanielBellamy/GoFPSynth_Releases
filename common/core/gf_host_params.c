#include "gf_host_params.h"

#include <stddef.h>

static const char *const k_parts[GF_PARTS] = {"Part 1",  "Part 2",  "Part 3",  "Part 4",  "Part 5",  "Part 6",
                                              "Part 7",  "Part 8",  "Part 9",  "Part 10", "Part 11", "Part 12",
                                              "Part 13", "Part 14", "Part 15", "Part 16"};
static const char *const k_channels[GF_PARTS + 1] = {"Ch 1",  "Ch 2",  "Ch 3",  "Ch 4",  "Ch 5",  "Ch 6",
                                                     "Ch 7",  "Ch 8",  "Ch 9",  "Ch 10", "Ch 11", "Ch 12",
                                                     "Ch 13", "Ch 14", "Ch 15", "Ch 16", "Off"};
static const char *const k_inputs[] = {"Layer", "Channels"};
static const char *const k_scenes[GF_SCENE_COUNT] = {"1", "2",  "3",  "4",  "5",  "6",  "7",  "8",
                                                     "9", "10", "11", "12", "13", "14", "15", "16"};
static const char *const k_sides[2] = {"A", "B"};

/* {id, slot, key, name, short, scope, kind, curve, unit, flags, count, min, max, def, labels} */
static const gf_param_t k_host_params[] = {
    {0, GF_HOST_EDIT_PART, "edit.part", "Edit part", "Part", GF_SCOPE_GLOBAL, GF_KIND_LIST, GF_CURVE_LIN,
     GF_UNIT_NONE, GF_PF_NOAUTO, GF_PARTS, 0, GF_PARTS - 1, 0, k_parts},
    {1, GF_HOST_RANGER, "ranger.on", "midi-ranger", "Ranger", GF_SCOPE_GLOBAL, GF_KIND_TOGGLE, GF_CURVE_LIN,
     GF_UNIT_NONE, 0, 0, 0, 1, 0, NULL},
    {2, GF_HOST_INPUT, "input.mode", "Keyboard plays", "Keys", GF_SCOPE_GLOBAL, GF_KIND_LIST, GF_CURVE_LIN,
     GF_UNIT_NONE, 0, 2, 0, 1, 0, k_inputs},
    {16, GF_HOST_CHANNEL, "part.channel", "MIDI channel", "Channel", GF_SCOPE_PART, GF_KIND_LIST, GF_CURVE_LIN,
     GF_UNIT_NONE, GF_PF_DEF_INST, GF_PARTS + 1, 0, GF_PARTS, 0, k_channels},
    /* Scenes: 16 global slots + A/B crossfader (IDs 32..35, frozen). */
    {32, GF_HOST_SCENE_XFADE, "scene.xfade", "Scene crossfade", "XFade", GF_SCOPE_GLOBAL, GF_KIND_FLOAT,
     GF_CURVE_LIN, GF_UNIT_PCT, 0, 0, 0, 1, 0, NULL},
    {33, GF_HOST_SCENE_A, "scene.a", "Scene A", "Scene A", GF_SCOPE_GLOBAL, GF_KIND_LIST, GF_CURVE_LIN,
     GF_UNIT_NONE, 0, GF_SCENE_COUNT, 0, GF_SCENE_COUNT - 1, 0, k_scenes},
    {34, GF_HOST_SCENE_B, "scene.b", "Scene B", "Scene B", GF_SCOPE_GLOBAL, GF_KIND_LIST, GF_CURVE_LIN,
     GF_UNIT_NONE, 0, GF_SCENE_COUNT, 0, GF_SCENE_COUNT - 1, 1, k_scenes},
    {35, GF_HOST_SCENE_EDIT, "scene.edit", "Scene edit", "Edit", GF_SCOPE_GLOBAL, GF_KIND_LIST, GF_CURVE_LIN,
     GF_UNIT_NONE, GF_PF_NOAUTO, 2, 0, 1, 0, k_sides},
};
const gf_param_table_t gf_host_params = {k_host_params, sizeof k_host_params / sizeof k_host_params[0], 36};
