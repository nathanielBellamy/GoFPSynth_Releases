/*
 * fb_engine.c - Fuzz Buck's supersaw engine (fb_engine.h has the signal path).
 *
 * Voices. The pool is FB_CHAINS chains. A mono voice takes one chain; a stereo
 * ("binaural") voice takes two, a left and a right chain, each a full supersaw voice. They
 * differ by independent slow motion (one random walk per chain and target: pitch, cutoff,
 * pan, drive, detune) and by per-note envelope time and saw phase scatter. A voice that has to
 * be stolen fades out over 2 control periods first (no click), and the new note starts in
 * its chain after that ("pend").
 *
 * Randomness: every chain and every part has its own rng with a fixed seed (R7: never shared),
 * so a render is repeatable and one part's settings never change another's "random".
 */
#include "fb_engine.h"

#include <string.h>

#include "fb_keymap.h"
#include "fb_patches.h"
#include "gf_dsp.h"
#include "gf_mix.h"
#include "gf_nudge.h"

enum { ST_FREE = 0, ST_ON, ST_REL, ST_FADE };
enum { ENV_ATT = 0, ENV_DEC, ENV_REL };
enum { SIDE_MONO = 0, SIDE_L, SIDE_R };

/* The JP-8000's 7 oscillators: centre, then pairs from the inside out (Szabo's measurements). */
static const float k_saw_offset[7] = {0.f, -0.01952356f, 0.01991221f, -0.06288439f, 0.06216538f, -0.11002313f,
                                      0.10745242f};

#if FB_MAX_SR <= 48000
#define CHORUS_LEN 2048
#elif FB_MAX_SR <= 96000
#define CHORUS_LEN 4096
#else
#define CHORUS_LEN 8192
#endif

#define REV_LINES 8
static const uint16_t k_rev_len48[REV_LINES] = {1103, 1327, 1559, 1787, 2029, 2269, 2521, 2803};
#define REV_LEN ((2803u * (uint32_t)(FB_MAX_SR / 1000) + 47999u) / 48u + 4u)

#define FADE_STEP (1.f / (2.f * FB_CTRL))
#define PART_TAIL 64 /* control periods a part's fx keep running after its last voice */

typedef struct {
    uint8_t state, part, note, side, sustained, astage, fstage, nsaws, fresh;
    uint8_t pend, pend_part, pend_note, pend_vel, pend_side, pend_lock;
    uint8_t lock; /* key-map lock it plays (0 = its part's sound) */
    uint32_t voice, pend_voice, age, rng;
    float pend_from;
    const float *pv; /* the settings it plays: its part's, or its overlay (a lock) */
    float overlay[FB_NP];
    float ph[FB_SAWS], inc[FB_SAWS], sg[FB_SAWS];
    float sub_ph, sub_inc, sub_g, noise_g;
    float pitch, target; /* semitones (MIDI note), glide moves pitch to target */
    float vel01, time_k;
    float aenv, att_c, dec_c, rel_c, sus;
    float fenv;
    gf_ladder_t lad;
    gf_svf_t svf;
    float G, dG, kres;
    gf_svf_coef_t sc, dsc;
    float gl, gr, dgl, dgr;
    float drv, bias, bias_out, fold;
    float fade;
    float w[5]; /* motion walks: pitch, cutoff, pan, drive, detune */
    float tol[4]; /* Vintage: this chain's component tolerance (tuning, detune, cutoff, env), -1..1, fixed */
    /* glitch (before the filter): an event now and then, from the chain's own rng */
    uint8_t glitching, g_mode;
    uint32_t g_left, g_hold, g_cnt;
    float g_gain, g_val;
} chain_t;

typedef struct {
    float v[FB_NP];
    float mv[FB_NP];  /* v, modulated (gf_mod): what plays */
    const float *vm;  /* mv while modulated, else v */
    /* controllers */
    float bend, wheel, at, bright;
    uint8_t sustain;
    uint8_t keys[16]; /* bitmap of held keys */
    uint8_t nkeys;
    uint8_t stack[16], stack_vel[16], nstack; /* mono modes: held notes, last on top */
    int16_t last_note;                         /* for glide; -1 = none yet */
    /* LFO */
    float lfo_ph, lfo, lfo_raw, lfo_fade, sh, sh_prev;
    uint32_t rng;
    /* derived at the control rate */
    float gain, dgain, gain_t;
    /* Vintage: tape-ish wow and flutter (unit depth; voices scale it by their vintage) */
    float wow_ph, flut_ph, wow;
    /* fx */
    gf_onepole_t tone[2];
    gf_svf_t aa[2][2]; /* crush: anti-imaging low-pass (2 x 12 dB) after the sample hold */
    float dc[2], hold[2];
    uint32_t hold_n;
    uint8_t tail, voices;
    float peak;
} part_t;

typedef struct {
    float sr, inv_sr, T; /* T = control period in seconds */
    uint32_t ctrl_pos;
    float g[FB_NG];
    float gmv[FB_NG]; /* g, modulated by the master's slots */
    const float *gv;  /* gmv while modulated, else g */
    gf_mod_t mod;     /* audio-reactive modulation */
    part_t part[GF_PARTS];
    chain_t chain[FB_CHAINS];
    uint32_t voice_counter, age_counter, steals;
    uint16_t chain_limit; /* the governor's limit: 1..FB_CHAINS */
    uint16_t pool;        /* chains in use: min(chain_limit, the "voices" cap) */
    uint16_t part_chains; /* most chains one part may hold (FB_PART_CHAINS) */
    float beat, bps;      /* song position (quarter notes, 0..GF_BEAT_WRAP) and tempo: clock() */
    uint16_t solo;       /* soloed parts (gf_mix.h) */
    /* buses for one control period */
    float bus[GF_PARTS][2][FB_CTRL];
    float dry[2][FB_CTRL], sch[2][FB_CTRL], srv[2][FB_CTRL];
    /* chorus */
    float ch_buf[2][CHORUS_LEN];
    uint32_t ch_w;
    float ch_ph;
    /* reverb */
#if FB_REVERB
    float rv_buf[REV_LINES][REV_LEN];
    uint32_t rv_len[REV_LINES], rv_w[REV_LINES];
    float rv_lp[REV_LINES], rv_gain[REV_LINES], rv_damp;
    float rv_size_seen;
#endif
    /* key map (S3b) */
    fb_keymap_t km;
    /* part nudge: each part's MIDI, delayed (gf_nudge.h) */
    gf_nudge_t nudge;
    /* master */
    float mgain, lim;
    float out_peak[2];
} fb_t;

_Static_assert(FB_SAWS >= 1 && FB_SAWS <= 7, "FB_SAWS is 1..7");
_Static_assert(FB_CHAINS >= 1 && FB_CHAINS <= 256, "FB_CHAINS is 1..256");
_Static_assert(FB_PART_CHAINS >= 2 && FB_PART_CHAINS <= FB_CHAINS, "FB_PART_CHAINS is 2..FB_CHAINS");
_Static_assert(FB_MAX_PARTS >= 1 && FB_MAX_PARTS <= GF_PARTS, "FB_MAX_PARTS is 1..GF_PARTS");

const float fb_ldiv_beats[FB_NUM_LDIVS] = {16.f,  8.f,  4.f,   2.f,    4.f / 3.f, 1.5f,   1.f,  2.f / 3.f,
                                           0.75f, 0.5f, 1.f / 3.f, 0.375f, 0.25f,     1.f / 6.f, 0.125f};
const char *const fb_ldiv_names[FB_NUM_LDIVS] = {"4 bars", "2 bars", "1 bar", "1/2",  "1/2T",  "1/4D", "1/4", "1/4T",
                                                 "1/8D",   "1/8",    "1/8T",  "1/16D", "1/16", "1/16T", "1/32"};
const uint16_t fb_voice_caps[FB_NUM_VOICE_CAPS] = {8, 16, 32, 64, 128};

/* ------------------------------------------------------------------------------------------ */
/* helpers                                                                                     */

/* Szabo's fit of the JP-8000 detune knob: mostly flat, then steep. x 0..1 -> 0..~1. */
static float detune_curve(float x)
{
    static const double c[12] = {10028.7312891634, -50818.8652045924, 111363.4808729368, -138150.6761080548,
                                 106649.6679158292, -53046.9642751875, 17019.9518580080, -3425.0836591318,
                                 404.2703938388,   -24.1878824391,    0.6717417634,      0.0030115596};
    double y = 0;
    for (int i = 0; i < 12; i++) y = y * (double)x + c[i];
    return (float)(y < 0 ? 0 : y);
}

static float db_gain(float db, float floor_db) { return db <= floor_db + 1e-4f ? 0.f : gf_exp2(db * 0.16609640f); }

static void env_coefs(fb_t *s, chain_t *c)
{
    const float *v = c->pv;
    float k = c->time_k, sr = s->sr;
    float a = v[FB_P_AA] * k;
    c->att_c = a * sr < 1.f ? 0.f : expf(-1.4663f / (a * sr)); /* 0 -> 1 on the way to 1.3 */
    c->dec_c = gf_decay_coef(v[FB_P_AD] * k, sr);
    c->rel_c = gf_decay_coef(v[FB_P_AR] * k, sr);
    c->sus = v[FB_P_AS];
}

/* ------------------------------------------------------------------------------------------ */
/* control rate                                                                                */

static void part_control(fb_t *s, part_t *p, uint8_t part)
{
    const float *v = p->vm;
    bool wrapped = false;
    if ((int)v[FB_P_LSYNC] == FB_LSYNC_BEAT) {
        /* latched to the song position: phase 0 on every division from the top of the song */
        int di = (int)v[FB_P_LDIV];
        float x = s->beat / fb_ldiv_beats[di < 0 ? 0 : di >= FB_NUM_LDIVS ? FB_NUM_LDIVS - 1 : di];
        x -= floorf(x);
        wrapped = x < p->lfo_ph;
        p->lfo_ph = x;
    } else {
        p->lfo_ph += v[FB_P_LRATE] * s->T;
        if (p->lfo_ph >= 1.f) {
            p->lfo_ph -= floorf(p->lfo_ph);
            wrapped = true;
        }
    }
    if (wrapped) {
        p->sh_prev = p->sh;
        p->sh = gf_rng_bi(&p->rng);
    }
    float ph = p->lfo_ph, x;
    switch ((int)v[FB_P_LSHAPE]) {
    case FB_LFO_SINE: x = sinf(GF_TWO_PI * ph); break;
    case FB_LFO_SAW: x = 1.f - 2.f * ph; break;
    case FB_LFO_SQUARE: x = ph < 0.5f ? 1.f : -1.f; break;
    case FB_LFO_SH: x = p->sh; break;
    case FB_LFO_DRIFT: x = p->sh_prev + (p->sh - p->sh_prev) * (0.5f - 0.5f * cosf(GF_PI * ph)); break;
    default: x = 1.f - fabsf(4.f * ph - 2.f); break; /* triangle */
    }
    float delay = v[FB_P_LDELAY];
    p->lfo_fade = delay > 0.001f ? gf_clampf(p->lfo_fade + s->T / delay, 0.f, 1.f) : 1.f;
    p->lfo_raw = x;
    p->lfo = x * p->lfo_fade;

    /* Vintage wow (0.5 Hz) and flutter (6.3 Hz), semitones at full vintage */
    p->wow_ph += 0.5f * s->T;
    p->flut_ph += 6.3f * s->T;
    if (p->wow_ph >= 1.f) p->wow_ph -= 1.f;
    if (p->flut_ph >= 1.f) p->flut_ph -= 1.f;
    p->wow = 0.09f * sinf(GF_TWO_PI * p->wow_ph) + 0.02f * sinf(GF_TWO_PI * p->flut_ph);

    p->gain_t = gf_part_audible(v[FB_P_ON] >= 0.5f, v[FB_P_MUTE] >= 0.5f, v[FB_P_SAFE] >= 0.5f, s->solo, part)
                    ? db_gain(v[FB_P_LEVEL], -60.f)
                    : 0.f;
    p->dgain = (p->gain_t - p->gain) * (1.f / FB_CTRL);
}

static void chain_control(fb_t *s, chain_t *c);

static void set_voice_slot(void *ctx, const struct gf_param *p, float v)
{
    if (p->flags & GF_PF_VOICE) ((float *)ctx)[p->slot] = v;
}

/* The settings a voice of `part` plays with `lock`: the part's, then the lock on top. */
static void lock_values(const fb_t *s, uint8_t part, uint8_t lock, float *out, bool with_patch)
{
    memcpy(out, s->part[part].v, sizeof(float) * FB_NP);
    if (!lock || lock > FB_LOCKS) return;
    const fb_lock_t *l = &s->km.lock[lock - 1];
    if (l->kind == FB_LOCK_PATCH && with_patch) {
        fb_patch_values(l->patch, set_voice_slot, out);
    } else if (l->kind == FB_LOCK_OVERRIDES_KIND) {
        for (uint8_t i = 0; i < l->count; i++) out[l->slot[i]] = l->value[i];
    }
}

static void chain_begin(fb_t *s, chain_t *c, uint8_t part, uint8_t note, uint8_t vel, uint8_t side, uint32_t voice,
                        float from, uint8_t lock)
{
    part_t *p = &s->part[part];
    c->state = ST_ON;
    c->part = part;
    c->note = note;
    c->side = side;
    c->voice = voice;
    c->age = ++s->age_counter;
    c->sustained = 0;
    c->pend = 0;
    c->lock = lock;
    if (lock) {
        lock_values(s, part, lock, c->overlay, true);
        c->pv = c->overlay;
    } else {
        c->pv = p->v;
    }
    c->pitch = from;
    c->target = note;
    c->vel01 = vel * (1.f / 127.f);
    c->astage = ENV_ATT;
    c->fstage = ENV_ATT;
    c->aenv = 0.f;
    c->fenv = 0.f;
    float motion = c->pv[FB_P_SMOTION];
    c->time_k = (1.f + motion * 0.25f * gf_rng_bi(&c->rng)) * (1.f + c->pv[FB_P_VINTAGE] * 0.3f * c->tol[3]);
    switch ((int)c->pv[FB_P_PHASE]) {
    case FB_PHASE_RANDOM:
        for (int k = 0; k < FB_SAWS; k++) c->ph[k] = gf_rng_uni(&c->rng);
        c->sub_ph = gf_rng_uni(&c->rng);
        break;
    case FB_PHASE_RESET:
        for (int k = 0; k < FB_SAWS; k++) c->ph[k] = 0.f;
        c->sub_ph = 0.f;
        break;
    default: break; /* free running: keep */
    }
    memset(&c->lad, 0, sizeof c->lad);
    memset(&c->svf, 0, sizeof c->svf);
    c->fade = 1.f;
    c->g_left = 0;
    c->g_gain = 1.f;
    c->fresh = 1;
    chain_control(s, c);
}

static void chain_free(chain_t *c)
{
    c->state = ST_FREE;
    c->pend = 0;
}

static void chain_control(fb_t *s, chain_t *c)
{
    if (c->state == ST_FADE && c->fade <= 0.f) {
        if (!c->pend) {
            chain_free(c);
            return;
        }
        chain_begin(s, c, c->pend_part, c->pend_note, c->pend_vel, c->pend_side, c->pend_voice, c->pend_from,
                    c->pend_lock);
        return; /* chain_begin ran the control update */
    }
    if (c->state == ST_REL && c->astage == ENV_REL && c->aenv < 1e-4f) {
        chain_free(c);
        return;
    }
    part_t *p = &s->part[c->part];
    if (c->lock && s->km.lock[c->lock - 1].kind == FB_LOCK_OVERRIDES_KIND)
        lock_values(s, c->part, c->lock, c->overlay, false); /* follows the part's knobs, overrides on top */
    const float *v = c->pv;
    float mv[FB_NP];
    if (gf_mod_on(&s->mod, c->part)) v = c->pv == p->v ? p->vm : gf_mod_view(&s->mod, c->part, c->pv, mv, FB_NP);
    float motion = v[FB_P_SMOTION], vin = v[FB_P_VINTAGE];
    float drift = v[FB_P_DRIFT] + vin * 0.8f; /* Vintage ages the whole voice: more drift, ... */

    /* motion walks (Ornstein-Uhlenbeck: wander, pulled back to 0; ~unit spread) */
    float th = gf_clampf(GF_TWO_PI * v[FB_P_SRATE] * s->T, 0.f, 0.5f);
    float sig = sqrtf(2.f * th) * 1.7320508f;
    for (int j = 0; j < 5; j++) c->w[j] = gf_clampf(c->w[j] + sig * gf_rng_bi(&c->rng) - th * c->w[j], -2.5f, 2.5f);

    /* glide (the voice's own setting: a key-map lock can change it) */
    if (c->pitch != c->target) {
        float glide = v[FB_P_GLIDE];
        float gc = glide > 0.0005f ? expf(-3.f * s->T / glide) : 0.f;
        c->pitch = c->target + (c->pitch - c->target) * gc;
        if (fabsf(c->pitch - c->target) < 0.001f) c->pitch = c->target;
    }

    /* pitch */
    float note = c->pitch + v[FB_P_OCTAVE] * 12.f + v[FB_P_TUNE] + v[FB_P_FINE] * 0.01f + p->bend +
                 p->lfo * v[FB_P_LPITCH] + p->lfo_raw * p->wheel * v[FB_P_WHEEL] +
                 (drift * 0.07f + motion * 0.12f) * c->w[0] +
                 vin * (0.15f * c->tol[0] + p->wow); /* ... its own tuning, wow and flutter, ... */
    float inc0 = gf_note_hz(note) * s->inv_sr;
    if (inc0 > 0.45f) inc0 = 0.45f;
    float d = gf_clampf(v[FB_P_DETUNE] + motion * 0.12f * c->w[4] + v[FB_P_LDET] * 0.5f * p->lfo + vin * 0.06f * c->tol[1],
                        0.f, 1.f);
    float dc = detune_curve(d);
    int ns = 1 + 2 * (int)v[FB_P_SAWS];
    if (ns > FB_SAWS) ns = FB_SAWS;
    c->nsaws = (uint8_t)ns;
    for (int k = 0; k < ns; k++) {
        float inc = inc0 * (1.f + k_saw_offset[k] * dc);
        c->inc[k] = inc > 0.49f ? 0.49f : inc;
    }
    float m = v[FB_P_MIX];
    float cg = -0.55366f * m + 0.99785f, sgn = -0.73764f * m * m + 1.2841f * m + 0.044372f;
    if (ns == 1) {
        c->sg[0] = 0.55f;
    } else {
        float norm = 0.55f / sqrtf(cg * cg + (float)(ns - 1) * sgn * sgn);
        c->sg[0] = cg * norm;
        for (int k = 1; k < ns; k++) c->sg[k] = sgn * norm;
    }
    c->sub_inc = inc0 * 0.5f;
    c->sub_g = v[FB_P_SUB] * 0.5f;
    c->noise_g = v[FB_P_NOISE] * 0.6f + vin * vin * 0.025f; /* ... a little hiss, through the filter ... */

    /* drive / fold */
    float dr = gf_clampf(v[FB_P_DRIVE] + motion * 0.1f * c->w[3], 0.f, 1.f);
    c->drv = 0.85f + 14.f * dr * dr;
    c->bias = 0.05f + 0.3f * dr;
    c->bias_out = gf_tanh(c->bias);
    c->fold = v[FB_P_FOLD];

    /* glitch: events start at random (more often, the higher it's set) and last 3..40 periods:
     * a dropout, a sample-and-hold decimation, or a 2-bit crunch burst. Each chain has its own,
     * so a stereo voice's sides stutter apart. */
    float gl = v[FB_P_FZGLITCH];
    if (c->g_left) {
        c->g_left--;
    } else if (gl > 0.f && gf_rng_uni(&c->rng) < gl * gl * 0.03f) {
        c->g_mode = (uint8_t)(gf_rng_next(&c->rng) % 3u);
        c->g_left = 3u + gf_rng_next(&c->rng) % 38u;
        c->g_hold = 4u + gf_rng_next(&c->rng) % 36u;
    }
    c->glitching = gl > 0.f || c->g_gain < 0.999f;

    /* filter envelope, at the control rate */
    {
        float k = c->time_k, r = 1.f / s->T;
        float target, coef;
        switch (c->fstage) {
        case ENV_ATT: {
            float a = v[FB_P_FA] * k * r;
            coef = a < 1.f ? 0.f : expf(-1.4663f / a);
            c->fenv = 1.3f + (c->fenv - 1.3f) * coef;
            if (c->fenv >= 1.f) {
                c->fenv = 1.f;
                c->fstage = ENV_DEC;
            }
            break;
        }
        case ENV_DEC:
            target = v[FB_P_FS];
            coef = gf_decay_coef(v[FB_P_FD] * k, r);
            c->fenv = target + (c->fenv - target) * coef;
            break;
        default: c->fenv *= gf_decay_coef(v[FB_P_FR] * k, r); break;
        }
    }

    /* cutoff, in notes */
    float cut = 69.f + 12.f * log2f(v[FB_P_CUTOFF] * (1.f / 440.f)) + v[FB_P_FKEY] * (c->pitch + v[FB_P_OCTAVE] * 12.f + v[FB_P_TUNE] - 60.f) +
                v[FB_P_FENV] * 72.f * c->fenv + v[FB_P_FVEL] * 36.f * (c->vel01 - 1.f) + p->lfo * v[FB_P_LCUT] +
                p->at * v[FB_P_AT] + p->bright + (drift * 1.2f + motion * 4.f) * c->w[1] +
                vin * (3.f * c->tol[2] - 5.f); /* ... its own cutoff, and softer highs */
    float g = gf_tpt_g(gf_note_hz(gf_clampf(cut, 0.f, 140.f - 22.f * vin)), s->sr);
    float reso = v[FB_P_RESO];
    if ((int)v[FB_P_FMODE] == FB_FILTER_LP24) {
        float Gt = g / (1.f + g);
        if (c->fresh) {
            c->G = Gt;
            c->dG = 0.f;
        } else {
            c->dG = (Gt - c->G) * (1.f / FB_CTRL);
        }
        c->kres = 4.1f * reso;
    } else {
        gf_svf_coef_t t = gf_svf_coef(g, reso);
        if (c->fresh) {
            c->sc = t;
            memset(&c->dsc, 0, sizeof c->dsc);
        } else {
            c->dsc.a1 = (t.a1 - c->sc.a1) * (1.f / FB_CTRL);
            c->dsc.a2 = (t.a2 - c->sc.a2) * (1.f / FB_CTRL);
            c->dsc.a3 = (t.a3 - c->sc.a3) * (1.f / FB_CTRL);
            c->dsc.k = (t.k - c->sc.k) * (1.f / FB_CTRL);
        }
    }

    /* amp: velocity, tremolo and pan, folded into the two output gains */
    float vel = 1.f - v[FB_P_AVEL] * (1.f - c->vel01 * c->vel01);
    float trem = 1.f - v[FB_P_LAMP] * 0.5f * (1.f + p->lfo);
    float amp = 0.42f * vel * trem * (c->side == SIDE_MONO ? 1.f : 0.70710678f);
    float side = c->side == SIDE_L ? -1.f : c->side == SIDE_R ? 1.f : 0.f;
    float pan = gf_clampf(v[FB_P_PAN] + side * v[FB_P_SWIDTH] + motion * 0.3f * c->w[2], -1.f, 1.f);
    float a = (pan + 1.f) * (GF_PI * 0.25f);
    float glt = cosf(a) * amp, grt = sinf(a) * amp;
    if (c->fresh) {
        c->gl = glt;
        c->gr = grt;
        c->dgl = c->dgr = 0.f;
    } else {
        c->dgl = (glt - c->gl) * (1.f / FB_CTRL);
        c->dgr = (grt - c->gr) * (1.f / FB_CTRL);
    }
    env_coefs(s, c);
    c->fresh = 0;
}

/* ------------------------------------------------------------------------------------------ */
/* audio rate                                                                                  */

static void chain_render(chain_t *c, float *bl, float *br, uint32_t n)
{
    const int ns = c->nsaws;
    const int mode = (int)c->pv[FB_P_FMODE];
    const float fstep = c->state == ST_FADE ? FADE_STEP : 0.f;
    float fade = c->fade;
    for (uint32_t i = 0; i < n; i++) {
        float x = 0.f;
        for (int k = 0; k < ns; k++) {
            float dt = c->inc[k];
            float t = c->ph[k] + dt;
            if (t >= 1.f) t -= 1.f;
            c->ph[k] = t;
            x += c->sg[k] * (2.f * t - 1.f - gf_polyblep(t, dt));
        }
        if (c->sub_g > 0.f) {
            float t = c->sub_ph + c->sub_inc;
            if (t >= 1.f) t -= 1.f;
            c->sub_ph = t;
            x += c->sub_g * (2.f * t - 1.f - gf_polyblep(t, c->sub_inc));
        }
        if (c->noise_g > 0.f) x += c->noise_g * gf_rng_bi(&c->rng);

        /* drive (asymmetric soft clip), fold */
        x = gf_tanh(x * c->drv + c->bias) - c->bias_out;
        if (c->fold > 0.f) x += c->fold * (gf_fold(x * (1.f + 3.f * c->fold)) - x);
        if (c->glitching) {
            float target = c->g_left && c->g_mode == 0 ? 0.f : 1.f;
            uint32_t hold = !c->g_left ? 1u : c->g_mode == 1 ? c->g_hold : c->g_mode == 2 ? 3u : 1u;
            c->g_gain += (target - c->g_gain) * 0.02f;
            if (hold > 1u) {
                if (++c->g_cnt >= hold) {
                    c->g_cnt = 0;
                    c->g_val = c->g_mode == 2 ? floorf(x * 2.f + 0.5f) * 0.5f : x;
                }
                x = c->g_val;
            }
            x *= c->g_gain;
        }

        /* filter */
        float y;
        if (mode == FB_FILTER_LP24) {
            c->G += c->dG;
            y = gf_ladder_tick(&c->lad, x * (1.f + 0.6f * c->kres * 0.25f), c->G, c->kres);
        } else {
            c->sc.a1 += c->dsc.a1;
            c->sc.a2 += c->dsc.a2;
            c->sc.a3 += c->dsc.a3;
            c->sc.k += c->dsc.k;
            float lp, bp, hp;
            gf_svf_tick(&c->svf, &c->sc, x, &lp, &bp, &hp);
            y = mode == FB_FILTER_LP12 ? lp : mode == FB_FILTER_BP12 ? bp * 1.4f : hp;
        }

        /* amp envelope */
        switch (c->astage) {
        case ENV_ATT:
            c->aenv = 1.3f + (c->aenv - 1.3f) * c->att_c;
            if (c->aenv >= 1.f) {
                c->aenv = 1.f;
                c->astage = ENV_DEC;
            }
            break;
        case ENV_DEC: c->aenv = c->sus + (c->aenv - c->sus) * c->dec_c; break;
        default: c->aenv *= c->rel_c; break;
        }
        fade -= fstep;
        if (fade < 0.f) fade = 0.f;
        y *= c->aenv * fade;

        c->gl += c->dgl;
        c->gr += c->dgr;
        bl[i] += y * c->gl;
        br[i] += y * c->gr;
    }
    c->fade = fade;
    c->lad.s[0] = gf_flush(c->lad.s[0]);
    c->lad.s[1] = gf_flush(c->lad.s[1]);
    c->lad.s[2] = gf_flush(c->lad.s[2]);
    c->lad.s[3] = gf_flush(c->lad.s[3]);
    c->svf.ic1 = gf_flush(c->svf.ic1);
    c->svf.ic2 = gf_flush(c->svf.ic2);
}

/* Fuzz, crush, tone, level; into the dry bus and the sends. (Glitch is per voice, before the filter.)
 * Crush = a sample hold (a lower rate) of fewer bits. Bare steps put images and bit noise all the
 * way up to the old Nyquist (the "sibilance" that cut through every other part: user,
 * 2026-11-24), so a 24 dB/oct low-pass at ~0.4 x the new rate follows the hold, and the Tone knob
 * comes after the crush. */
static void part_fx(fb_t *s, part_t *p, float *bl, float *br, uint32_t n)
{
    const float *v = p->vm;
    float mix = v[FB_P_FZMIX];
    float pk = p->peak;
    if (mix > 0.f) {
        float drive = v[FB_P_FZDRIVE], crush = v[FB_P_FZCRUSH];
        float fzg = 1.f + 60.f * drive * drive;
        float tone_hz = 500.f * gf_exp2(v[FB_P_FZTONE] * 4.7f); /* 500 Hz .. 13 kHz */
        float tg = gf_tpt_g(tone_hz, s->sr);
        float tG = tg / (1.f + tg);
        float dcc = 1.f - expf(-GF_TWO_PI * 12.f * s->inv_sr);
        float levels = gf_exp2(14.f - 10.f * crush); /* 14 bits .. 4 bits */
        uint32_t hold = crush > 0.f ? 1u + (uint32_t)(crush * crush * 20.f * s->sr * (1.f / 48000.f)) : 1u;
        gf_svf_coef_t aac = gf_svf_coef(gf_tpt_g(gf_clampf(0.4f * s->sr / (float)hold, 20.f, 0.45f * s->sr), s->sr), 0.3f);
        float makeup = 0.5f / (1.f + drive);
        float *b[2] = {bl, br};
        for (int ch = 0; ch < 2; ch++) {
            float *x = b[ch];
            float dcs = p->dc[ch], hl = p->hold[ch];
            uint32_t hn = p->hold_n;
            for (uint32_t i = 0; i < n; i++) {
                float dry = x[i];
                float w = gf_tanh(dry * fzg + 0.1f) - 0.0996680f;
                w = gf_tanh(2.2f * w + 0.4f * fabsf(w));
                dcs += (w - dcs) * dcc;
                w -= dcs;
                if (crush > 0.f) {
                    if (++hn >= hold) { /* a new sample, at the lower rate and depth */
                        hn = 0;
                        hl = floorf(w * levels + 0.5f) / levels;
                    }
                    w = hl;
                    if (hold > 1u) { /* steps (rate and depth) band-limited to the new rate */
                        float lp, bp, hp;
                        gf_svf_tick(&p->aa[ch][0], &aac, w, &lp, &bp, &hp);
                        gf_svf_tick(&p->aa[ch][1], &aac, lp, &w, &bp, &hp);
                    }
                }
                w = gf_onepole_lp(&p->tone[ch], w, tG);
                x[i] = dry + mix * (w * makeup - dry);
            }
            p->dc[ch] = gf_flush(dcs);
            p->hold[ch] = hl;
            if (ch == 1) p->hold_n = hn;
            p->tone[ch].s = gf_flush(p->tone[ch].s);
            for (int k = 0; k < 2; k++) {
                p->aa[ch][k].ic1 = gf_flush(p->aa[ch][k].ic1);
                p->aa[ch][k].ic2 = gf_flush(p->aa[ch][k].ic2);
            }
        }
    }
    gf_mod_tap(&s->mod, (uint8_t)(p - s->part), bl, br, n); /* pre-fader: a source (a muted ghost kick ducks), its copy out */
    float chs = v[FB_P_CHORUS], rvs = v[FB_P_REVERB];
    float gain = p->gain, dg = p->dgain;
    for (uint32_t i = 0; i < n; i++) {
        gain += dg;
        float l = bl[i] * gain, r = br[i] * gain;
        float a = fabsf(l) > fabsf(r) ? fabsf(l) : fabsf(r);
        if (a > pk) pk = a;
        s->dry[0][i] += l;
        s->dry[1][i] += r;
        s->sch[0][i] += l * chs;
        s->sch[1][i] += r * chs;
        s->srv[0][i] += l * rvs;
        s->srv[1][i] += r * rvs;
    }
    p->gain = gain;
    p->peak = pk;
}

static void chorus(fb_t *s, uint32_t n)
{
    float rate = s->gv[FB_G_CHRATE], depth = s->gv[FB_G_CHDEPTH], level = s->gv[FB_G_CHLEVEL];
    float base = 0.0065f * s->sr, mod = 0.0045f * s->sr * depth;
    for (uint32_t i = 0; i < n; i++) {
        s->ch_ph += rate * s->inv_sr;
        if (s->ch_ph >= 1.f) s->ch_ph -= 1.f;
        for (int ch = 0; ch < 2; ch++) {
            float ph = s->ch_ph + (ch ? 0.25f : 0.f);
            if (ph >= 1.f) ph -= 1.f;
            float tri = 1.f - fabsf(4.f * ph - 2.f); /* -1..1 */
            float d = base + mod * (0.5f + 0.5f * tri);
            s->ch_buf[ch][s->ch_w] = s->sch[ch][i];
            float rp = (float)s->ch_w - d;
            while (rp < 0.f) rp += CHORUS_LEN;
            uint32_t i0 = (uint32_t)rp;
            float f = rp - (float)i0;
            float a = s->ch_buf[ch][i0 & (CHORUS_LEN - 1)], b = s->ch_buf[ch][(i0 + 1) & (CHORUS_LEN - 1)];
            s->dry[ch][i] += (a + (b - a) * f) * level;
        }
        s->ch_w = (s->ch_w + 1) & (CHORUS_LEN - 1);
    }
}

#if FB_REVERB
static void reverb_tune(fb_t *s)
{
    float size = s->gv[FB_G_RVSIZE];
    float rt60 = 0.35f + size * size * 7.f;
    for (int i = 0; i < REV_LINES; i++) s->rv_gain[i] = powf(10.f, -3.f * (float)s->rv_len[i] / (s->sr * rt60));
    float fc = 1500.f + 16000.f * (1.f - s->gv[FB_G_RVDAMP]) * (1.f - s->gv[FB_G_RVDAMP]);
    s->rv_damp = 1.f - expf(-GF_TWO_PI * fc * s->inv_sr);
    s->rv_size_seen = size + 10.f * s->gv[FB_G_RVDAMP];
}

static void reverb(fb_t *s, uint32_t n)
{
    float level = s->gv[FB_G_RVLEVEL];
    if (s->rv_size_seen != s->gv[FB_G_RVSIZE] + 10.f * s->gv[FB_G_RVDAMP]) reverb_tune(s);
    float y[REV_LINES];
    for (uint32_t i = 0; i < n; i++) {
        float sum = 0.f;
        for (int k = 0; k < REV_LINES; k++) {
            uint32_t rp = s->rv_w[k];
            float o = s->rv_buf[k][rp];
            s->rv_lp[k] = gf_flush(s->rv_lp[k] + (o - s->rv_lp[k]) * s->rv_damp); /* per sample: a bright damp decays ~10x a sample */
            y[k] = s->rv_lp[k] * s->rv_gain[k];
            sum += y[k];
        }
        sum *= 0.25f; /* Householder: y - 2/N sum */
        float inl = s->srv[0][i] * 0.3f, inr = s->srv[1][i] * 0.3f;
        float ol = 0.f, or_ = 0.f;
        for (int k = 0; k < REV_LINES; k++) {
            float fb = y[k] - sum;
            s->rv_buf[k][s->rv_w[k]] = gf_flush(fb + ((k & 1) ? inr : inl));
            if (++s->rv_w[k] >= s->rv_len[k]) s->rv_w[k] = 0;
            if (k & 1) or_ += y[k];
            else ol += y[k];
        }
        s->dry[0][i] += ol * 0.35f * level;
        s->dry[1][i] += or_ * 0.35f * level;
    }
    for (int k = 0; k < REV_LINES; k++) s->rv_lp[k] = gf_flush(s->rv_lp[k]);
}
#endif

static void render_span(fb_t *s, float *outl, float *outr, uint32_t n)
{
    for (int pi = 0; pi < GF_PARTS; pi++) s->part[pi].voices = 0;
    for (int ci = 0; ci < FB_CHAINS; ci++) {
        chain_t *c = &s->chain[ci];
        if (c->state != ST_FREE) {
            s->part[c->part].voices++;
            s->part[c->part].tail = PART_TAIL;
        }
    }
    for (int pi = 0; pi < GF_PARTS; pi++) {
        if (s->part[pi].tail) {
            memset(s->bus[pi][0], 0, n * sizeof(float));
            memset(s->bus[pi][1], 0, n * sizeof(float));
        }
    }
    for (int ci = 0; ci < FB_CHAINS; ci++) {
        chain_t *c = &s->chain[ci];
        if (c->state != ST_FREE) chain_render(c, s->bus[c->part][0], s->bus[c->part][1], n);
    }
    memset(s->dry, 0, sizeof s->dry);
    memset(s->sch, 0, sizeof s->sch);
    memset(s->srv, 0, sizeof s->srv);
    for (int pi = 0; pi < GF_PARTS; pi++) {
        if (s->part[pi].tail) part_fx(s, &s->part[pi], s->bus[pi][0], s->bus[pi][1], n);
    }
    chorus(s, n);
#if FB_REVERB
    reverb(s, n);
#endif
    float mt = db_gain(s->gv[FB_G_MASTER], -60.f);
    float mstep = (mt - s->mgain) * (1.f / FB_CTRL);
    const float thr = 0.89f; /* -1 dB */
    const float rel = 1.f - expf(-1.f / (0.12f * s->sr));
    float pl = s->out_peak[0], pr = s->out_peak[1];
    for (uint32_t i = 0; i < n; i++) {
        s->mgain += mstep;
        float l = s->dry[0][i] * s->mgain, r = s->dry[1][i] * s->mgain;
        float pk = fabsf(l) > fabsf(r) ? fabsf(l) : fabsf(r);
        float want = pk > thr ? thr / pk : 1.f;
        if (want < s->lim) s->lim = want;
        else s->lim += (1.f - s->lim) * rel;
        l = gf_clampf(l * s->lim, -1.f, 1.f);
        r = gf_clampf(r * s->lim, -1.f, 1.f);
        if (fabsf(l) > pl) pl = fabsf(l);
        if (fabsf(r) > pr) pr = fabsf(r);
        outl[i] = l;
        outr[i] = r;
    }
    s->out_peak[0] = pl;
    s->out_peak[1] = pr;
}

/* ------------------------------------------------------------------------------------------ */
/* voices                                                                                      */

static int find_free(fb_t *s)
{
    for (int i = 0; i < s->pool; i++) {
        if (s->chain[i].state == ST_FREE) return i;
    }
    return -1;
}

/* A chain to take over: one already fading, else the oldest released one in this part, the
 * oldest in this part, the oldest released anywhere, the oldest anywhere (own_part: only this
 * part's). Its voice fades. */
static int steal(fb_t *s, uint8_t part, bool own_part)
{
    int best = -1, best_rank = 99;
    uint32_t best_age = 0;
    for (int i = 0; i < s->pool; i++) {
        chain_t *c = &s->chain[i];
        if (c->state == ST_FREE || c->pend) continue;
        if (own_part && c->part != part) continue;
        int rank = c->state == ST_FADE ? 0 : c->part == part ? (c->state == ST_REL ? 1 : 2) : (c->state == ST_REL ? 3 : 4);
        if (rank < best_rank || (rank == best_rank && c->age < best_age)) {
            best = i;
            best_rank = rank;
            best_age = c->age;
        }
    }
    if (best < 0) return -1;
    chain_t *v = &s->chain[best];
    if (v->state != ST_FADE) {
        s->steals++;
        uint32_t voice = v->voice;
        for (int i = 0; i < FB_CHAINS; i++) {
            chain_t *c = &s->chain[i];
            if (c->state != ST_FREE && c->state != ST_FADE && c->voice == voice) c->state = ST_FADE;
        }
    }
    return best;
}

static void voice_start(fb_t *s, uint8_t part, uint8_t note, uint8_t vel, uint8_t lock)
{
    part_t *p = &s->part[part];
    float lv[FB_NP];
    const float *v = p->v;
    if (lock) {
        lock_values(s, part, lock, lv, true);
        v = lv;
    }
    bool stereo = (int)v[FB_P_VMODE] == FB_VOICE_STEREO && FB_CHAINS >= 2;
    int need = stereo ? 2 : 1;
    /* a part holds at most part_chains: past that it steals from itself, not its neighbours */
    int held = 0;
    for (int i = 0; i < s->pool; i++) {
        const chain_t *c = &s->chain[i];
        if (c->state != ST_FREE && c->part == part && c->state != ST_FADE) held++;
        if (c->pend && c->pend_part == part) held++;
    }
    int own = held + need - (int)s->part_chains; /* chains it must take from itself */
    uint32_t voice = ++s->voice_counter;
    float from = (v[FB_P_GLIDE] > 0.0005f && p->last_note >= 0) ? (float)p->last_note : (float)note;
    for (int k = 0; k < need; k++) {
        uint8_t side = stereo ? (k == 0 ? SIDE_L : SIDE_R) : SIDE_MONO;
        int ci = own > k ? -1 : find_free(s);
        if (ci >= 0) {
            chain_begin(s, &s->chain[ci], part, note, vel, side, voice, from, lock);
            continue;
        }
        ci = steal(s, part, own > k);
        if (ci < 0) return;
        chain_t *c = &s->chain[ci];
        c->pend = 1;
        c->pend_part = part;
        c->pend_note = note;
        c->pend_vel = vel;
        c->pend_side = side;
        c->pend_voice = voice;
        c->pend_from = from;
        c->pend_lock = lock;
    }
}

static void chain_release(chain_t *c)
{
    if (c->state != ST_ON) return;
    c->state = ST_REL;
    c->astage = ENV_REL;
    c->fstage = ENV_REL;
    c->sustained = 0;
}

static bool sounding(const chain_t *c, uint8_t part)
{
    return c->part == part && (c->state == ST_ON || c->state == ST_REL);
}

/* Mono modes: the part's one voice (its newest), or none. */
static uint32_t mono_voice(fb_t *s, uint8_t part)
{
    uint32_t voice = 0, age = 0;
    for (int i = 0; i < FB_CHAINS; i++) {
        chain_t *c = &s->chain[i];
        if (sounding(c, part) && c->age >= age) {
            age = c->age;
            voice = c->voice;
        }
    }
    return voice;
}

static void stack_remove(part_t *p, uint8_t note)
{
    uint8_t j = 0;
    for (uint8_t i = 0; i < p->nstack; i++) {
        if (p->stack[i] != note) {
            p->stack_vel[j] = p->stack_vel[i];
            p->stack[j++] = p->stack[i];
        }
    }
    p->nstack = j;
}

static void mono_move(fb_t *s, uint8_t part, uint32_t voice, uint8_t note, uint8_t vel, bool retrigger)
{
    for (int i = 0; i < FB_CHAINS; i++) {
        chain_t *c = &s->chain[i];
        if (c->voice != voice || !sounding(c, part)) continue;
        c->note = note;
        c->target = note;
        if (c->pv[FB_P_GLIDE] <= 0.0005f) c->pitch = note;
        if (retrigger || c->state == ST_REL) {
            c->state = ST_ON;
            c->astage = ENV_ATT;
            c->fstage = ENV_ATT;
            c->vel01 = vel * (1.f / 127.f);
        }
        c->sustained = 0;
    }
}

static void fb_note_off(void *st, uint8_t part, uint8_t note);

static void fb_note_on(void *st, uint8_t part, uint8_t note, uint8_t vel)
{
    fb_t *s = st;
    if (part >= GF_PARTS || note > 127) return;
    if (gf_nudge_defer(&s->nudge, &fb_engine, s, part, 0x90, note, vel)) return;
    if (vel == 0) {
        fb_note_off(st, part, note);
        return;
    }
    part_t *p = &s->part[part];
    if (p->v[FB_P_ON] < 0.5f) return; /* disabled: plays nothing */
    if (p->nkeys == 0) {
        if ((int)p->v[FB_P_LSYNC] == 1) p->lfo_ph = 0.f;
        p->lfo_fade = 0.f;
    }
    if (!(p->keys[note >> 3] & (1u << (note & 7)))) {
        p->keys[note >> 3] |= (uint8_t)(1u << (note & 7));
        p->nkeys++;
    }
    uint8_t locks[FB_KM_HITS];
    uint8_t hits = fb_keymap_resolve(&s->km, part, note, vel, locks);
    if (hits == 0) {
        locks[0] = 0;
        hits = 1;
    }
    int mode = (int)p->v[FB_P_PLAY];
    if (mode != FB_PLAY_POLY) {
        stack_remove(p, note);
        if (p->nstack == 16) stack_remove(p, p->stack[0]);
        p->stack_vel[p->nstack] = vel;
        p->stack[p->nstack++] = note;
        uint32_t voice = mono_voice(s, part);
        if (voice) mono_move(s, part, voice, note, vel, mode == FB_PLAY_MONO);
        else voice_start(s, part, note, vel, locks[0]);
        p->last_note = note;
        return;
    }
    /* the same note again: the old one gives way */
    for (int i = 0; i < FB_CHAINS; i++) {
        chain_t *c = &s->chain[i];
        if (c->part == part && c->note == note && c->state == ST_ON) chain_release(c);
    }
    for (uint8_t i = 0; i < hits; i++) voice_start(s, part, note, vel, locks[i]);
    p->last_note = note;
}

static void fb_note_off(void *st, uint8_t part, uint8_t note)
{
    fb_t *s = st;
    if (part >= GF_PARTS || note > 127) return;
    if (gf_nudge_defer(&s->nudge, &fb_engine, s, part, 0x80, note, 0)) return;
    part_t *p = &s->part[part];
    if (p->keys[note >> 3] & (1u << (note & 7))) {
        p->keys[note >> 3] &= (uint8_t)~(1u << (note & 7));
        if (p->nkeys) p->nkeys--;
    }
    if ((int)p->v[FB_P_PLAY] != FB_PLAY_POLY) {
        stack_remove(p, note);
        uint32_t voice = mono_voice(s, part);
        if (!voice) return;
        bool is_sounding = false;
        for (int i = 0; i < FB_CHAINS; i++) {
            chain_t *c = &s->chain[i];
            if (c->voice == voice && sounding(c, part) && c->note == note) is_sounding = true;
        }
        if (!is_sounding) return;
        if (p->nstack) {
            uint8_t top = p->stack[p->nstack - 1];
            mono_move(s, part, voice, top, p->stack_vel[p->nstack - 1], false);
            p->last_note = top;
            return;
        }
        for (int i = 0; i < FB_CHAINS; i++) {
            chain_t *c = &s->chain[i];
            if (c->voice != voice || c->state != ST_ON || c->part != part) continue;
            if (p->sustain) c->sustained = 1;
            else chain_release(c);
        }
        return;
    }
    for (int i = 0; i < FB_CHAINS; i++) {
        chain_t *c = &s->chain[i];
        if (c->part == part && c->note == note && c->state == ST_ON && !c->sustained) {
            if (p->sustain) c->sustained = 1;
            else chain_release(c);
        }
    }
}

static void release_part(fb_t *s, uint8_t part, bool hard)
{
    for (int i = 0; i < FB_CHAINS; i++) {
        chain_t *c = &s->chain[i];
        if (c->state == ST_FREE) continue;
        if (c->pend && c->pend_part == part) c->pend = 0;
        if (c->part != part) continue;
        if (hard) chain_free(c);
        else chain_release(c);
    }
    part_t *p = &s->part[part];
    p->nstack = 0;
    p->sustain = 0;
    memset(p->keys, 0, sizeof p->keys);
    p->nkeys = 0;
}

/* A part disabled: its voices fade out (no click) and free, its keys are forgotten. */
static void part_off(fb_t *s, uint8_t part)
{
    gf_nudge_drop(&s->nudge, part); /* its nudged notes still to come go too */
    for (int i = 0; i < FB_CHAINS; i++) {
        chain_t *c = &s->chain[i];
        if (c->state == ST_FREE) continue;
        if (c->pend && c->pend_part == part) c->pend = 0;
        if (c->part == part) c->state = ST_FADE;
    }
    part_t *p = &s->part[part];
    p->nstack = 0;
    p->sustain = 0;
    memset(p->keys, 0, sizeof p->keys);
    p->nkeys = 0;
}

static void fb_cc(void *st, uint8_t part, uint8_t ctrl, uint8_t val)
{
    fb_t *s = st;
    if (part >= GF_PARTS) return;
    if (gf_nudge_defer(&s->nudge, &fb_engine, s, part, 0xB0, ctrl, val)) return;
    part_t *p = &s->part[part];
    switch (ctrl) {
    case 1: p->wheel = val * (1.f / 127.f); break;
    case 64: {
        bool on = val >= 64;
        if (!on && p->sustain) {
            for (int i = 0; i < FB_CHAINS; i++) {
                chain_t *c = &s->chain[i];
                if (c->part == part && c->sustained) chain_release(c);
            }
        }
        p->sustain = on;
        break;
    }
    case 74: p->bright = ((float)val - 64.f) * (24.f / 64.f); break;
    case 120: release_part(s, part, true); break;
    case 121:
        p->wheel = 0.f;
        p->bend = 0.f;
        p->at = 0.f;
        p->bright = 0.f;
        fb_cc(st, part, 64, 0);
        break;
    case 123: release_part(s, part, false); break;
    default: break;
    }
}

static void fb_bend(void *st, uint8_t part, int16_t value)
{
    fb_t *s = st;
    if (part >= GF_PARTS) return;
    uint16_t b14 = (uint16_t)(value + 8192);
    if (gf_nudge_defer(&s->nudge, &fb_engine, s, part, 0xE0, b14 & 0x7F, (b14 >> 7) & 0x7F)) return;
    s->part[part].bend = (float)value * (1.f / 8192.f) * s->part[part].v[FB_P_BEND];
}

static void fb_pressure(void *st, uint8_t part, uint8_t value)
{
    fb_t *s = st;
    if (part >= GF_PARTS) return;
    if (gf_nudge_defer(&s->nudge, &fb_engine, s, part, 0xD0, value, 0)) return;
    s->part[part].at = value * (1.f / 127.f);
}

static void fb_all_off(void *st, bool hard)
{
    fb_t *s = st;
    gf_nudge_clear(&s->nudge); /* nudged notes still to come: gone too */
    for (uint8_t p = 0; p < GF_PARTS; p++) release_part(s, p, hard);
    if (hard) {
        memset(s->ch_buf, 0, sizeof s->ch_buf);
#if FB_REVERB
        memset(s->rv_buf, 0, sizeof s->rv_buf);
        memset(s->rv_lp, 0, sizeof s->rv_lp);
#endif
        for (int p = 0; p < GF_PARTS; p++) {
            part_t *pp = &s->part[p];
            memset(pp->tone, 0, sizeof pp->tone);
            memset(pp->aa, 0, sizeof pp->aa);
            pp->dc[0] = pp->dc[1] = pp->hold[0] = pp->hold[1] = 0.f;
            pp->tail = 0;
        }
        s->lim = 1.f;
    }
}

/* ------------------------------------------------------------------------------------------ */
/* the interface                                                                               */

/* The pool: the governor's limit, capped by "voices" (binaural voices = 2 chains). Chains above
 * it fade out and take no new notes. */
static void apply_pool(fb_t *s)
{
    int ci = (int)s->g[FB_G_VOICES];
    uint32_t cap = 2u * fb_voice_caps[ci < 0 ? 0 : ci >= FB_NUM_VOICE_CAPS ? FB_NUM_VOICE_CAPS - 1 : ci];
    uint16_t pool = s->chain_limit < cap ? s->chain_limit : (uint16_t)cap;
    if (pool < 1) pool = 1;
    s->pool = pool;
    for (int i = pool; i < FB_CHAINS; i++) {
        chain_t *c = &s->chain[i];
        if (c->state != ST_FREE && c->state != ST_FADE) c->state = ST_FADE;
        c->pend = 0;
    }
}

static void fb_set_param(void *st, uint16_t id, float plain)
{
    fb_t *s = st;
    uint8_t inst = 0;
    const gf_param_t *d = gf_param_find(&fb_params, id, &inst);
    if (!d) return;
    float v = gf_param_clamp(d, plain);
    if (d->scope == GF_SCOPE_PART) {
        part_t *p = &s->part[inst];
        if (d->slot == FB_P_ON && inst >= FB_MAX_PARTS) v = 0.f; /* this build plays fewer parts */
        if (d->slot == FB_P_ON && v < 0.5f && p->v[FB_P_ON] >= 0.5f) part_off(s, inst);
        p->v[d->slot] = v;
        if (d->slot == FB_P_BEND) p->bend = 0.f; /* re-scaled by the next bend message */
        if (d->slot == FB_P_SOLO) s->solo = gf_solo_set(s->solo, inst, v >= 0.5f);
        if (d->slot == FB_P_NUDGE) gf_nudge_set(&s->nudge, inst, (uint32_t)lroundf(v * s->sr));
        if (d->slot == FB_P_OUT) gf_mod_set_copy(&s->mod, inst, (uint8_t)v);
    } else {
        s->g[d->slot] = v;
        if (d->slot == FB_G_VOICES) apply_pool(s);
    }
}

static float fb_get_param(const void *st, uint16_t id)
{
    const fb_t *s = st;
    uint8_t inst = 0;
    const gf_param_t *d = gf_param_find(&fb_params, id, &inst);
    if (!d) return 0.f;
    return d->scope == GF_SCOPE_PART ? s->part[inst].v[d->slot] : s->g[d->slot];
}

static void fb_init(void *st, float sample_rate)
{
    fb_t *s = st;
    memset(s, 0, sizeof *s);
    if (sample_rate < 8000.f) sample_rate = 8000.f;
    if (sample_rate > (float)FB_MAX_SR) sample_rate = (float)FB_MAX_SR;
    s->sr = sample_rate;
    s->inv_sr = 1.f / sample_rate;
    s->T = (float)FB_CTRL / sample_rate;
    s->chain_limit = FB_CHAINS;
    s->pool = FB_CHAINS;
    s->part_chains = FB_PART_CHAINS;
    s->bps = 2.f; /* 120 BPM until a host's clock says otherwise */
    s->gv = s->g;
    for (int p = 0; p < GF_PARTS; p++) s->part[p].vm = s->part[p].v;
    gf_mod_init(&s->mod, sample_rate, FB_CTRL, &fb_params, fb_mod_dest_keys, FB_MOD_NDEST, fb_mod_mdest_keys, FB_MOD_NMDEST);
    for (size_t i = 0; i < fb_params.count; i++) {
        const gf_param_t *d = &fb_params.params[i];
        for (uint8_t k = 0; k < gf_param_instances(d); k++) fb_set_param(s, (uint16_t)(d->id + k), gf_param_default(d, k));
    }
    for (int c = 0; c < FB_CHAINS; c++) {
        s->chain[c].rng = gf_seed(0x100u + (uint32_t)c);
        for (int k = 0; k < FB_SAWS; k++) s->chain[c].ph[k] = gf_rng_uni(&s->chain[c].rng);
        uint32_t tol = gf_seed(0x300u + (uint32_t)c); /* the chain's "parts": its own stream, fixed */
        for (int k = 0; k < 4; k++) s->chain[c].tol[k] = gf_rng_bi(&tol);
    }
    for (int p = 0; p < GF_PARTS; p++) {
        s->part[p].rng = gf_seed(0x200u + (uint32_t)p);
        s->part[p].last_note = -1;
        s->part[p].lfo_fade = 1.f;
        s->part[p].sh = gf_rng_bi(&s->part[p].rng);
    }
#if FB_REVERB
    for (int k = 0; k < REV_LINES; k++) {
        uint32_t len = (uint32_t)((float)k_rev_len48[k] * sample_rate / 48000.f);
        s->rv_len[k] = len < 16 ? 16 : len > REV_LEN ? REV_LEN : len;
    }
    reverb_tune(s);
#endif
    fb_keymap_init(&s->km);
    s->lim = 1.f;
    s->mgain = db_gain(s->g[FB_G_MASTER], -60.f);
}

void fb_set_chain_limit(void *st, uint16_t chains)
{
    fb_t *s = st;
    if (chains < 1) chains = 1;
    if (chains > FB_CHAINS) chains = FB_CHAINS;
    s->chain_limit = chains;
    apply_pool(s);
}

uint16_t fb_chain_limit(const void *st) { return ((const fb_t *)st)->chain_limit; }

void fb_set_part_chain_limit(void *st, uint16_t chains)
{
    fb_t *s = st;
    s->part_chains = chains < 2 ? 2 : chains > FB_CHAINS ? FB_CHAINS : chains;
}

static void fb_clock(void *st, float beats, float beats_per_sec)
{
    fb_t *s = st;
    float wrap = (float)GF_BEAT_WRAP;
    if (!(beats >= 0.f && beats < wrap)) beats = 0.f; /* NaN, out of range */
    s->beat = beats;
    s->bps = gf_clampf(beats_per_sec, 0.1f, 20.f);
}

fb_keymap_t *fb_keymap(void *st) { return &((fb_t *)st)->km; }

static void render_frames(fb_t *s, float *l, float *r, uint32_t frames)
{
    while (frames) {
        if (s->ctrl_pos == 0) {
            const float *rows[GF_PARTS + 1];
            for (int p = 0; p < GF_PARTS; p++) rows[p] = &s->part[p].v[FB_P_MOD0];
            rows[GF_MOD_MASTER] = &s->g[FB_G_MOD0];
            gf_mod_tick(&s->mod, rows);
            for (int p = 0; p < GF_PARTS; p++) s->part[p].vm = gf_mod_view(&s->mod, p, s->part[p].v, s->part[p].mv, FB_NP);
            s->gv = gf_mod_view(&s->mod, GF_MOD_MASTER, s->g, s->gmv, FB_NG);
            for (int p = 0; p < GF_PARTS; p++) {
                part_control(s, &s->part[p], (uint8_t)p);
                if (s->part[p].tail) s->part[p].tail--;
            }
            for (int c = 0; c < FB_CHAINS; c++) {
                if (s->chain[c].state != ST_FREE) chain_control(s, &s->chain[c]);
            }
        }
        uint32_t n = FB_CTRL - s->ctrl_pos;
        if (n > frames) n = frames;
        render_span(s, l, r, n);
        gf_mod_advance(&s->mod, n);
        s->beat += s->bps * (float)n * s->inv_sr;
        if (s->beat >= (float)GF_BEAT_WRAP) s->beat -= (float)GF_BEAT_WRAP;
        l += n;
        r += n;
        frames -= n;
        s->ctrl_pos = (s->ctrl_pos + n) % FB_CTRL;
    }
}

static void fb_render(void *st, float *l, float *r, uint32_t frames)
{
    fb_t *s = st;
    while (frames) { /* nudged MIDI lands on its sample */
        uint32_t n = gf_nudge_run(&s->nudge, &fb_engine, s, frames);
        render_frames(s, l, r, n);
        gf_nudge_advance(&s->nudge, n);
        l += n;
        r += n;
        frames -= n;
    }
}

static void fb_status(void *st, gf_engine_status_t *out)
{
    fb_t *s = st;
    memset(out, 0, sizeof *out);
    for (int p = 0; p < GF_PARTS; p++) {
        out->part_peak[p] = s->part[p].peak;
        s->part[p].peak = 0.f;
    }
    for (int c = 0; c < FB_CHAINS; c++) {
        const chain_t *ch = &s->chain[c];
        if (ch->state == ST_FREE) continue;
        out->chains_used++;
        if (ch->part < GF_PARTS) out->part_voices[ch->part]++;
    }
    out->chains_total = s->pool;
    out->out_peak[0] = s->out_peak[0];
    out->out_peak[1] = s->out_peak[1];
    s->out_peak[0] = s->out_peak[1] = 0.f;
    out->steals = s->steals;
}

static void fb_audio_in(void *st, const float *const *in, uint32_t frames) { gf_mod_audio_in(&((fb_t *)st)->mod, in, frames); }
static void fb_audio_out(void *st, float *const *out, uint32_t frames) { gf_mod_audio_out(&((fb_t *)st)->mod, out, frames); }

/* status_ex: the modulation's meters (gf_mod.h, GF_MOD_EX_*). */
static uint32_t fb_status_ex(void *st, float *out, uint32_t cap)
{
    float m[GF_MOD_EX_COUNT];
    gf_mod_status(&((fb_t *)st)->mod, m);
    uint32_t n = cap < GF_MOD_EX_COUNT ? cap : GF_MOD_EX_COUNT;
    memcpy(out, m, n * sizeof(float));
    return n;
}

const synth_engine_t fb_engine = {
    "supersaw",  sizeof(fb_t), &fb_params, fb_init,      fb_note_on, fb_note_off, fb_cc,
    fb_bend,     fb_pressure,  fb_set_param, fb_get_param, fb_render,  fb_all_off,  fb_status,
    fb_clock, NULL, NULL, fb_status_ex, NULL, NULL, /* no sequencer */
    fb_audio_in, fb_audio_out,
};
