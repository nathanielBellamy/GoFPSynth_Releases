#include "fb_patches.h"

#include <string.h>

#include "fb_engine.h"

#define PATCH(name, ...)                                                                                          \
    {                                                                                                             \
        name, (const fb_kv_t[]){__VA_ARGS__}, (uint8_t)(sizeof((const fb_kv_t[]){__VA_ARGS__}) / sizeof(fb_kv_t)) \
    }
#define NONE {"osc.detune", 0.35f} /* = the default: a patch needs at least one entry */

/* List indexes, for readability. */
#define SAWS_1 0
#define SAWS_3 1
#define SAWS_5 2
#define SAWS_7 3

const fb_patch_t fb_patches[FB_PATCH_COUNT] = {
    PATCH("INIT_SAW", NONE),
    PATCH("CYBER_FUZZ_01", {"osc.detune", 0.45f}, {"filter.cutoff", 3200}, {"filter.reso", 0.3f}, {"filter.env", 0.4f},
          {"voice.drive", 0.45f}, {"fuzz.drive", 0.65f}, {"fuzz.mix", 0.5f}, {"fuzz.tone", 0.55f},
          {"fuzz.crush", 0.15f}, {"lfo.shape", FB_LFO_DRIFT}, {"lfo.rate", 0.35f}, {"lfo.cutoff", 6},
          {"amp.release", 0.6f}),
    PATCH("HOOVER_DREAM", {"osc.detune", 0.75f}, {"osc.mix", 0.8f}, {"osc.sub", 0.5f}, {"play.mode", FB_PLAY_LEGATO},
          {"play.glide", 0.12f}, {"voice.drive", 0.5f}, {"filter.cutoff", 6000}, {"filter.reso", 0.1f},
          {"filter.env", 0.1f}, {"lfo.shape", FB_LFO_SINE}, {"lfo.rate", 5.5f}, {"lfo.pitch", 0.25f},
          {"fuzz.drive", 0.35f}, {"amp.release", 0.4f}),
    PATCH("BUZZ_BUCK", {"osc.detune", 0.22f}, {"osc.mix", 0.45f}, {"osc.sub", 0.7f}, {"osc.octave", -1},
          {"voice.mode", FB_VOICE_MONO}, {"filter.cutoff", 700}, {"filter.reso", 0.35f}, {"filter.env", 0.55f},
          {"fenv.decay", 0.25f}, {"fenv.sustain", 0.1f}, {"amp.decay", 0.4f}, {"amp.sustain", 0.7f},
          {"amp.release", 0.12f}, {"voice.drive", 0.6f}, {"fuzz.drive", 0.55f}, {"fuzz.mix", 0.45f},
          {"fuzz.tone", 0.45f}, {"part.chorus", 0}, {"part.reverb", 0.05f}, {"stereo.motion", 0.1f}),
    PATCH("SUPERSAW_LEAD", {"osc.detune", 0.4f}, {"osc.mix", 0.7f}, {"filter.cutoff", 5200}, {"filter.reso", 0.15f},
          {"filter.env", 0.25f}, {"amp.attack", 0.006f}, {"amp.release", 0.3f}, {"play.mode", FB_PLAY_LEGATO},
          {"play.glide", 0.06f}, {"fuzz.drive", 0.25f}, {"fuzz.mix", 0.2f}, {"part.reverb", 0.3f},
          {"part.chorus", 0.25f}),
    PATCH("BINAURAL_PAD", {"osc.detune", 0.5f}, {"osc.mix", 0.65f}, {"filter.cutoff", 1800}, {"filter.reso", 0.1f},
          {"filter.env", 0.15f}, {"fenv.attack", 1.2f}, {"fenv.decay", 3}, {"fenv.sustain", 0.5f},
          {"amp.attack", 0.9f}, {"amp.decay", 2}, {"amp.sustain", 0.9f}, {"amp.release", 2.5f},
          {"stereo.width", 1}, {"stereo.motion", 0.75f}, {"stereo.rate", 0.18f}, {"drift", 0.5f},
          {"fuzz.drive", 0.15f}, {"fuzz.mix", 0.15f}, {"part.chorus", 0.5f}, {"part.reverb", 0.55f},
          {"lfo.shape", FB_LFO_SINE}, {"lfo.rate", 0.2f}, {"lfo.cutoff", 5}),
    PATCH("WALL_OF_FUZZ", {"osc.detune", 0.55f}, {"osc.mix", 0.75f}, {"voice.drive", 0.7f}, {"voice.fold", 0.2f},
          {"filter.cutoff", 4200}, {"filter.reso", 0.25f}, {"fuzz.drive", 0.85f}, {"fuzz.mix", 0.7f},
          {"fuzz.tone", 0.5f}, {"fuzz.crush", 0.1f}, {"stereo.width", 0.9f}, {"stereo.motion", 0.55f},
          {"amp.release", 0.8f}, {"part.chorus", 0.4f}, {"part.reverb", 0.35f}),
    PATCH("SUB_GROWL", {"osc.octave", -1}, {"osc.saws", SAWS_3}, {"osc.detune", 0.2f}, {"osc.sub", 0.9f},
          {"voice.mode", FB_VOICE_MONO}, {"play.mode", FB_PLAY_MONO}, {"filter.cutoff", 400}, {"filter.reso", 0.55f},
          {"filter.env", 0.45f}, {"fenv.decay", 0.3f}, {"lfo.shape", FB_LFO_SINE}, {"lfo.rate", 3.2f},
          {"lfo.cutoff", 18}, {"voice.drive", 0.8f}, {"fuzz.drive", 0.6f}, {"fuzz.mix", 0.55f},
          {"fuzz.tone", 0.35f}, {"part.chorus", 0}, {"part.reverb", 0}),
    PATCH("ACID_SAW", {"osc.saws", SAWS_1}, {"osc.detune", 0}, {"voice.mode", FB_VOICE_MONO},
          {"play.mode", FB_PLAY_LEGATO}, {"play.glide", 0.08f}, {"filter.cutoff", 380}, {"filter.reso", 0.78f},
          {"filter.env", 0.65f}, {"fenv.decay", 0.22f}, {"fenv.sustain", 0}, {"filter.vel", 0.6f},
          {"amp.decay", 0.3f}, {"amp.sustain", 0.6f}, {"amp.release", 0.08f}, {"voice.drive", 0.55f},
          {"fuzz.drive", 0.5f}, {"fuzz.mix", 0.45f}, {"part.chorus", 0.1f}, {"part.reverb", 0.1f}),
    PATCH("GLITCH_STAB", {"filter.cutoff", 2600}, {"filter.env", 0.5f}, {"fenv.decay", 0.18f}, {"fenv.sustain", 0},
          {"amp.decay", 0.25f}, {"amp.sustain", 0}, {"amp.release", 0.15f}, {"fuzz.glitch", 0.55f},
          {"fuzz.crush", 0.35f}, {"fuzz.mix", 0.55f}, {"fuzz.drive", 0.5f}, {"part.reverb", 0.35f}),
    PATCH("CRUSHED_CHOIR", {"osc.detune", 0.3f}, {"osc.mix", 0.5f}, {"filter.mode", FB_FILTER_BP12},
          {"filter.cutoff", 1200}, {"filter.reso", 0.55f}, {"filter.env", 0}, {"lfo.shape", FB_LFO_TRI},
          {"lfo.rate", 0.5f}, {"lfo.cutoff", 9}, {"amp.attack", 0.35f}, {"amp.release", 1.8f},
          {"fuzz.crush", 0.45f}, {"fuzz.mix", 0.45f}, {"fuzz.drive", 0.2f}, {"fuzz.tone", 0.4f},
          {"part.chorus", 0.6f}, {"part.reverb", 0.6f}, {"stereo.motion", 0.6f}),
    PATCH("FOLD_BRASS", {"osc.saws", SAWS_5}, {"osc.detune", 0.25f}, {"voice.fold", 0.55f}, {"voice.drive", 0.4f},
          {"filter.cutoff", 1500}, {"filter.reso", 0.2f}, {"filter.env", 0.55f}, {"fenv.attack", 0.04f},
          {"fenv.decay", 0.6f}, {"fenv.sustain", 0.35f}, {"filter.vel", 0.5f}, {"amp.attack", 0.03f},
          {"amp.release", 0.3f}, {"fuzz.drive", 0.2f}, {"fuzz.mix", 0.2f}),
    PATCH("DRIFT_STRINGS", {"osc.detune", 0.3f}, {"osc.mix", 0.5f}, {"filter.cutoff", 3500}, {"filter.reso", 0.05f},
          {"filter.env", 0.1f}, {"amp.attack", 0.45f}, {"amp.decay", 1.5f}, {"amp.sustain", 0.85f},
          {"amp.release", 1.4f}, {"drift", 0.85f}, {"stereo.motion", 0.5f}, {"part.chorus", 0.7f},
          {"part.reverb", 0.45f}, {"fuzz.drive", 0.1f}, {"fuzz.mix", 0.1f}, {"lfo.shape", FB_LFO_SINE},
          {"lfo.rate", 5.2f}, {"lfo.pitch", 0.08f}, {"lfo.delay", 0.8f}),
    PATCH("MONO_SCREAMER", {"osc.detune", 0.3f}, {"play.mode", FB_PLAY_LEGATO}, {"play.glide", 0.1f},
          {"filter.cutoff", 4800}, {"filter.reso", 0.45f}, {"filter.env", 0.2f}, {"voice.drive", 0.75f},
          {"fuzz.drive", 0.9f}, {"fuzz.mix", 0.6f}, {"fuzz.tone", 0.7f}, {"mod.wheel", 1}, {"part.reverb", 0.3f},
          {"lfo.shape", FB_LFO_SINE}, {"lfo.rate", 5.8f}, {"lfo.pitch", 0.15f}, {"lfo.delay", 0.4f}),
    PATCH("PORTA_BASS", {"osc.octave", -1}, {"osc.saws", SAWS_3}, {"osc.detune", 0.15f}, {"osc.sub", 0.6f},
          {"play.mode", FB_PLAY_MONO}, {"play.glide", 0.09f}, {"voice.mode", FB_VOICE_MONO},
          {"filter.cutoff", 900}, {"filter.reso", 0.3f}, {"filter.env", 0.35f}, {"fenv.decay", 0.35f},
          {"fenv.sustain", 0.3f}, {"amp.release", 0.1f}, {"voice.drive", 0.5f}, {"fuzz.drive", 0.4f},
          {"fuzz.mix", 0.35f}, {"part.chorus", 0}, {"part.reverb", 0}),
    PATCH("WARM_ANALOG", {"osc.saws", SAWS_3}, {"osc.detune", 0.18f}, {"osc.mix", 0.4f}, {"filter.cutoff", 2000},
          {"filter.reso", 0.25f}, {"filter.env", 0.3f}, {"drift", 0.6f}, {"voice.drive", 0.2f},
          {"fuzz.drive", 0.1f}, {"fuzz.mix", 0.1f}, {"part.chorus", 0.55f}, {"part.reverb", 0.25f},
          {"amp.release", 0.5f}),
    PATCH("DARK_DRONE", {"osc.octave", -1}, {"osc.detune", 0.6f}, {"osc.sub", 0.4f}, {"osc.noise", 0.15f},
          {"filter.cutoff", 260}, {"filter.reso", 0.6f}, {"filter.env", 0}, {"lfo.shape", FB_LFO_DRIFT},
          {"lfo.rate", 0.08f}, {"lfo.cutoff", 14}, {"amp.attack", 2.5f}, {"amp.release", 4},
          {"stereo.motion", 0.9f}, {"stereo.rate", 0.06f}, {"drift", 0.8f}, {"fuzz.drive", 0.5f},
          {"fuzz.mix", 0.4f}, {"fuzz.tone", 0.3f}, {"part.reverb", 0.7f}, {"part.chorus", 0.3f}),
    PATCH("SHIMMER_SWELL", {"osc.octave", 1}, {"osc.detune", 0.4f}, {"filter.mode", FB_FILTER_HP12},
          {"filter.cutoff", 600}, {"filter.reso", 0.2f}, {"filter.env", 0}, {"amp.attack", 1.5f},
          {"amp.release", 3}, {"part.chorus", 0.8f}, {"part.reverb", 0.8f}, {"stereo.width", 1},
          {"stereo.motion", 0.6f}, {"fuzz.crush", 0.1f}, {"fuzz.mix", 0.15f}, {"fuzz.drive", 0.1f},
          {"lfo.shape", FB_LFO_SINE}, {"lfo.rate", 6}, {"lfo.amp", 0.2f}),
    PATCH("8BIT_STAB", {"osc.saws", SAWS_1}, {"osc.detune", 0}, {"voice.mode", FB_VOICE_MONO},
          {"osc.phase", FB_PHASE_RESET}, {"filter.cutoff", 9000}, {"filter.reso", 0}, {"filter.env", 0},
          {"amp.decay", 0.35f}, {"amp.sustain", 0.2f}, {"amp.release", 0.1f}, {"fuzz.crush", 0.75f},
          {"fuzz.mix", 0.9f}, {"fuzz.drive", 0.2f}, {"fuzz.tone", 0.8f}, {"part.chorus", 0},
          {"part.reverb", 0.15f}, {"drift", 0}, {"stereo.motion", 0}),
    PATCH("HYPER_PLUCK", {"osc.detune", 0.45f}, {"filter.cutoff", 900}, {"filter.reso", 0.35f}, {"filter.env", 0.7f},
          {"fenv.attack", 0.001f}, {"fenv.decay", 0.16f}, {"fenv.sustain", 0}, {"amp.attack", 0.001f},
          {"amp.decay", 0.45f}, {"amp.sustain", 0}, {"amp.release", 0.3f}, {"part.reverb", 0.45f},
          {"part.chorus", 0.4f}, {"fuzz.drive", 0.35f}, {"fuzz.mix", 0.3f}),
    PATCH("MOTION_WALL", {"osc.detune", 0.5f}, {"osc.mix", 0.7f}, {"stereo.width", 1}, {"stereo.motion", 1},
          {"stereo.rate", 0.7f}, {"filter.cutoff", 2800}, {"filter.reso", 0.3f}, {"lfo.shape", FB_LFO_DRIFT},
          {"lfo.rate", 0.25f}, {"lfo.detune", 0.35f}, {"fuzz.drive", 0.5f}, {"fuzz.mix", 0.45f},
          {"amp.attack", 0.2f}, {"amp.release", 1.2f}, {"part.reverb", 0.4f}, {"part.chorus", 0.5f}),
    PATCH("ANTLER_LEAD", {"osc.saws", SAWS_5}, {"osc.detune", 0.28f}, {"voice.fold", 0.3f}, {"voice.drive", 0.55f},
          {"filter.cutoff", 3800}, {"filter.reso", 0.4f}, {"filter.env", 0.3f}, {"play.mode", FB_PLAY_LEGATO},
          {"play.glide", 0.05f}, {"fuzz.drive", 0.7f}, {"fuzz.mix", 0.5f}, {"fuzz.glitch", 0.12f},
          {"mod.wheel", 0.8f}, {"part.reverb", 0.25f}),
    PATCH("VELVET_HAZE", {"osc.detune", 0.38f}, {"osc.mix", 0.55f}, {"osc.noise", 0.08f}, {"filter.cutoff", 1300},
          {"filter.reso", 0.15f}, {"filter.env", 0.2f}, {"fenv.attack", 0.3f}, {"amp.attack", 0.25f},
          {"amp.release", 1.6f}, {"drift", 0.55f}, {"stereo.motion", 0.45f}, {"fuzz.drive", 0.2f},
          {"fuzz.tone", 0.3f}, {"fuzz.mix", 0.25f}, {"fuzz.crush", 0.08f}, {"part.chorus", 0.6f},
          {"part.reverb", 0.5f}),
    PATCH("RAVE_STACK", {"osc.detune", 0.62f}, {"osc.mix", 0.85f}, {"osc.sub", 0.3f}, {"filter.cutoff", 7000},
          {"filter.reso", 0.1f}, {"filter.env", 0.15f}, {"amp.release", 0.4f}, {"part.chorus", 0.45f},
          {"part.reverb", 0.4f}, {"fuzz.drive", 0.3f}, {"fuzz.mix", 0.25f}),
    PATCH("BIT_RAIN", {"filter.mode", FB_FILTER_BP12}, {"filter.cutoff", 3000}, {"filter.reso", 0.65f},
          {"lfo.shape", FB_LFO_SH}, {"lfo.rate", 7}, {"lfo.cutoff", 24}, {"fuzz.crush", 0.5f},
          {"fuzz.glitch", 0.3f}, {"fuzz.mix", 0.5f}, {"amp.decay", 0.2f}, {"amp.sustain", 0.3f},
          {"part.reverb", 0.55f}),
};

const char *const fb_patch_names[FB_PATCH_COUNT] = {
    "INIT_SAW",     "CYBER_FUZZ_01", "HOOVER_DREAM", "BUZZ_BUCK",     "SUPERSAW_LEAD", "BINAURAL_PAD",
    "WALL_OF_FUZZ", "SUB_GROWL",     "ACID_SAW",     "GLITCH_STAB",   "CRUSHED_CHOIR", "FOLD_BRASS",
    "DRIFT_STRINGS", "MONO_SCREAMER", "PORTA_BASS",  "WARM_ANALOG",   "DARK_DRONE",    "SHIMMER_SWELL",
    "8BIT_STAB",    "HYPER_PLUCK",   "MOTION_WALL",  "ANTLER_LEAD",   "VELVET_HAZE",   "RAVE_STACK",
    "BIT_RAIN",
};

void fb_patch_values(uint8_t index, void (*set)(void *ctx, const struct gf_param *p, float plain), void *ctx)
{
    if (index >= FB_PATCH_COUNT) return;
    const fb_patch_t *patch = &fb_patches[index];
    for (size_t i = 0; i < fb_params.count; i++) {
        const gf_param_t *p = &fb_params.params[i];
        if (!fb_param_in_patch(p)) continue;
        float v = p->def;
        for (uint8_t k = 0; k < patch->count; k++) {
            if (strcmp(patch->values[k].key, p->key) == 0) v = gf_param_clamp(p, patch->values[k].value);
        }
        set(ctx, p, v);
    }
    set(ctx, gf_param_by_key(&fb_params, "part.patch"), (float)index);
}
