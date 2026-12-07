/*
 * gf_host_params.h - The settings every family synth's host has (not the engine's): which part
 * is edited, the midi-ranger switch, what the keyboard plays, each part's MIDI channel.
 * Portable (boards read them from presets too). IDs frozen like every table's.
 */
#ifndef GF_HOST_PARAMS_H
#define GF_HOST_PARAMS_H

#include "gf_params.h"

/* Host settings (gf_host_params) by slot. */
enum {
    GF_HOST_EDIT_PART,
    GF_HOST_RANGER,
    GF_HOST_CHANNEL,
    GF_HOST_INPUT,
    GF_HOST_SCENE_XFADE,
    GF_HOST_SCENE_A,
    GF_HOST_SCENE_B,
    GF_HOST_SCENE_EDIT,
    GF_HOST_NP
};
enum { GF_INPUT_LAYER, GF_INPUT_CHANNELS };
#define GF_CHANNEL_OFF 16 /* part.channel: "Off" */
#define GF_SCENE_COUNT 16 /* Octatrack-style 16 global scene slots */

extern const gf_param_table_t gf_host_params;

#endif /* GF_HOST_PARAMS_H */
