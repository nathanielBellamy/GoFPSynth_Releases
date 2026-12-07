/*
 * gn_engine.c - The Oberheim-style poly (gn_engine.h has the signal path).
 *
 * Chains: a pool of GN_CHAINS, capped per project by "voices" (binaural voices = 2 chains). A
 * mono voice is one chain, a stereo voice two (left, right: the same id, stolen together). Poly
 * mode takes one voice a note; Unison takes 4, detuned by unison.detune and spread across the
 * stereo field. Stealing fades the old voice over 2 control periods first, like Fuzz Buck, then
 * starts the new note in it. A part holding GN_PART_CHAINS steals from itself, not from its
 * neighbours.
 */
#include "gn_engine.h"

#include <string.h>

#include "gf_dsp.h"
#include "gf_mix.h"
#include "gf_nudge.h"

enum { ST_FREE = 0, ST_ON, ST_REL, ST_FADE };
enum { ENV_ATT = 0, ENV_DEC, ENV_REL };
enum { SIDE_MONO = 0, SIDE_L, SIDE_R };
#define MOTION_WALKS 5 /* pitch, cutoff, pan, pulse width, osc 2 detune */

#define FADE_STEP (1.f / (2.f * GN_CTRL))
#define UNISON 4

/* The chorus: a mono line per part, long enough for its deepest sweep at GN_MAX_SR. */
#define CH_LEN 2048
#define CH_MAX_MS 6.f /* = the 6 in the assert below */

_Static_assert(GN_CHAINS >= 2 * UNISON && GN_CHAINS <= 512, "GN_CHAINS is 8..512");
_Static_assert(GN_PART_CHAINS >= 2 * UNISON && GN_PART_CHAINS <= GN_CHAINS, "GN_PART_CHAINS is 8..GN_CHAINS");
_Static_assert(GN_MAX_PARTS >= 1 && GN_MAX_PARTS <= GF_PARTS, "GN_MAX_PARTS is 1..GF_PARTS");
_Static_assert(GN_MAX_SR / 1000 * 6 + 4 < CH_LEN, "CH_LEN too short for GN_MAX_SR");

typedef struct {
    float level, att_c, dec_c, rel_c, sus;
    uint8_t stage;
} env_t;

typedef struct {
    uint8_t state, part, note, pend, pend_part, pend_note, pend_vel, fresh, side, pend_side;
    uint32_t age, voice, pend_voice, rng;
    uint32_t mrng;                       /* stereo motion's walks: its own stream, so the sides wander apart */
    float m[MOTION_WALKS];               /* those walks (~unit spread) */
    float time_k;                        /* envelope-time spread, drawn at note-on (motion, Vintage) */
    uint32_t drng; /* Vintage's drift walks: its own stream, so Vintage 0 leaves the rest untouched */
    float vel01, pitch, target, pend_from;
    float slop_pitch, slop_cut, pan_pos; /* fixed per voice: its module's character (+ unison spread) */
    float uni, pend_uni;                 /* unison detune offset, semitones */
    float pend_pan;
    float tol;                           /* envelope-time tolerance (Vintage), fixed per voice */
    float w[2];                          /* Vintage drift walks: pitch, cutoff */
    float ph1, ph2, inc1, inc2, pw1, pw2;
    float o2_d, o2_c, o2_out;            /* osc 2 one sample late (+ its sync correction), its last output */
    float hiss;
    gf_svf_t svf;
    gf_svf_coef_t sc, dsc;
    float mode; /* filter morph 0..1, or -1 = band-pass */
    env_t aenv, fenv;
    float gl, gr, dgl, dgr, fade;
} voice_t;

typedef struct {
    float v[GN_NP];
    float mv[GN_NP]; /* v, modulated (gf_mod): what plays */
    const float *vm; /* mv while modulated, else v */
    float bend, wheel, at;
    uint8_t sustain, nkeys;
    int16_t last_note;
    float lfo_ph, lfo, lfo_raw, lfo_fade, sh, sh_prev;
    float wow_ph, flut_ph, wow;
    uint32_t rng;
    float gain, dgain, peak;
    uint8_t keys[16];
    /* chorus */
    uint32_t ch_pos, ch_tail; /* write position; control periods of tail left */
    float ch_ph, ch_lp[2];
} part_t;

typedef struct {
    float sr, inv_sr, T;
    uint32_t ctrl_pos;
    float g[GN_NG];
    float gmv[GN_NG]; /* g, modulated by the master's slots */
    const float *gv;
    gf_mod_t mod;     /* audio-reactive modulation */
    part_t part[GF_PARTS];
    voice_t voice[GN_CHAINS];
    uint16_t pool;        /* chains in use: 2 x the "voices" cap */
    uint16_t part_chains; /* most chains one part may hold (GN_PART_CHAINS) */
    uint32_t age_counter, voice_counter, steals;
    float bus[GF_PARTS][2][GN_CTRL];
    uint8_t active[GF_PARTS];
    float mgain, mstep, lim, out_peak[2];
    float beat, bps; /* song position (quarter notes, 0..GF_BEAT_WRAP) and tempo: clock() */
    float ch_lpg;    /* the chorus wet low-pass, g/(1+g) */
    uint32_t ch_tail_periods;
    uint16_t solo; /* soloed parts (gf_mix.h) */
    float ch_line[GF_PARTS][CH_LEN];
    gf_nudge_t nudge; /* part nudge: each part's MIDI, delayed (gf_nudge.h) */
} gn_t;

bool gn_param_in_patch(const gf_param_t *p)
{
    if (p->scope != GF_SCOPE_PART) return false;
    if (p->slot >= GN_P_MOD0) return false; /* modulation belongs to the song, not the sound */
    switch (p->slot) {
    case GN_P_LEVEL:
    case GN_P_PAN:
    case GN_P_MUTE:
    case GN_P_SOLO:
    case GN_P_ON:
    case GN_P_SAFE:
    case GN_P_NUDGE:
    case GN_P_PATCH: return false;
    default: return true;
    }
}

/* ---- envelopes (shared shape with Fuzz Buck: attack toward 1.3, exponential decay / release) ---- */
static void env_set(env_t *e, float a, float d, float s, float r, float rate)
{
    e->att_c = a * rate < 1.f ? 0.f : expf(-1.4663f / (a * rate));
    e->dec_c = gf_decay_coef(d, rate);
    e->rel_c = gf_decay_coef(r, rate);
    e->sus = s;
}

static inline float env_tick(env_t *e)
{
    switch (e->stage) {
    case ENV_ATT:
        e->level = 1.3f + (e->level - 1.3f) * e->att_c;
        if (e->level >= 1.f) {
            e->level = 1.f;
            e->stage = ENV_DEC;
        }
        break;
    case ENV_DEC: e->level = e->sus + (e->level - e->sus) * e->dec_c; break;
    default: e->level *= e->rel_c; break;
    }
    return e->level;
}

/* ---- oscillators ---- */
static inline float osc(float t, float dt, float pw, int wave)
{
    switch (wave) {
    case GN_WAVE_PULSE: {
        /* a pulse is a saw minus a shifted saw (both band-limited) */
        float t2 = t + (1.f - pw);
        if (t2 >= 1.f) t2 -= 1.f;
        float a = 2.f * t - 1.f - gf_polyblep(t, dt), b = 2.f * t2 - 1.f - gf_polyblep(t2, dt);
        return (a - b) * 0.5f + (1.f - 2.f * pw) * 0.5f; /* remove the DC the width leaves */
    }
    case GN_WAVE_TRI: return 1.f - 4.f * fabsf(t - 0.5f); /* soft enough not to need correction */
    default: return 2.f * t - 1.f - gf_polyblep(t, dt);
    }
}

/* The same waves with no correction: the height of a sync step. */
static inline float osc_naive(float t, float pw, int wave)
{
    switch (wave) {
    case GN_WAVE_PULSE: {
        float t2 = t + (1.f - pw);
        if (t2 >= 1.f) t2 -= 1.f;
        return (t - t2) + (1.f - 2.f * pw) * 0.5f;
    }
    case GN_WAVE_TRI: return 1.f - 4.f * fabsf(t - 0.5f);
    default: return 2.f * t - 1.f;
    }
}

/* The step osc() already corrects by itself at phase 0 (its own wrap), so a sync reset only adds
 * the rest: a saw's own -2, a pulse's -1 (its first saw), none for the triangle. */
static inline float own_step(int wave) { return wave == GN_WAVE_PULSE ? -1.f : wave == GN_WAVE_TRI ? 0.f : -2.f; }

/* ---- control rate ---- */
static void part_control(gn_t *s, part_t *p, uint8_t part)
{
    const float *v = p->vm;
    bool wrapped = false;
    if ((int)v[GN_P_LSYNC] == GN_LSYNC_BEAT) {
        /* latched to the song position: phase 0 on every division from the top of the song */
        int di = (int)v[GN_P_LDIV];
        float x = s->beat / gn_ldiv_beats[di < 0 ? 0 : di >= GN_NUM_LDIVS ? GN_NUM_LDIVS - 1 : di];
        x -= floorf(x);
        wrapped = x < p->lfo_ph;
        p->lfo_ph = x;
    } else {
        p->lfo_ph += v[GN_P_LRATE] * s->T;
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
    switch ((int)v[GN_P_LSHAPE]) {
    case GN_LFO_SQUARE: x = ph < 0.5f ? 1.f : -1.f; break;
    case GN_LFO_SH: x = p->sh; break;
    case GN_LFO_SINE: x = sinf(GF_TWO_PI * ph); break;
    case GN_LFO_SAW: x = 1.f - 2.f * ph; break;
    case GN_LFO_DRIFT: x = p->sh_prev + (p->sh - p->sh_prev) * (0.5f - 0.5f * cosf(GF_PI * ph)); break;
    default: x = 1.f - fabsf(4.f * ph - 2.f); break;
    }
    float delay = v[GN_P_LDELAY];
    p->lfo_fade = delay > 0.001f ? gf_clampf(p->lfo_fade + s->T / delay, 0.f, 1.f) : 1.f;
    p->lfo_raw = x;
    p->lfo = x * p->lfo_fade;

    /* Vintage wow (0.5 Hz) and flutter (6.3 Hz), semitones at full vintage */
    p->wow_ph += 0.5f * s->T;
    p->flut_ph += 6.3f * s->T;
    if (p->wow_ph >= 1.f) p->wow_ph -= 1.f;
    if (p->flut_ph >= 1.f) p->flut_ph -= 1.f;
    p->wow = 0.09f * sinf(GF_TWO_PI * p->wow_ph) + 0.02f * sinf(GF_TWO_PI * p->flut_ph);

    float g = !gf_part_audible(v[GN_P_ON] >= 0.5f, v[GN_P_MUTE] >= 0.5f, v[GN_P_SAFE] >= 0.5f, s->solo, part) ? 0.f
              : v[GN_P_LEVEL] <= -59.99f                                                                  ? 0.f
                                                 : gf_exp2(v[GN_P_LEVEL] * 0.16609640f);
    p->dgain = (g - p->gain) * (1.f / GN_CTRL);
    if (p->ch_tail) p->ch_tail--;
}

static void voice_control(gn_t *s, voice_t *v);

static void voice_begin(gn_t *s, voice_t *v, uint8_t part, uint8_t note, uint8_t vel, uint32_t id, float from, float pan,
                        float uni, uint8_t side)
{
    v->state = ST_ON;
    v->side = side;
    v->part = part;
    v->note = note;
    v->voice = id;
    v->age = ++s->age_counter;
    v->pend = 0;
    v->vel01 = vel * (1.f / 127.f);
    v->pitch = from;
    v->target = note;
    v->pan_pos = pan;
    v->uni = uni;
    v->aenv.level = v->fenv.level = 0.f;
    v->aenv.stage = v->fenv.stage = ENV_ATT;
    v->fade = 1.f;
    v->ph1 = gf_rng_uni(&v->rng);
    v->ph2 = gf_rng_uni(&v->rng);
    v->o2_d = v->o2_c = v->o2_out = 0.f;
    const float *pv = s->part[part].vm;
    v->time_k = (1.f + pv[GN_P_SMOTION] * 0.25f * gf_rng_bi(&v->mrng)) * (1.f + pv[GN_P_VINTAGE] * 0.3f * v->tol);
    memset(&v->svf, 0, sizeof v->svf);
    v->fresh = 1;
    voice_control(s, v);
}

static void voice_control(gn_t *s, voice_t *v)
{
    if (v->state == ST_FADE && v->fade <= 0.f) {
        if (!v->pend) {
            v->state = ST_FREE;
            return;
        }
        voice_begin(s, v, v->pend_part, v->pend_note, v->pend_vel, v->pend_voice, v->pend_from, v->pend_pan,
                    v->pend_uni, v->pend_side);
        return;
    }
    if (v->state == ST_REL && v->aenv.level < 1e-4f) {
        v->state = ST_FREE;
        return;
    }
    part_t *p = &s->part[v->part];
    const float *pv = p->vm;
    float slop = pv[GN_P_SLOP], vin = pv[GN_P_VINTAGE], motion = pv[GN_P_SMOTION];

    /* stereo motion: Ornstein-Uhlenbeck walks at stereo.rate (wander, pulled back to 0; ~unit
     * spread), one stream per chain: a stereo voice's two sides move apart (Fuzz Buck's) */
    {
        float th = gf_clampf(GF_TWO_PI * pv[GN_P_SRATE] * s->T, 0.f, 0.5f), sig = sqrtf(2.f * th) * 1.7320508f;
        for (int j = 0; j < MOTION_WALKS; j++)
            v->m[j] = gf_clampf(v->m[j] + sig * gf_rng_bi(&v->mrng) - th * v->m[j], -2.5f, 2.5f);
    }

    /* Vintage: slow wandering walks (Ornstein-Uhlenbeck at ~0.3 Hz, ~unit spread) */
    if (vin > 0.f) {
        float th = GF_TWO_PI * 0.3f * s->T, sig = sqrtf(2.f * th) * 1.7320508f;
        for (int j = 0; j < 2; j++)
            v->w[j] = gf_clampf(v->w[j] + sig * gf_rng_bi(&v->drng) - th * v->w[j], -2.5f, 2.5f);
    }
    if (v->pitch != v->target) {
        float glide = pv[GN_P_GLIDE];
        float gc = glide > 0.0005f ? expf(-3.f * s->T / glide) : 0.f;
        v->pitch = v->target + (v->pitch - v->target) * gc;
        if (fabsf(v->pitch - v->target) < 0.001f) v->pitch = v->target;
    }
    float note = v->pitch + p->bend + p->lfo * pv[GN_P_LPITCH] * pv[GN_P_LDPITCH] +
                 p->lfo_raw * p->wheel * pv[GN_P_WHEEL] + slop * v->slop_pitch + v->uni +
                 vin * (0.06f * v->w[0] + p->wow) + motion * 0.12f * v->m[0];
    float inc1 = gf_note_hz(note) * s->inv_sr;
    float inc2 = gf_note_hz(note + pv[GN_P_O2SEMI] + pv[GN_P_O2DET] * 0.01f + motion * 0.1f * v->m[4]) * s->inv_sr;
    v->inc1 = inc1 > 0.45f ? 0.45f : inc1;
    v->inc2 = inc2 > 0.45f ? 0.45f : inc2;
    float pwm = pv[GN_P_LPWM] * 0.4f * p->lfo + motion * 0.06f * v->m[3];
    v->pw1 = gf_clampf(pv[GN_P_O1PW] + pwm, 0.05f, 0.95f);
    v->pw2 = gf_clampf(pv[GN_P_O2PW] + pwm, 0.05f, 0.95f);
    v->hiss = vin * vin * 0.025f;

    /* filter envelope at the control rate, then the cutoff */
    float r = 1.f / s->T, tk = v->time_k;
    env_set(&v->fenv, pv[GN_P_FA] * tk, pv[GN_P_FD] * tk, pv[GN_P_FS], pv[GN_P_FR] * tk, r);
    env_tick(&v->fenv);
    float cut = 69.f + 12.f * log2f(pv[GN_P_CUTOFF] * (1.f / 440.f)) + pv[GN_P_FKEY] * (v->pitch - 60.f) +
                pv[GN_P_FENV] * 72.f * v->fenv.level + pv[GN_P_FVEL] * 36.f * (v->vel01 - 1.f) +
                p->lfo * pv[GN_P_LCUT] * pv[GN_P_LDCUT] + p->at * pv[GN_P_AT] + slop * 3.f * v->slop_cut +
                vin * (1.2f * v->w[1] - 5.f) /* its own wandering cutoff, and softer highs */
                + motion * 4.f * v->m[1];
    gf_svf_coef_t t =
        gf_svf_coef(gf_tpt_g(gf_note_hz(gf_clampf(cut, 0.f, 140.f - 22.f * vin)), s->sr), pv[GN_P_RESO] * 0.97f);
    if (v->fresh) {
        v->sc = t;
        memset(&v->dsc, 0, sizeof v->dsc);
    } else {
        v->dsc.a1 = (t.a1 - v->sc.a1) * (1.f / GN_CTRL);
        v->dsc.a2 = (t.a2 - v->sc.a2) * (1.f / GN_CTRL);
        v->dsc.a3 = (t.a3 - v->sc.a3) * (1.f / GN_CTRL);
        v->dsc.k = (t.k - v->sc.k) * (1.f / GN_CTRL);
    }
    v->mode = pv[GN_P_FBP] >= 0.5f ? -1.f : pv[GN_P_FMODE];
    env_set(&v->aenv, pv[GN_P_AA] * tk, pv[GN_P_AD] * tk, pv[GN_P_AS], pv[GN_P_AR] * tk, s->sr);

    float vel = 1.f - pv[GN_P_VEL] * (1.f - v->vel01 * v->vel01);
    /* pan: the part's, the voice's spread (slop, unison), a stereo voice's side at stereo.width,
     * and its motion. A stereo voice's sides share its level (-3 dB each). */
    float side = v->side == SIDE_L ? -1.f : v->side == SIDE_R ? 1.f : 0.f;
    float pan = gf_clampf(pv[GN_P_PAN] + pv[GN_P_SPREAD] * v->pan_pos * (side != 0.f ? 0.5f : 1.f) +
                              side * pv[GN_P_SWIDTH] + motion * 0.3f * v->m[2],
                          -1.f, 1.f);
    /* near Fuzz Buck's loudness; the limiter catches big chords */
    float a = (pan + 1.f) * (GF_PI * 0.25f), amp = 0.45f * vel * (side != 0.f ? 0.70710678f : 1.f);
    float glt = cosf(a) * amp, grt = sinf(a) * amp;
    if (v->fresh) {
        v->gl = glt, v->gr = grt, v->dgl = v->dgr = 0.f;
    } else {
        v->dgl = (glt - v->gl) * (1.f / GN_CTRL);
        v->dgr = (grt - v->gr) * (1.f / GN_CTRL);
    }
    v->fresh = 0;
}

static void voice_render(voice_t *v, const float *pv, float *bl, float *br, uint32_t n)
{
    int w1 = (int)pv[GN_P_O1WAVE], w2 = (int)pv[GN_P_O2WAVE];
    bool sync = pv[GN_P_O2SYNC] >= 0.5f;
    float mix = pv[GN_P_OMIX], g1 = 1.f - mix, g2 = mix, noise = pv[GN_P_NOISE] + v->hiss;
    float xm = pv[GN_P_XMOD] * 2.5f; /* at full: osc 1 sweeps from stopped to 3.5x */
    float fstep = v->state == ST_FADE ? FADE_STEP : 0.f, mode = v->mode;
    float own2 = own_step(w2);
    for (uint32_t i = 0; i < n; i++) {
        /* osc 1, its frequency pushed by osc 2's last output (cross mod) */
        float inc1 = v->inc1;
        if (xm > 0.f) inc1 = gf_clampf(inc1 * (1.f + xm * v->o2_out), 0.f, 0.45f);
        float t1 = v->ph1 + inc1;
        bool wrapped = t1 >= 1.f;
        if (wrapped) t1 -= 1.f;
        v->ph1 = t1;
        float o1 = osc(t1, inc1, v->pw1, w1);

        /* osc 2. Hard sync restarts it with osc 1; the step that leaves is smoothed with a polyBLEP
         * on both sides, which is why osc 2 plays one sample late. */
        float t2 = v->ph2 + v->inc2, before = 0.f, after = 0.f;
        if (sync && wrapped && inc1 > 0.f) {
            float d = gf_clampf(t1 / inc1, 0.f, 1.f); /* samples since the reset */
            float tb = v->ph2 + v->inc2 * (1.f - d);  /* osc 2's phase at the reset */
            if (tb >= 1.f) tb -= 1.f;
            float h = osc_naive(0.f, v->pw2, w2) - osc_naive(tb, v->pw2, w2);
            before = 0.5f * h * d * d;
            after = -0.5f * (h - own2) * (1.f - d) * (1.f - d);
            t2 = v->inc2 * d;
        } else if (t2 >= 1.f) {
            t2 -= 1.f;
        }
        v->ph2 = t2;
        float o2 = v->o2_d + v->o2_c + before;
        v->o2_d = osc(t2, v->inc2, v->pw2, w2);
        v->o2_c = after;
        v->o2_out = o2;

        float x = 0.5f * (g1 * o1 + g2 * o2);
        if (noise > 0.f) x += noise * 0.5f * gf_rng_bi(&v->rng);
        v->sc.a1 += v->dsc.a1, v->sc.a2 += v->dsc.a2, v->sc.a3 += v->dsc.a3, v->sc.k += v->dsc.k;
        float lp, bp, hp;
        gf_svf_tick(&v->svf, &v->sc, x, &lp, &bp, &hp);
        /* LP -> notch -> HP: an equal blend of LP and HP is a notch at the cutoff (SEM) */
        float y = mode < 0.f ? bp * 1.5f : (lp + (hp - lp) * mode) * (2.f - fabsf(2.f * mode - 1.f));
        y *= env_tick(&v->aenv);
        v->fade -= fstep;
        if (v->fade < 0.f) v->fade = 0.f;
        y *= v->fade;
        v->gl += v->dgl, v->gr += v->dgr;
        bl[i] += y * v->gl;
        br[i] += y * v->gr;
    }
    v->svf.ic1 = gf_flush(v->svf.ic1);
    v->svf.ic2 = gf_flush(v->svf.ic2);
}

/* ---- the chorus (Juno-style: a mono bucket brigade swept by a triangle, inverted on the right) ---- */
static void chorus_render(gn_t *s, part_t *p, uint8_t part, float *bl, float *br, uint32_t n)
{
    int mode = (int)p->v[GN_P_CHORUS];
    /* rate (Hz), centre and sweep (ms) */
    float rate = mode == GN_CHORUS_I ? 0.513f : mode == GN_CHORUS_II ? 0.863f : 9.75f;
    float centre = 3.5f, depth = mode == GN_CHORUS_I_II ? 0.25f : 1.85f;
    float ms = s->sr * 0.001f, inc = rate * s->inv_sr, G = s->ch_lpg;
    float *line = s->ch_line[part];
    for (uint32_t i = 0; i < n; i++) {
        float in = 0.5f * (bl[i] + br[i]);
        line[p->ch_pos] = in;
        p->ch_ph += inc;
        if (p->ch_ph >= 1.f) p->ch_ph -= 1.f;
        float tri = 1.f - fabsf(4.f * p->ch_ph - 2.f);
        float wet[2];
        for (int c = 0; c < 2; c++) {
            float dly = (centre + depth * (c ? -tri : tri)) * ms;
            float rp = (float)p->ch_pos - dly;
            if (rp < 0.f) rp += (float)CH_LEN;
            uint32_t i0 = (uint32_t)rp;
            float fr = rp - (float)i0;
            float a = line[i0 & (CH_LEN - 1)], b = line[(i0 + 1) & (CH_LEN - 1)];
            float y = a + (b - a) * fr;
            p->ch_lp[c] += (y - p->ch_lp[c]) * G; /* the BBD's dull top */
            wet[c] = p->ch_lp[c];
        }
        p->ch_pos = (p->ch_pos + 1) & (CH_LEN - 1);
        bl[i] = bl[i] * 0.85f + wet[0] * 0.7f;
        br[i] = br[i] * 0.85f + wet[1] * 0.7f;
    }
    p->ch_lp[0] = gf_flush(p->ch_lp[0]);
    p->ch_lp[1] = gf_flush(p->ch_lp[1]);
}

/* ---- voices ---- */
static int part_held(const gn_t *s, uint8_t part)
{
    int held = 0;
    for (int i = 0; i < s->pool; i++) {
        const voice_t *v = &s->voice[i];
        if (v->state != ST_FREE && v->state != ST_FADE && v->part == part) held++;
        if (v->pend && v->pend_part == part) held++;
    }
    return held;
}

/* A voice for `part`: a free one, else the best to steal (own = only its own voices). */
static int take_voice(gn_t *s, uint8_t part, bool own)
{
    if (!own)
        for (int i = 0; i < s->pool; i++)
            if (s->voice[i].state == ST_FREE) return i;
    int best = -1, rank_best = 99;
    uint32_t age = 0;
    for (int i = 0; i < s->pool; i++) {
        voice_t *v = &s->voice[i];
        if (v->pend || v->state == ST_FREE) continue;
        if (own && v->part != part) continue;
        int rank = v->state == ST_FADE ? 0 : v->part == part ? (v->state == ST_REL ? 1 : 2) : (v->state == ST_REL ? 3 : 4);
        if (rank < rank_best || (rank == rank_best && v->age < age)) best = i, rank_best = rank, age = v->age;
    }
    if (best >= 0 && s->voice[best].state != ST_FADE) {
        uint32_t id = s->voice[best].voice; /* a stereo voice goes as a pair */
        for (int i = 0; i < GN_CHAINS; i++) {
            voice_t *v = &s->voice[i];
            if (v->voice == id && v->state != ST_FREE && v->state != ST_FADE) v->state = ST_FADE;
        }
        s->steals++;
    }
    return best;
}

static void start_voice(gn_t *s, int i, uint8_t part, uint8_t note, uint8_t vel, uint32_t id, float from, float pan,
                        float uni, uint8_t side)
{
    voice_t *v = &s->voice[i];
    if (v->state == ST_FREE) {
        voice_begin(s, v, part, note, vel, id, from, pan, uni, side);
        return;
    }
    v->pend = 1, v->pend_part = part, v->pend_note = note, v->pend_vel = vel, v->pend_voice = id, v->pend_from = from;
    v->pend_pan = pan, v->pend_uni = uni, v->pend_side = side;
}

static void gn_note_off(void *st, uint8_t part, uint8_t note);

static void gn_note_on(void *st, uint8_t part, uint8_t note, uint8_t vel)
{
    gn_t *s = st;
    if (part >= GF_PARTS || note > 127) return;
    if (gf_nudge_defer(&s->nudge, &gn_engine, s, part, 0x90, note, vel)) return;
    if (!vel) {
        gn_note_off(st, part, note);
        return;
    }
    part_t *p = &s->part[part];
    if (p->v[GN_P_ON] < 0.5f) return; /* disabled: plays nothing */
    if (p->nkeys == 0) { /* the first key down: Key sync restarts the LFO, the fade-in starts over */
        if ((int)p->v[GN_P_LSYNC] == GN_LSYNC_KEY) p->lfo_ph = 0.f;
        p->lfo_fade = 0.f;
    }
    if (!(p->keys[note >> 3] & (1u << (note & 7)))) {
        p->keys[note >> 3] |= (uint8_t)(1u << (note & 7));
        p->nkeys++;
    }
    for (int i = 0; i < GN_CHAINS; i++) { /* the same note again: the old one gives way */
        voice_t *v = &s->voice[i];
        if (v->part == part && v->note == note && v->state == ST_ON) {
            v->state = ST_REL;
            v->aenv.stage = v->fenv.stage = ENV_REL;
        }
    }
    float from = p->v[GN_P_GLIDE] > 0.0005f && p->last_note >= 0 ? (float)p->last_note : (float)note;
    bool unison = (int)p->v[GN_P_PLAY] == GN_PLAY_UNISON;
    bool stereo = (int)p->v[GN_P_VMODE] == GN_VOICE_STEREO;
    int voices = unison ? UNISON : 1, sides = stereo ? 2 : 1, need = voices * sides;
    int own = part_held(s, part) + need - (int)s->part_chains; /* chains it must take from itself */
    for (int k = 0, n = 0; k < voices; k++) {
        uint32_t id = ++s->voice_counter; /* each voice its own id: its sides are stolen together */
        float x = unison ? -1.f + 2.f * (float)k / (UNISON - 1) : 0.f;
        for (int j = 0; j < sides; j++, n++) {
            int i = take_voice(s, part, own > n);
            if (i < 0) break;
            uint8_t side = stereo ? (j == 0 ? SIDE_L : SIDE_R) : SIDE_MONO;
            if (unison) start_voice(s, i, part, note, vel, id, from, x, x * p->vm[GN_P_UDETUNE] * 0.01f, side);
            else start_voice(s, i, part, note, vel, id, from, s->voice[i].slop_cut * 0.8f, 0.f, side);
        }
    }
    p->last_note = note;
}

static void gn_note_off(void *st, uint8_t part, uint8_t note)
{
    gn_t *s = st;
    if (part >= GF_PARTS || note > 127) return;
    if (gf_nudge_defer(&s->nudge, &gn_engine, s, part, 0x80, note, 0)) return;
    part_t *p = &s->part[part];
    if (p->keys[note >> 3] & (1u << (note & 7))) {
        p->keys[note >> 3] &= (uint8_t)~(1u << (note & 7));
        if (p->nkeys) p->nkeys--;
    }
    if (p->sustain) return;
    for (int i = 0; i < GN_CHAINS; i++) {
        voice_t *v = &s->voice[i];
        if (v->part == part && v->note == note && v->state == ST_ON) {
            v->state = ST_REL;
            v->aenv.stage = v->fenv.stage = ENV_REL;
        }
    }
}

static void forget_keys(part_t *p)
{
    p->sustain = 0;
    p->nkeys = 0;
    memset(p->keys, 0, sizeof p->keys);
}

static void release_part(gn_t *s, uint8_t part, bool hard)
{
    for (int i = 0; i < GN_CHAINS; i++) {
        voice_t *v = &s->voice[i];
        if (v->pend && v->pend_part == part) v->pend = 0;
        if (v->part != part || v->state == ST_FREE) continue;
        if (hard) v->state = ST_FREE;
        else if (v->state == ST_ON) v->state = ST_REL, v->aenv.stage = v->fenv.stage = ENV_REL;
    }
    forget_keys(&s->part[part]);
}

/* A part disabled: its voices fade out (no click) and free, its keys are forgotten. */
static void part_off(gn_t *s, uint8_t part)
{
    gf_nudge_drop(&s->nudge, part); /* its nudged notes still to come go too */
    for (int i = 0; i < GN_CHAINS; i++) {
        voice_t *v = &s->voice[i];
        if (v->pend && v->pend_part == part) v->pend = 0;
        if (v->part == part && v->state != ST_FREE) v->state = ST_FADE;
    }
    forget_keys(&s->part[part]);
}

static void gn_cc(void *st, uint8_t part, uint8_t ctrl, uint8_t val)
{
    gn_t *s = st;
    if (part >= GF_PARTS) return;
    if (gf_nudge_defer(&s->nudge, &gn_engine, s, part, 0xB0, ctrl, val)) return;
    part_t *p = &s->part[part];
    switch (ctrl) {
    case 1: p->wheel = val / 127.f; break;
    case 64:
        if (val < 64 && p->sustain) {
            p->sustain = 0;
            for (int i = 0; i < GN_CHAINS; i++) { /* release what isn't held */
                voice_t *v = &s->voice[i];
                if (v->part == part && v->state == ST_ON && !(p->keys[v->note >> 3] & (1u << (v->note & 7)))) {
                    v->state = ST_REL;
                    v->aenv.stage = v->fenv.stage = ENV_REL;
                }
            }
        }
        p->sustain = val >= 64;
        break;
    case 120: release_part(s, part, true); break;
    case 121: p->wheel = 0, p->bend = 0, p->at = 0; break;
    case 123: release_part(s, part, false); break;
    default: break;
    }
}

static void gn_bend(void *st, uint8_t part, int16_t value)
{
    gn_t *s = st;
    uint16_t b14 = (uint16_t)(value + 8192);
    if (gf_nudge_defer(&s->nudge, &gn_engine, s, part, 0xE0, b14 & 0x7F, (b14 >> 7) & 0x7F)) return;
    if (part < GF_PARTS) s->part[part].bend = value / 8192.f * s->part[part].v[GN_P_BEND];
}

static void gn_pressure(void *st, uint8_t part, uint8_t value)
{
    gn_t *s = st;
    if (gf_nudge_defer(&s->nudge, &gn_engine, s, part, 0xD0, value, 0)) return;
    if (part < GF_PARTS) s->part[part].at = value * (1.f / 127.f);
}

static void gn_all_off(void *st, bool hard)
{
    gn_t *s = st;
    gf_nudge_clear(&s->nudge); /* nudged notes still to come: gone too */
    for (uint8_t p = 0; p < GF_PARTS; p++) release_part(s, p, hard);
    if (hard) {
        memset(s->ch_line, 0, sizeof s->ch_line);
        for (int p = 0; p < GF_PARTS; p++) {
            s->part[p].ch_tail = 0;
            s->part[p].ch_lp[0] = s->part[p].ch_lp[1] = 0.f;
        }
        s->lim = 1.f;
    }
}

/* The pool: "voices" (clamped to the build's GN_CHAINS). Voices above it fade out and take no
 * new notes. */
static void apply_pool(gn_t *s)
{
    int ci = (int)s->g[GN_G_VOICES];
    uint32_t cap = 2u * gn_voice_caps[ci < 0 ? 0 : ci >= GN_NUM_VOICE_CAPS ? GN_NUM_VOICE_CAPS - 1 : ci];
    s->pool = (uint16_t)(cap < GN_CHAINS ? cap : GN_CHAINS);
    for (int i = s->pool; i < GN_CHAINS; i++) {
        voice_t *v = &s->voice[i];
        if (v->state != ST_FREE && v->state != ST_FADE) v->state = ST_FADE;
        v->pend = 0;
    }
}

static void gn_set_param(void *st, uint16_t id, float plain)
{
    gn_t *s = st;
    uint8_t inst = 0;
    const gf_param_t *d = gf_param_find(&gn_params, id, &inst);
    if (!d) return;
    float v = gf_param_clamp(d, plain);
    if (d->scope == GF_SCOPE_PART) {
        part_t *p = &s->part[inst];
        if (d->slot == GN_P_ON && inst >= GN_MAX_PARTS) v = 0.f; /* this build plays fewer parts */
        if (d->slot == GN_P_ON && v < 0.5f && p->v[GN_P_ON] >= 0.5f) part_off(s, inst);
        if (d->slot == GN_P_CHORUS && v >= 0.5f && p->v[GN_P_CHORUS] < 0.5f) { /* on again: no stale echo */
            memset(s->ch_line[inst], 0, sizeof s->ch_line[inst]);
            p->ch_lp[0] = p->ch_lp[1] = 0.f;
        }
        p->v[d->slot] = v;
        if (d->slot == GN_P_BEND) p->bend = 0.f; /* re-scaled by the next bend message */
        if (d->slot == GN_P_SOLO) s->solo = gf_solo_set(s->solo, inst, v >= 0.5f);
        if (d->slot == GN_P_NUDGE) gf_nudge_set(&s->nudge, inst, (uint32_t)lroundf(v * s->sr));
        if (d->slot == GN_P_OUT) gf_mod_set_copy(&s->mod, inst, (uint8_t)v);
    } else {
        s->g[d->slot] = v;
        if (d->slot == GN_G_VOICES) apply_pool(s);
    }
}

static float gn_get_param(const void *st, uint16_t id)
{
    const gn_t *s = st;
    uint8_t inst = 0;
    const gf_param_t *d = gf_param_find(&gn_params, id, &inst);
    if (!d) return 0.f;
    return d->scope == GF_SCOPE_PART ? s->part[inst].v[d->slot] : s->g[d->slot];
}

static void gn_init(void *st, float rate)
{
    gn_t *s = st;
    memset(s, 0, sizeof *s);
    rate = gf_clampf(rate, 8000.f, (float)GN_MAX_SR);
    s->sr = rate, s->inv_sr = 1.f / rate, s->T = GN_CTRL / rate;
    s->pool = GN_CHAINS;
    s->part_chains = GN_PART_CHAINS;
    s->bps = 2.f; /* 120 BPM until a host's clock says otherwise */
    s->gv = s->g;
    for (int p = 0; p < GF_PARTS; p++) s->part[p].vm = s->part[p].v;
    gf_mod_init(&s->mod, rate, GN_CTRL, &gn_params, gn_mod_dest_keys, GN_MOD_NDEST, gn_mod_mdest_keys, GN_MOD_NMDEST);
    for (size_t i = 0; i < gn_params.count; i++) {
        const gf_param_t *d = &gn_params.params[i];
        for (uint8_t k = 0; k < gf_param_instances(d); k++) gn_set_param(s, (uint16_t)(d->id + k), gf_param_default(d, k));
    }
    for (int i = 0; i < GN_CHAINS; i++) {
        voice_t *v = &s->voice[i];
        v->rng = gf_seed(0x400u + (uint32_t)i);
        v->mrng = gf_seed(0x700u + (uint32_t)i);
        v->slop_pitch = gf_rng_bi(&v->rng) * 0.12f; /* up to 12 cents at full slop */
        v->slop_cut = gf_rng_bi(&v->rng);
        v->drng = gf_seed(0x600u + (uint32_t)i);
        v->tol = gf_rng_bi(&v->drng);
    }
    for (int p = 0; p < GF_PARTS; p++) {
        part_t *pp = &s->part[p];
        pp->rng = gf_seed(0x500u + (uint32_t)p);
        pp->last_note = -1;
        pp->lfo_fade = 1.f;
        pp->sh = gf_rng_bi(&pp->rng);
    }
    float g = gf_tpt_g(7500.f, rate);
    s->ch_lpg = g / (1.f + g);
    s->ch_tail_periods = (uint32_t)(CH_MAX_MS * 0.001f * rate / GN_CTRL) + 4u;
    s->lim = 1.f;
    s->mgain = gf_exp2(s->g[GN_G_MASTER] * 0.16609640f);
}

void gn_set_part_chain_limit(void *st, uint16_t chains)
{
    gn_t *s = st;
    s->part_chains = chains < 2 * UNISON ? 2 * UNISON : chains > GN_CHAINS ? GN_CHAINS : chains;
}

static void gn_clock(void *st, float beats, float beats_per_sec)
{
    gn_t *s = st;
    float wrap = (float)GF_BEAT_WRAP;
    if (!(beats >= 0.f && beats < wrap)) beats = 0.f; /* NaN, out of range */
    s->beat = beats;
    s->bps = gf_clampf(beats_per_sec, 0.1f, 20.f);
}

static void render_frames(gn_t *s, float *l, float *r, uint32_t frames)
{
    while (frames) {
        if (s->ctrl_pos == 0) {
            const float *rows[GF_PARTS + 1];
            for (int p = 0; p < GF_PARTS; p++) rows[p] = &s->part[p].v[GN_P_MOD0];
            rows[GF_MOD_MASTER] = &s->g[GN_G_MOD0];
            gf_mod_tick(&s->mod, rows);
            for (int p = 0; p < GF_PARTS; p++) s->part[p].vm = gf_mod_view(&s->mod, p, s->part[p].v, s->part[p].mv, GN_NP);
            s->gv = gf_mod_view(&s->mod, GF_MOD_MASTER, s->g, s->gmv, GN_NG);
            float allcut = gf_mod_on(&s->mod, GF_MOD_MASTER) ? s->mod.off[GF_MOD_MASTER][1] : 0.f; /* "All cut" */
            if (allcut != 0.f) {
                const gf_param_t *cp = s->mod.dest[1][1];
                for (int p = 0; p < GF_PARTS; p++) {
                    part_t *pp = &s->part[p];
                    if (pp->vm == pp->v) memcpy(pp->mv, pp->v, sizeof pp->mv), pp->vm = pp->mv;
                    pp->mv[GN_P_CUTOFF] = gf_mod_apply(cp, pp->mv[GN_P_CUTOFF], allcut);
                }
            }
            for (int p = 0; p < GF_PARTS; p++) part_control(s, &s->part[p], (uint8_t)p);
            float mt = s->gv[GN_G_MASTER] <= -59.99f ? 0.f : gf_exp2(s->gv[GN_G_MASTER] * 0.16609640f);
            s->mstep = (mt - s->mgain) / GN_CTRL; /* per control period, never per span: block sizes don't matter */
            for (int i = 0; i < GN_CHAINS; i++)
                if (s->voice[i].state != ST_FREE) voice_control(s, &s->voice[i]);
        }
        uint32_t n = GN_CTRL - s->ctrl_pos;
        if (n > frames) n = frames;
        memset(s->active, 0, sizeof s->active);
        for (int i = 0; i < GN_CHAINS; i++) {
            voice_t *v = &s->voice[i];
            if (v->state == ST_FREE) continue;
            if (!s->active[v->part]) {
                memset(s->bus[v->part], 0, sizeof s->bus[v->part]);
                s->active[v->part] = 1;
            }
            voice_render(v, s->part[v->part].vm, s->bus[v->part][0], s->bus[v->part][1], n);
        }
        /* choruses: parts playing, or still ringing out of the line */
        for (int p = 0; p < GF_PARTS; p++) {
            part_t *pp = &s->part[p];
            if (pp->v[GN_P_CHORUS] < 0.5f) continue;
            if (s->active[p]) {
                pp->ch_tail = s->ch_tail_periods;
            } else if (pp->ch_tail) {
                memset(s->bus[p], 0, sizeof s->bus[p]);
                s->active[p] = 1;
            } else {
                continue;
            }
            chorus_render(s, pp, (uint8_t)p, s->bus[p][0], s->bus[p][1], n);
        }
        for (int p = 0; p < GF_PARTS; p++) /* pre-fader: part sources (a muted ghost part still modulates), copy outs */
            if (s->active[p]) gf_mod_tap(&s->mod, (uint8_t)p, s->bus[p][0], s->bus[p][1], n);
        float rel = 1.f - expf(-1.f / (0.12f * s->sr));
        for (uint32_t k = 0; k < n; k++) {
            float a = 0.f, b = 0.f;
            for (int p = 0; p < GF_PARTS; p++) {
                part_t *pp = &s->part[p];
                pp->gain += pp->dgain;
                if (!s->active[p]) continue;
                float x = s->bus[p][0][k] * pp->gain, y = s->bus[p][1][k] * pp->gain;
                float m = fabsf(x) > fabsf(y) ? fabsf(x) : fabsf(y);
                if (m > pp->peak) pp->peak = m;
                a += x, b += y;
            }
            s->mgain += s->mstep;
            a *= s->mgain, b *= s->mgain;
            float pk = fabsf(a) > fabsf(b) ? fabsf(a) : fabsf(b);
            float want = pk > 0.89f ? 0.89f / pk : 1.f;
            if (want < s->lim) s->lim = want;
            else s->lim += (1.f - s->lim) * rel;
            a = gf_clampf(a * s->lim, -1.f, 1.f);
            b = gf_clampf(b * s->lim, -1.f, 1.f);
            if (fabsf(a) > s->out_peak[0]) s->out_peak[0] = fabsf(a);
            if (fabsf(b) > s->out_peak[1]) s->out_peak[1] = fabsf(b);
            l[k] = a, r[k] = b;
        }
        gf_mod_advance(&s->mod, n);
        s->beat += s->bps * (float)n * s->inv_sr;
        if (s->beat >= (float)GF_BEAT_WRAP) s->beat -= (float)GF_BEAT_WRAP;
        l += n, r += n, frames -= n;
        s->ctrl_pos = (s->ctrl_pos + n) % GN_CTRL;
    }
}

static void gn_render(void *st, float *l, float *r, uint32_t frames)
{
    gn_t *s = st;
    while (frames) { /* nudged MIDI lands on its sample */
        uint32_t n = gf_nudge_run(&s->nudge, &gn_engine, s, frames);
        render_frames(s, l, r, n);
        gf_nudge_advance(&s->nudge, n);
        l += n, r += n, frames -= n;
    }
}

static void gn_status(void *st, gf_engine_status_t *o)
{
    gn_t *s = st;
    memset(o, 0, sizeof *o);
    for (int p = 0; p < GF_PARTS; p++) o->part_peak[p] = s->part[p].peak, s->part[p].peak = 0.f;
    for (int i = 0; i < GN_CHAINS; i++) {
        if (s->voice[i].state == ST_FREE) continue;
        o->chains_used++;
        o->part_voices[s->voice[i].part]++;
    }
    o->chains_total = s->pool;
    o->out_peak[0] = s->out_peak[0], o->out_peak[1] = s->out_peak[1];
    s->out_peak[0] = s->out_peak[1] = 0.f;
    o->steals = s->steals;
}

static void gn_audio_in(void *st, const float *const *in, uint32_t frames) { gf_mod_audio_in(&((gn_t *)st)->mod, in, frames); }
static void gn_audio_out(void *st, float *const *out, uint32_t frames) { gf_mod_audio_out(&((gn_t *)st)->mod, out, frames); }

/* status_ex: the modulation's meters (gf_mod.h, GF_MOD_EX_*). */
static uint32_t gn_status_ex(void *st, float *out, uint32_t cap)
{
    float m[GF_MOD_EX_COUNT];
    gf_mod_status(&((gn_t *)st)->mod, m);
    uint32_t n = cap < GF_MOD_EX_COUNT ? cap : GF_MOD_EX_COUNT;
    memcpy(out, m, n * sizeof(float));
    return n;
}

const synth_engine_t gn_engine = {
    "gnomerheim", sizeof(gn_t), &gn_params,   gn_init,      gn_note_on, gn_note_off, gn_cc,
    gn_bend,      gn_pressure,  gn_set_param, gn_get_param, gn_render,  gn_all_off,  gn_status,
    gn_clock, NULL, NULL, gn_status_ex, NULL, NULL, /* no sequencer */
    gn_audio_in, gn_audio_out,
};
