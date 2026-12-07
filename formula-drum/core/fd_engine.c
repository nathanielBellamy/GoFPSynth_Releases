/* fd_engine.c - Formula Drum's engine (see fd_engine.h). */
#include "fd_engine.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#include "fd_fx.h"
#include "fd_voice.h"
#include "gf_dsp.h"
#include "gf_mix.h"

#define FD_NU (FD_NT + FD_LAYERS * FD_NVP) /* lockable per-track units: track rows, then voice rows */
#define VU(l, vp) (FD_NT + (l) * FD_NVP + (vp))
#define FD_EVQ 512
#define FD_MOUT 1024
#define FD_COUT 1024
#define FD_PERF_LEN 131072
#define FD_TAIL_S 0.15f

enum { EV_TRIG, EV_EXT_ON, EV_EXT_OFF };

typedef struct {
    uint32_t time;
    uint32_t early; /* EV_TRIG: samples it was queued before the step (its earliest voice's nudge) */
    uint8_t type, track, vel, step, pat, flags, port, ch;
    int8_t note;
    bool fill;
} fd_ev_t;

typedef struct {
    fd_voice_t v[2];
    uint8_t cur;
    /* a nudged-late start, due at the sample clock `pend_at` */
    bool pend;
    uint32_t pend_at, pend_seed;
    fd_hit_t pend_hit;
    fd_eq3_t eq;
    fd_bq_t eqs[3];
    float svf[2], fg, fk;
    uint8_t ftype;
    float vint, vlp, vlpc;
    float gl, gr, tl, tr;
    float dsend, rsend;
    float peak;
    uint32_t quiet;
} fd_layer_t;

typedef struct {
    fd_layer_t ly[FD_LAYERS];
    fd_eq3_t eq;
    fd_bq_t eqs[2][3];
    float svf[2][2], fg, fk;
    uint8_t ftype;
    fd_comp_t comp;
    bool comp_on;
    float punch, pf, ps;
    float vint, vlp[2], vlpc;
    float gl, gr, tl, tr;
    float dsend, rsend;
    int8_t slot, vslot[FD_LAYERS];
    float peak;
    uint32_t idle;
    uint32_t hits;
    float hitpeak;
    uint32_t rng;
} fd_track_t;

typedef struct {
    float sr;
    float v[FD_NU][FD_TRACKS];
    float lk[FD_NU][FD_TRACKS];
    uint8_t lkon[FD_NU][FD_TRACKS];
    float x[FD_NX][FD_EXT];
    float g[FD_NG];
    gf_mod_t mod; /* audio-reactive modulation */
    fd_track_t tr[FD_TRACKS];
    fd_slot_t slot[FD_FX_SLOTS];
    /* master */
    fd_bq_coef_t mc[4];
    fd_bq_t ms[2][4];
    float mkey[5];
    fd_comp_t mcomp;
    float mgain, lim, drive_k, drive_n;
    float hit_fast, hit_slow;
    uint32_t hit_hold, mhits;
    float mhitpeak;
    /* performance FX */
    float ring[2][FD_PERF_LEN];
    uint32_t rpos, anchor, perf_t;
    uint8_t perf, perf_wet;
    float perf_mix, perf_rp, perf_speed, psvf[2][2], crush[2];
    uint32_t crush_left;
    fd_slot_t echo;
    float echo_in;
    /* the sequencer */
    gf_seq_data_t data;
    gf_seq_t seq;
    bool running, host_playing;
    double pos;            /* beat at the next control tick */
    double spos;           /* beat the sequencer has run to (ahead of pos while voices are nudged early) */
    uint16_t npend;        /* layers with a pending (nudged) start */
    bool nudge_locks;      /* some pattern locks a voice nudge (the sequencer runs ahead) */
    double host_beats;
    float host_bps, bps;
    uint32_t clock, ctrl_left;
    double rec_skip[FD_TRACKS];
    fd_ev_t evq[FD_EVQ];
    uint16_t nev;
    gf_engine_midi_t mout[FD_MOUT];
    uint16_t nmout;
    uint8_t cout[FD_COUT][GF_SEQ_CMD];
    uint16_t ncout;
    uint32_t map_stamp[128];
    /* meters */
    float vpeak[FD_TRACKS * FD_LAYERS], tpeak[FD_TRACKS + FD_EXT], opeak[2];
    uint32_t ext_hits[FD_EXT];
    float ext_hitpeak[FD_EXT];
    uint32_t rng;
} fd_t;

/* ---- parameters ---------------------------------------------------------------------------- */
static int unit_of(const gf_param_t *p)
{
    uint16_t kind = p->slot & 0xF000u, idx = p->slot & 0xFFu;
    if (kind == FD_SLOT_TRACK) return idx;
    if (kind == FD_SLOT_VOICE) return VU((p->slot >> 8) & 0x0F, idx);
    return -1;
}

static inline float eff(const fd_t *e, int u, int t) { return e->lkon[u][t] ? e->lk[u][t] : e->v[u][t]; }
/* A track row as it plays: locked, then modulated (gf_mod); a global, modulated by the master's slots. */
static inline float effm(const fd_t *e, int u, int t) { return gf_mod_value(&e->mod, t, (uint16_t)u, eff(e, u, t)); }
static inline float gm(const fd_t *e, int g) { return gf_mod_value(&e->mod, GF_MOD_MASTER, (uint16_t)g, e->g[g]); }
static inline float db_lin(float db) { return db <= -59.5f ? 0.f : powf(10.f, db / 20.f); }

static void fd_set_param(void *st, uint16_t id, float plain);

static void voices_release(fd_t *e, int t, float ms)
{
    for (int l = 0; l < FD_LAYERS; l++) {
        fd_layer_t *ly = &e->tr[t].ly[l];
        for (int k = 0; k < 2; k++) fd_voice_release(&ly->v[k], ms);
        if (ly->pend) ly->pend = false, e->npend--; /* a nudged voice still to come goes too */
    }
}

/* A voice layer starts a hit: it crossfades from the one playing. */
static void layer_start(fd_t *e, fd_layer_t *ly, const fd_hit_t *h, uint32_t seed)
{
    fd_voice_release(&ly->v[ly->cur], 4.f);
    ly->cur ^= 1;
    fd_voice_start(&ly->v[ly->cur], h, e->sr, seed);
    ly->quiet = 0;
}

/* Nudged starts due now; returns the samples until the next one (UINT32_MAX: none). */
static uint32_t pending_run(fd_t *e)
{
    uint32_t next = UINT32_MAX;
    if (!e->npend) return next;
    for (int t = 0; t < FD_TRACKS; t++)
        for (int l = 0; l < FD_LAYERS; l++) {
            fd_layer_t *ly = &e->tr[t].ly[l];
            if (!ly->pend) continue;
            int32_t d = (int32_t)(ly->pend_at - e->clock);
            if (d <= 0) {
                ly->pend = false, e->npend--;
                layer_start(e, ly, &ly->pend_hit, ly->pend_seed);
            } else if ((uint32_t)d < next) {
                next = (uint32_t)d;
            }
        }
    return next;
}

static void fd_init(void *st, float sr)
{
    fd_t *e = st;
    memset(e, 0, offsetof(fd_t, data)); /* the patterns are set below */
    memset(&e->seq, 0, sizeof *e - offsetof(fd_t, seq));
    e->sr = sr;
    gf_mod_init(&e->mod, sr, FD_CTRL, &fd_params, fd_mod_dest_keys, FD_MOD_NDEST, fd_mod_mdest_keys, FD_MOD_NMDEST);
    for (size_t i = 0; i < fd_params.count; i++) {
        const gf_param_t *p = &fd_params.params[i];
        for (uint8_t k = 0; k < gf_param_instances(p); k++) fd_set_param(e, (uint16_t)(p->id + k), gf_param_default(p, k));
    }
    for (int s = 0; s < FD_FX_SLOTS; s++) {
        e->slot[s].owner = -1;
        fd_slot_clear(&e->slot[s]);
    }
    e->echo.owner = -1;
    fd_slot_clear(&e->echo);
    for (int t = 0; t < FD_TRACKS; t++) {
        e->tr[t].slot = -1;
        for (int l = 0; l < FD_LAYERS; l++) e->tr[t].vslot[l] = -1;
        e->tr[t].rng = gf_seed(1000u + (uint32_t)t);
        e->rec_skip[t] = -1e9;
    }
    gf_seq_data_init(&e->data);
    gf_seq_init(&e->seq);
    memset(e->ring, 0, sizeof e->ring);
    e->rng = 0x5EEDu;
    e->lim = 1.f;
    e->mgain = 1.f;
    e->bps = 2.f;
    e->host_bps = 2.f;
    e->ctrl_left = 0;
}


static void fd_set_param(void *st, uint16_t id, float plain)
{
    fd_t *e = st;
    uint8_t inst = 0;
    const gf_param_t *p = gf_param_find(&fd_params, id, &inst);
    if (!p) return;
    float v = gf_param_clamp(p, plain);
    uint16_t kind = p->slot & 0xF000u, idx = p->slot & 0xFFu;
    if (kind == FD_SLOT_EXT) {
        e->x[idx][inst] = v;
        return;
    }
    if (kind == FD_SLOT_GLOBAL) {
        float old = e->g[idx];
        e->g[idx] = v;
        switch (idx) {
        case FD_G_PATTERN:
            if (e->running) gf_seq_queue(&e->seq, &e->data, (uint8_t)v, e->g[FD_G_SWITCH] >= 0.5f, e->pos);
            else e->seq.pat = (uint8_t)v;
            break;
        case FD_G_FILL: e->seq.fill = v >= 0.5f; break;
        case FD_G_PERF:
            if ((uint8_t)v != (uint8_t)old && v >= 0.5f) { /* a new one starts from here */
                e->anchor = e->rpos;
                e->perf_t = 0;
                e->perf_rp = (float)e->rpos;
                e->perf_speed = 1.f;
            }
            break;
        default: break;
        }
        return;
    }
    int u = unit_of(p);
    if (u < 0) return;
    e->v[u][inst] = v;
    if (u == FD_T_ON && v < 0.5f) voices_release(e, inst, 4.f); /* disabled: its voices go */
    if (u == FD_T_OUT) gf_mod_set_copy(&e->mod, inst, (uint8_t)v);
}

static float fd_get_param(const void *st, uint16_t id)
{
    const fd_t *e = st;
    uint8_t inst = 0;
    const gf_param_t *p = gf_param_find(&fd_params, id, &inst);
    if (!p) return 0.f;
    uint16_t kind = p->slot & 0xF000u, idx = p->slot & 0xFFu;
    if (kind == FD_SLOT_EXT) return e->x[idx][inst];
    if (kind == FD_SLOT_GLOBAL) return e->g[idx];
    int u = unit_of(p);
    return u < 0 ? 0.f : e->v[u][inst];
}

/* ---- mixer rules (gf_mix.h) across all 32 tracks ---- */
static uint32_t solo_mask(const fd_t *e)
{
    uint32_t m = 0;
    for (int t = 0; t < FD_TRACKS; t++)
        if (e->v[FD_T_SOLO][t] >= 0.5f) m |= 1u << t;
    for (int x = 0; x < FD_EXT; x++)
        if (e->x[FD_X_SOLO][x] >= 0.5f) m |= 1u << (16 + x);
    return m;
}
static bool audible(bool on, bool mute, bool safe, uint32_t solo, int bit)
{
    if (!on) return false;
    if ((solo >> bit) & 1u) return true;
    return !mute && (solo == 0 || safe);
}

/* ---- MIDI out ---- */
static void midi_push(fd_t *e, uint32_t time, uint8_t port, uint8_t s, uint8_t d1, uint8_t d2)
{
    if (e->nmout >= FD_MOUT) return;
    gf_engine_midi_t *m = &e->mout[e->nmout++];
    m->time = time, m->port = port, m->len = 3, m->data[0] = s, m->data[1] = d1, m->data[2] = d2;
}

static void ev_push(fd_t *e, const fd_ev_t *ev)
{
    if (e->nev >= FD_EVQ) return;
    uint16_t i = e->nev++;
    for (; i > 0 && (int32_t)(e->evq[i - 1].time - ev->time) > 0; i--) e->evq[i] = e->evq[i - 1];
    e->evq[i] = *ev;
}

static void flush_ext(fd_t *e)
{
    for (uint16_t i = 0; i < e->nev; i++) {
        fd_ev_t *v = &e->evq[i];
        if (v->type == EV_EXT_OFF) midi_push(e, e->clock, v->port, (uint8_t)(0x80 | v->ch), (uint8_t)v->note, 0);
    }
    e->nev = 0; /* and the hits still due (retrigs) */
}

/* ---- triggering ---------------------------------------------------------------------------- */
static void apply_locks(fd_t *e, int t, const gf_seq_pattern_t *pat, uint8_t step)
{
    for (int u = 0; u < FD_NU; u++) e->lkon[u][t] = 0;
    if (!pat) return;
    uint16_t first = 0, n = gf_seq_locks_at(pat, (uint8_t)t, step, &first);
    for (uint16_t i = 0; i < n; i++) {
        const gf_seq_lock_t *l = &pat->locks[first + i];
        if (l->target & GF_SEQ_LOCK_CC) continue;
        uint8_t inst = 0;
        const gf_param_t *p = gf_param_find(&fd_params, l->target, &inst);
        if (!p || inst != 0 || p->scope != GF_SCOPE_PART) continue;
        int u = unit_of(p);
        if (u < 0) continue;
        e->lk[u][t] = gf_param_clamp(p, gf_param_to_plain(p, l->value / 65535.0));
        e->lkon[u][t] = 1;
    }
}

/* A hit on track t. `early`: samples before the step it comes (a sequenced hit queued at its
 * earliest voice); each voice starts its nudge after the step, now at the soonest (live hits). */
static void trigger(fd_t *e, int t, uint8_t vel, float semis, uint8_t flags, const gf_seq_pattern_t *pat, uint8_t step,
                    uint32_t early)
{
    if (e->v[FD_T_ON][t] < 0.5f) return;
    apply_locks(e, t, pat, step);
    if (!(flags & GF_STEP_TRIG)) return; /* a lock trig */
    fd_track_t *tr = &e->tr[t];
    int choke = (int)effm(e, FD_T_CHOKE, t);
    if (choke > 0)
        for (int o = 0; o < FD_TRACKS; o++)
            if (o != t && (int)effm(e, FD_T_CHOKE, o) == choke) voices_release(e, o, 6.f);
    float accent = (flags & GF_STEP_ACCENT) ? effm(e, FD_T_ACCENT, t) : 0.f;
    float level = db_lin(effm(e, FD_T_LEVEL, t));
    for (int l = 0; l < FD_LAYERS; l++) {
        if (eff(e, VU(l, FD_V_ON), t) < 0.5f) continue;
        fd_layer_t *ly = &tr->ly[l];
        float vs = eff(e, VU(l, FD_V_VEL), t), vn = vel / 127.f;
        float vint = eff(e, VU(l, FD_V_VINTAGE), t);
        fd_hit_t h;
        h.model = (uint8_t)eff(e, VU(l, FD_V_MODEL), t);
        h.tune = eff(e, VU(l, FD_V_TUNE), t) + effm(e, FD_T_TUNE, t) + semis + gf_rng_bi(&tr->rng) * vint * 0.25f;
        h.decay = eff(e, VU(l, FD_V_DECAY), t) * (1.f + gf_rng_bi(&tr->rng) * vint * 0.15f);
        h.sweep = eff(e, VU(l, FD_V_SWEEP), t);
        h.stime = eff(e, VU(l, FD_V_STIME), t);
        h.tone = eff(e, VU(l, FD_V_TONE), t);
        h.color = eff(e, VU(l, FD_V_COLOR), t);
        h.snap = eff(e, VU(l, FD_V_SNAP), t);
        h.drive = gf_clampf(eff(e, VU(l, FD_V_DRIVE), t) + accent * 0.25f, 0.f, 1.f);
        h.attack = eff(e, VU(l, FD_V_ATTACK), t);
        h.gain = ((1.f - vs) + vs * vn * vn) * (1.f + accent * 0.6f) * 0.8f;
        uint32_t seed = gf_rng_next(&tr->rng);
        int32_t delay = (int32_t)lroundf(eff(e, VU(l, FD_V_NUDGE), t) * e->sr) + (int32_t)early;
        if (ly->pend) ly->pend = false, e->npend--, layer_start(e, ly, &ly->pend_hit, ly->pend_seed); /* the last one first */
        if (delay <= 0) {
            layer_start(e, ly, &h, seed);
        } else {
            ly->pend = true, e->npend++;
            ly->pend_at = e->clock + (uint32_t)delay, ly->pend_hit = h, ly->pend_seed = seed;
        }
    }
    tr->hits++;
    gf_mod_hit(&e->mod, (uint8_t)t, vel / 127.f); /* a "Hit" source */
    tr->hitpeak = (vel / 127.f) * (level > 1.f ? 1.f : level);
}

/* ---- the sequencer --------------------------------------------------------------------------- */
typedef struct {
    fd_t *e;
    uint32_t t0;   /* sample clock at the window's start */
    double b0, spb; /* its beat, samples per beat */
} emit_ctx_t;

/* Voice nudges: the earliest (most negative, <= 0) of a sequenced hit's voices, seconds. A step's
 * own hit takes its locks; fills and retrigs, the locks holding now (as trigger() will). */
static float earliest_nudge(const fd_t *e, const gf_seq_event_t *s)
{
    int t = s->track;
    const gf_seq_pattern_t *p = &e->data.pat[s->pat < GF_SEQ_PATTERNS ? s->pat : 0];
    bool own = !(s->fill || s->hit > 0);
    float m = 0.f;
    for (int l = 0; l < FD_LAYERS; l++) {
        uint16_t v = 0;
        float on = own && gf_seq_lock_get(p, (uint8_t)t, s->step, FD_VOICE_ID(l, FD_V_ON), &v) ? (v >= 32768 ? 1.f : 0.f)
                                                                                                  : (own ? e->v[VU(l, FD_V_ON)][t] : eff(e, VU(l, FD_V_ON), t));
        if (on < 0.5f) continue;
        float n = own ? e->v[VU(l, FD_V_NUDGE)][t] : eff(e, VU(l, FD_V_NUDGE), t);
        if (own && gf_seq_lock_get(p, (uint8_t)t, s->step, FD_VOICE_ID(l, FD_V_NUDGE), &v))
            n = -FD_NUDGE_MAX + 2.f * FD_NUDGE_MAX * (float)v / 65535.f;
        if (n < m) m = n;
    }
    return m;
}

/* The sequencer runs this far ahead (seconds): FD_NUDGE_MAX while a voice may start early. */
static float lookahead(const fd_t *e)
{
    if (e->nudge_locks) return FD_NUDGE_MAX;
    for (int t = 0; t < FD_TRACKS; t++)
        for (int l = 0; l < FD_LAYERS; l++)
            if (e->v[VU(l, FD_V_NUDGE)][t] < 0.f) return FD_NUDGE_MAX;
    return 0.f;
}

static void scan_nudge_locks(fd_t *e)
{
    e->nudge_locks = false;
    for (int p = 0; p < GF_SEQ_PATTERNS && !e->nudge_locks; p++)
        for (uint16_t i = 0; i < e->data.pat[p].nlocks; i++) {
            uint16_t tg = e->data.pat[p].locks[i].target;
            for (int l = 0; l < FD_LAYERS; l++)
                if (tg == FD_VOICE_ID(l, FD_V_NUDGE)) e->nudge_locks = true;
        }
}

static void on_seq(void *ctx, const gf_seq_event_t *s)
{
    emit_ctx_t *c = ctx;
    fd_t *e = c->e;
    if (s->track < FD_TRACKS && s->hit == 0 && fabs(s->time - e->rec_skip[s->track]) < 1e-4) return; /* just recorded */
    double off = (s->time - c->b0) * c->spb;
    fd_ev_t ev;
    memset(&ev, 0, sizeof ev);
    ev.time = c->t0 + (uint32_t)(off > 0 ? off + 0.5 : 0);
    ev.track = s->track, ev.vel = s->vel, ev.step = s->step, ev.pat = s->pat, ev.flags = s->flags, ev.note = s->note;
    ev.fill = s->fill || s->hit > 0;
    if (s->track < FD_TRACKS) {
        ev.type = EV_TRIG;
        /* its earliest voice: queue it that much sooner, as far as the sequencer ran ahead */
        double soon = -(double)earliest_nudge(e, s) * (double)e->sr;
        if (soon > 0.5 && (int32_t)(ev.time - c->t0) > 0) { /* (the clock wraps) */
            uint32_t ahead = ev.time - c->t0, k = (uint32_t)(soon + 0.5);
            ev.early = k < ahead ? k : ahead;
            ev.time -= ev.early;
        }
        ev_push(e, &ev);
        return;
    }
    if (!(s->flags & GF_STEP_TRIG)) {
        if (!(s->flags & GF_STEP_LOCK)) return;
    }
    ev.type = EV_EXT_ON;
    ev_push(e, &ev);
    if (s->flags & GF_STEP_TRIG) { /* its note-off, `gate` later (the note is decided at the note-on) */
        fd_ev_t off_ev = ev;
        off_ev.type = EV_EXT_OFF;
        off_ev.time = ev.time + (uint32_t)(s->gate * c->spb + 1.0);
        int x = s->track - FD_TRACKS;
        off_ev.port = (uint8_t)(e->x[FD_X_PORT][x] - 1);
        off_ev.ch = (uint8_t)(e->x[FD_X_CHANNEL][x] - 1);
        int note = (int)e->x[FD_X_NOTE][x] + s->note;
        off_ev.note = (int8_t)(note < 0 ? 0 : note > 127 ? 127 : note);
        ev_push(e, &off_ev);
    }
}

static void ext_event(fd_t *e, const fd_ev_t *ev)
{
    int x = ev->track - FD_TRACKS;
    if (x < 0 || x >= FD_EXT) return;
    if (ev->type == EV_EXT_OFF) {
        midi_push(e, e->clock, ev->port, (uint8_t)(0x80 | ev->ch), (uint8_t)ev->note, 0);
        return;
    }
    uint32_t solo = solo_mask(e);
    bool on = audible(e->x[FD_X_ON][x] >= 0.5f, e->x[FD_X_MUTE][x] >= 0.5f, e->x[FD_X_SAFE][x] >= 0.5f, solo, 16 + x);
    uint8_t port = (uint8_t)(e->x[FD_X_PORT][x] - 1), ch = (uint8_t)(e->x[FD_X_CHANNEL][x] - 1);
    int n = (int)e->x[FD_X_NOTE][x] + ev->note;
    uint8_t note = (uint8_t)(n < 0 ? 0 : n > 127 ? 127 : n);
    if (!on) { /* not heard: its note-off goes too, unsent */
        for (uint16_t i = 0; i < e->nev; i++) {
            fd_ev_t *o = &e->evq[i];
            if (o->type == EV_EXT_OFF && o->track == ev->track && o->step == ev->step && o->port == port && o->ch == ch &&
                (uint8_t)o->note == note) {
                memmove(o, o + 1, (size_t)(e->nev - i - 1) * sizeof *o);
                e->nev--;
                break;
            }
        }
        return;
    }
    if (!ev->fill) { /* the step's CC locks first */
        const gf_seq_pattern_t *p = &e->data.pat[ev->pat < GF_SEQ_PATTERNS ? ev->pat : 0];
        uint16_t first = 0, k = gf_seq_locks_at(p, ev->track, ev->step, &first);
        for (uint16_t i = 0; i < k; i++) {
            const gf_seq_lock_t *l = &p->locks[first + i];
            if (l->target & GF_SEQ_LOCK_CC)
                midi_push(e, e->clock, port, (uint8_t)(0xB0 | ch), (uint8_t)(l->target & 0x7F), (uint8_t)(l->value >> 9));
        }
    }
    if (!(ev->flags & GF_STEP_TRIG)) return;
    /* the same note still sounding (its off is queued): end it first */
    for (uint16_t i = 0; i < e->nev; i++) {
        fd_ev_t *o = &e->evq[i];
        if (o->type == EV_EXT_OFF && o->port == port && o->ch == ch && (uint8_t)o->note == note &&
            (int32_t)(o->time - e->clock) > 0 && o->track == ev->track && o->step != ev->step) {
            midi_push(e, e->clock, port, (uint8_t)(0x80 | ch), note, 0);
            memmove(o, o + 1, (size_t)(e->nev - i - 1) * sizeof *o);
            e->nev--;
            break;
        }
    }
    float v = ev->vel * e->x[FD_X_LEVEL][x];
    uint8_t vel = (uint8_t)(v < 1 ? 1 : v > 127 ? 127 : v);
    midi_push(e, e->clock, port, (uint8_t)(0x90 | ch), note, vel);
    e->ext_hits[x]++;
    e->ext_hitpeak[x] = vel / 127.f;
    if (e->ext_hitpeak[x] > e->tpeak[16 + x]) e->tpeak[16 + x] = e->ext_hitpeak[x];
}

static void handle(fd_t *e, const fd_ev_t *ev)
{
    if (ev->type != EV_TRIG) {
        ext_event(e, ev);
        return;
    }
    const gf_seq_pattern_t *p = ev->fill ? NULL : &e->data.pat[ev->pat < GF_SEQ_PATTERNS ? ev->pat : 0];
    if (ev->fill && !(ev->flags & GF_STEP_TRIG)) return;
    if (ev->fill) { /* a retrig or a generated hit: the step's locks stay as they are */
        int t = ev->track;
        if (e->v[FD_T_ON][t] < 0.5f) return;
        uint8_t save[FD_NU];
        for (int u = 0; u < FD_NU; u++) save[u] = e->lkon[u][t];
        trigger(e, t, ev->vel, (float)ev->note, ev->flags, NULL, 0, ev->early);
        for (int u = 0; u < FD_NU; u++) e->lkon[u][t] = save[u];
        return;
    }
    trigger(e, ev->track, ev->vel, (float)ev->note, ev->flags, p, ev->step, ev->early);
}

static void seq_stop(fd_t *e)
{
    e->running = false;
    flush_ext(e);
    for (int t = 0; t < GF_SEQ_TRACKS; t++) e->seq.playhead[t] = 0xFF;
}

/* Once a control block: run or stop, and queue the next block's hits. */
static void seq_tick(fd_t *e)
{
    bool want = e->host_playing || e->g[FD_G_PLAY] >= 0.5f;
    e->bps = e->host_playing ? e->host_bps : e->g[FD_G_BPM] / 60.f;
    if (e->bps < 0.1f) e->bps = 0.1f;
    if (want && !e->running) {
        e->running = true;
        e->pos = e->host_playing ? e->host_beats : 0.0;
        double origin = floor(e->pos / 4.0 + 1e-9) * 4.0;
        gf_seq_start(&e->seq, (uint8_t)e->g[FD_G_PATTERN], origin);
        e->spos = e->pos;
    } else if (!want && e->running) {
        seq_stop(e);
    }
    e->seq.swing = e->g[FD_G_SWING];
    e->seq.fill = e->g[FD_G_FILL] >= 0.5f;
    e->seq.fill_every = fd_fill_every[(int)e->g[FD_G_FILLEVERY] % FD_NUM_FILLEVERY];
    e->seq.fill_style = (uint8_t)(e->g[FD_G_FILLSTYLE] * 100.f + 0.5f);
    if (!e->running) return;
    double db = FD_CTRL * (double)e->bps / (double)e->sr;
    /* this block, and ahead of it while voices are nudged early (their hits queue sooner) */
    double to = e->pos + db + (double)lookahead(e) * (double)e->bps;
    if (e->spos < e->pos) e->spos = e->pos;
    if (to > e->spos) {
        emit_ctx_t c = {e, e->clock, e->pos, (double)e->sr / (double)e->bps};
        gf_seq_run(&e->seq, &e->data, e->spos, to, on_seq, &c);
        e->spos = to;
    }
    e->pos += db;
}

/* Live recording: a key played while the sequencer runs (seq.rec) goes into the playing pattern. */
static void record(fd_t *e, int t, uint8_t vel, int8_t note)
{
    double now = e->pos - (double)e->ctrl_left * (double)e->bps / (double)e->sr;
    uint8_t step = 0;
    int8_t raw = 0;
    gf_seq_locate(&e->seq, &e->data, (uint8_t)t, now, &step, &raw);
    int8_t micro = (int8_t)lroundf(raw * (1.f - e->g[FD_G_RECQ]));
    gf_seq_pattern_t *p = &e->data.pat[e->seq.pat];
    gf_seq_step_t s = p->step[t][step];
    if (!(s.flags & GF_STEP_TRIG)) s = gf_seq_step_default();
    s.flags |= GF_STEP_TRIG;
    s.vel = vel;
    s.note = note;
    s.micro = micro;
    uint8_t cmd[GF_SEQ_CMD];
    gf_seq_cmd_step(cmd, e->seq.pat, (uint8_t)t, step, &s);
    gf_seq_apply(&e->data, cmd);
    if (e->ncout < FD_COUT) memcpy(e->cout[e->ncout++], cmd, GF_SEQ_CMD);
    /* already queued (the sequencer runs ahead for nudged voices): the live hit stands for it */
    for (uint16_t i = 0; i < e->nev; i++) {
        fd_ev_t *o = &e->evq[i];
        if (o->type == EV_TRIG && o->track == t && o->step == step && o->pat == e->seq.pat && !o->fill) {
            memmove(o, o + 1, (size_t)(e->nev - i - 1) * sizeof *o);
            e->nev--;
            break;
        }
    }
    /* the step may still be ahead in this loop (quantized forward): it was just played */
    double L = gf_seq_step_beats(&p->trk[t]);
    e->rec_skip[t] = now - raw * L / 48.0 + micro * L / 48.0;
}

/* ---- MIDI in --------------------------------------------------------------------------------- */
static void fd_note_on(void *st, uint8_t part, uint8_t note, uint8_t vel)
{
    fd_t *e = st;
    if (vel == 0) return;
    if (e->g[FD_G_INPUT] >= 0.5f) { /* drum map: the tracks this note is, once per note and moment */
        if (e->map_stamp[note & 127] == e->clock + 1u) return;
        e->map_stamp[note & 127] = e->clock + 1u;
        for (int t = 0; t < FD_TRACKS; t++)
            if ((int)e->v[FD_T_NOTE][t] == note) {
                trigger(e, t, vel, 0.f, GF_STEP_TRIG, NULL, 0, 0);
                if (e->running && e->g[FD_G_REC] >= 0.5f) record(e, t, vel, 0);
            }
        return;
    }
    if (part >= FD_TRACKS) return;
    trigger(e, part, vel, (float)note - 60.f, GF_STEP_TRIG, NULL, 0, 0);
    if (e->running && e->g[FD_G_REC] >= 0.5f) record(e, part, vel, (int8_t)(note - 60));
}

static void fd_note_off(void *st, uint8_t part, uint8_t note) { (void)st, (void)part, (void)note; } /* one-shots */

static void fd_all_off(void *st, bool hard);
static void fd_cc(void *st, uint8_t part, uint8_t ctrl, uint8_t val)
{
    fd_t *e = st;
    (void)val;
    if ((ctrl == 120 || ctrl == 123) && part < FD_TRACKS) voices_release(e, part, ctrl == 120 ? 2.f : 30.f);
}
static void fd_bend(void *st, uint8_t part, int16_t value) { (void)st, (void)part, (void)value; }
static void fd_pressure(void *st, uint8_t part, uint8_t value) { (void)st, (void)part, (void)value; }

static void fd_transport(void *st, bool playing) { ((fd_t *)st)->host_playing = playing; }

static void fd_clock(void *st, float beats, float bps)
{
    fd_t *e = st;
    e->host_bps = bps > 0.1f ? bps : 0.1f;
    e->host_beats = (double)beats;
    if (!e->running || !e->host_playing) return;
    /* where we are now vs the host (both wrap at GF_BEAT_WRAP): a jump = relocate */
    double now = e->pos - (double)e->ctrl_left * (double)e->bps / (double)e->sr;
    double d = fmod((double)beats - fmod(now, GF_BEAT_WRAP) + 1.5 * GF_BEAT_WRAP, GF_BEAT_WRAP) - 0.5 * GF_BEAT_WRAP;
    if (fabs(d) > 0.02) {
        e->pos += d;
        e->spos = e->pos; /* run again from the new place */
        e->nev = 0; /* what was queued belongs to the old place */
        flush_ext(e);
    }
}

/* ---- control rate -------------------------------------------------------------------------- */
static void svf_set(float *g, float *k, float hz, float reso, float sr)
{
    *g = gf_tpt_g(hz, sr);
    *k = 2.f - 1.9f * reso;
}

static void slots_update(fd_t *e)
{
    /* release: owners that don't want one any more, once quiet */
    for (int s = 0; s < FD_FX_SLOTS; s++) {
        fd_slot_t *sl = &e->slot[s];
        if (sl->owner < 0) continue;
        int o = sl->owner, t = o < FD_TRACKS ? o : (o - FD_TRACKS) / FD_LAYERS, l = (o - FD_TRACKS) % FD_LAYERS;
        float d = o < FD_TRACKS ? effm(e, FD_T_DELAY, t) : eff(e, VU(l, FD_V_DELAY), t);
        float r = o < FD_TRACKS ? effm(e, FD_T_REVERB, t) : eff(e, VU(l, FD_V_REVERB), t);
        bool layer_on = o < FD_TRACKS || eff(e, VU(l, FD_V_ON), t) >= 0.5f;
        if ((d > 0.001f || r > 0.001f) && layer_on) continue;
        if (sl->quiet > (uint32_t)(e->sr * 0.5f)) {
            if (o < FD_TRACKS) e->tr[t].slot = -1;
            else e->tr[t].vslot[l] = -1;
            sl->owner = -1;
        }
    }
    /* claim: tracks first, then voices */
    for (int o = 0; o < FD_TRACKS * (1 + FD_LAYERS); o++) {
        int t = o < FD_TRACKS ? o : (o - FD_TRACKS) / FD_LAYERS, l = o < FD_TRACKS ? 0 : (o - FD_TRACKS) % FD_LAYERS;
        int8_t *have = o < FD_TRACKS ? &e->tr[t].slot : &e->tr[t].vslot[l];
        if (*have >= 0) continue;
        if (e->v[FD_T_ON][t] < 0.5f) continue;
        float d = o < FD_TRACKS ? effm(e, FD_T_DELAY, t) : eff(e, VU(l, FD_V_DELAY), t);
        float r = o < FD_TRACKS ? effm(e, FD_T_REVERB, t) : eff(e, VU(l, FD_V_REVERB), t);
        if (o >= FD_TRACKS && eff(e, VU(l, FD_V_ON), t) < 0.5f) continue;
        if (d <= 0.001f && r <= 0.001f) continue;
        for (int s = 0; s < FD_FX_SLOTS; s++)
            if (e->slot[s].owner < 0) {
                e->slot[s].owner = (int16_t)(o < FD_TRACKS ? t : FD_TRACKS + t * FD_LAYERS + l);
                fd_slot_clear(&e->slot[s]);
                *have = (int8_t)s;
                break;
            }
    }
    /* settings */
    for (int s = 0; s < FD_FX_SLOTS; s++) {
        fd_slot_t *sl = &e->slot[s];
        if (sl->owner < 0) continue;
        int o = sl->owner, t = o < FD_TRACKS ? o : (o - FD_TRACKS) / FD_LAYERS, l = (o - FD_TRACKS) % FD_LAYERS;
        if (o < FD_TRACKS)
            fd_slot_set(sl, fd_dtime_beats[(int)effm(e, FD_T_DTIME, t) % FD_NUM_DTIMES], e->bps, effm(e, FD_T_DFB, t),
                        effm(e, FD_T_RSIZE, t), effm(e, FD_T_RDAMP, t), e->sr);
        else
            fd_slot_set(sl, fd_dtime_beats[(int)eff(e, VU(l, FD_V_DTIME), t) % FD_NUM_DTIMES], e->bps,
                        eff(e, VU(l, FD_V_DFB), t), eff(e, VU(l, FD_V_RSIZE), t), 0.4f, e->sr);
    }
}

static void control(fd_t *e)
{
    /* modulation first: this period's settings */
    float rows[GF_PARTS][GF_MOD_NROWS];
    const float *rp[GF_PARTS + 1];
    for (int t = 0; t < FD_TRACKS; t++) {
        for (int i = 0; i < GF_MOD_NROWS; i++) rows[t][i] = eff(e, FD_T_MOD0 + i, t); /* lockable */
        rp[t] = rows[t];
    }
    rp[GF_MOD_MASTER] = &e->g[FD_G_MOD0];
    gf_mod_tick(&e->mod, rp);
    seq_tick(e);
    uint32_t solo = solo_mask(e);
    float sr = e->sr;
    for (int t = 0; t < FD_TRACKS; t++) {
        fd_track_t *tr = &e->tr[t];
        bool on = e->v[FD_T_ON][t] >= 0.5f;
        bool heard = audible(on, e->v[FD_T_MUTE][t] >= 0.5f, e->v[FD_T_SAFE][t] >= 0.5f, solo, t);
        float lvl = heard ? db_lin(effm(e, FD_T_LEVEL, t)) : 0.f, pan = effm(e, FD_T_PAN, t);
        tr->tl = lvl * (pan > 0.f ? 1.f - pan : 1.f);
        tr->tr = lvl * (pan < 0.f ? 1.f + pan : 1.f);
        fd_eq3_set(&tr->eq, effm(e, FD_T_EQLOW, t), effm(e, FD_T_EQMID, t), effm(e, FD_T_EQFREQ, t), effm(e, FD_T_EQHIGH, t), sr);
        tr->ftype = (uint8_t)effm(e, FD_T_FTYPE, t);
        if (tr->ftype) svf_set(&tr->fg, &tr->fk, effm(e, FD_T_CUTOFF, t), effm(e, FD_T_RESO, t), sr);
        float ratio = effm(e, FD_T_CRATIO, t);
        tr->comp_on = ratio > 1.01f || effm(e, FD_T_CMAKEUP, t) > 0.05f;
        if (tr->comp_on)
            fd_comp_set(&tr->comp, effm(e, FD_T_CTHRESH, t), ratio, effm(e, FD_T_CATTACK, t), effm(e, FD_T_CRELEASE, t),
                        effm(e, FD_T_CMAKEUP, t), sr);
        tr->punch = effm(e, FD_T_PUNCH, t);
        tr->vint = effm(e, FD_T_VINTAGE, t);
        tr->vlpc = 1.f - expf(-GF_TWO_PI * (19000.f - tr->vint * 13000.f) / sr);
        tr->dsend = effm(e, FD_T_DELAY, t);
        tr->rsend = effm(e, FD_T_REVERB, t);
        for (int l = 0; l < FD_LAYERS; l++) {
            fd_layer_t *ly = &tr->ly[l];
            float lv = db_lin(eff(e, VU(l, FD_V_LEVEL), t)), lp = eff(e, VU(l, FD_V_PAN), t);
            ly->tl = lv * (lp > 0.f ? 1.f - lp : 1.f);
            ly->tr = lv * (lp < 0.f ? 1.f + lp : 1.f);
            fd_eq3_set(&ly->eq, eff(e, VU(l, FD_V_EQLOW), t), eff(e, VU(l, FD_V_EQMID), t), eff(e, VU(l, FD_V_EQFREQ), t),
                       eff(e, VU(l, FD_V_EQHIGH), t), sr);
            ly->ftype = (uint8_t)eff(e, VU(l, FD_V_FTYPE), t);
            if (ly->ftype) svf_set(&ly->fg, &ly->fk, eff(e, VU(l, FD_V_CUTOFF), t), eff(e, VU(l, FD_V_RESO), t), sr);
            ly->vint = eff(e, VU(l, FD_V_VINTAGE), t);
            ly->vlpc = 1.f - expf(-GF_TWO_PI * (19000.f - ly->vint * 12000.f) / sr);
            ly->dsend = eff(e, VU(l, FD_V_DELAY), t);
            ly->rsend = eff(e, VU(l, FD_V_REVERB), t);
        }
    }
    slots_update(e);
    /* master */
    float key[5] = {gm(e, FD_G_EQLOW), gm(e, FD_G_EQLMID), gm(e, FD_G_EQHMID), gm(e, FD_G_EQHIGH), sr};
    if (memcmp(key, e->mkey, sizeof key) != 0) {
        memcpy(e->mkey, key, sizeof key);
        e->mc[0] = fd_bq_design(FD_BQ_LOWSHELF, 80.f, key[0], 0.7f, sr);
        e->mc[1] = fd_bq_design(FD_BQ_PEAK, 400.f, key[1], 0.8f, sr);
        e->mc[2] = fd_bq_design(FD_BQ_PEAK, 2500.f, key[2], 0.8f, sr);
        e->mc[3] = fd_bq_design(FD_BQ_HIGHSHELF, 10000.f, key[3], 0.7f, sr);
    }
    float a = gm(e, FD_G_COMP);
    fd_comp_set(&e->mcomp, -4.f - a * 20.f, 1.f + a * 3.f, 0.01f, 0.12f, a * 4.f, sr);
    float d = gm(e, FD_G_DRIVE);
    e->drive_k = 1.f + d * 4.f;
    e->drive_n = (1.f + d * 0.6f) / e->drive_k; /* unity for small signals: drive rounds the peaks */
    float vol = db_lin(gm(e, FD_G_VOLUME));
    e->mgain = vol;
    uint8_t perf = (uint8_t)e->g[FD_G_PERF];
    e->perf = perf;
    fd_slot_set(&e->echo, 0.75f, e->bps, 0.55f, 0.f, 0.5f, sr);
}

/* ---- audio ----------------------------------------------------------------------------------- */
static bool layer_busy(const fd_layer_t *ly) { return ly->v[0].active || ly->v[1].active; }

static void track_span(fd_t *e, int t, float *ml, float *mr, uint32_t n)
{
    fd_track_t *tr = &e->tr[t];
    bool busy = false;
    for (int l = 0; l < FD_LAYERS; l++) busy |= layer_busy(&tr->ly[l]) || tr->ly[l].quiet < (uint32_t)(e->sr * FD_TAIL_S);
    bool slots = tr->slot >= 0;
    for (int l = 0; l < FD_LAYERS; l++) slots |= tr->vslot[l] >= 0;
    if (!busy && tr->idle > (uint32_t)(e->sr * FD_TAIL_S) && !slots) return;
    float tl[FD_CTRL] = {0}, trr[FD_CTRL] = {0}, sdl[FD_CTRL] = {0}, sdr[FD_CTRL] = {0}, srl[FD_CTRL] = {0}, srr[FD_CTRL] = {0};
    float sm = 1.f - expf(-1.f / (0.004f * e->sr));
    bool any = false;
    for (int l = 0; l < FD_LAYERS; l++) {
        fd_layer_t *ly = &tr->ly[l];
        bool lbusy = layer_busy(ly);
        int vs = tr->vslot[l];
        if (!lbusy && ly->quiet >= (uint32_t)(e->sr * FD_TAIL_S)) {
            if (vs >= 0) { /* its delay / reverb tail */
                float z[FD_CTRL] = {0};
                fd_slot_process(&e->slot[vs], z, z, z, z, tl, trr, n);
                any = true;
            }
            continue;
        }
        float m[FD_CTRL] = {0};
        fd_voice_render(&ly->v[0], m, n);
        fd_voice_render(&ly->v[1], m, n);
        float ll[FD_CTRL], lr[FD_CTRL], pk = 0.f;
        for (uint32_t i = 0; i < n; i++) {
            float x = m[i];
            if (ly->vint > 0.01f) {
                x = gf_tanh(x * (1.f + ly->vint * 2.f)) / (1.f + ly->vint);
                ly->vlp += (x - ly->vlp) * ly->vlpc;
                x = ly->vlp = gf_flush(ly->vlp);
            }
            if (ly->eq.on)
                for (int b = 0; b < 3; b++) x = fd_bq_tick(&ly->eqs[b], &ly->eq.c[b], x);
            if (ly->ftype) {
                float g = ly->fg, k = ly->fk, a1 = 1.f / (1.f + g * (g + k)), a2 = g * a1, a3 = g * a2;
                float v3 = x - ly->svf[1], v1 = a1 * ly->svf[0] + a2 * v3, v2 = ly->svf[1] + a2 * ly->svf[0] + a3 * v3;
                ly->svf[0] = gf_flush(2.f * v1 - ly->svf[0]);
                ly->svf[1] = gf_flush(2.f * v2 - ly->svf[1]);
                x = ly->ftype == FD_FILTER_LP ? v2 : ly->ftype == FD_FILTER_BP ? v1 * k : x - k * v1 - v2;
            }
            ly->gl += (ly->tl - ly->gl) * sm;
            ly->gr += (ly->tr - ly->gr) * sm;
            ll[i] = x * ly->gl;
            lr[i] = x * ly->gr;
            float a = fabsf(x) * (ly->gl > ly->gr ? ly->gl : ly->gr);
            if (a > pk) pk = a;
        }
        if (pk > ly->peak) ly->peak = pk;
        if (lbusy) ly->quiet = 0;
        else ly->quiet += n;
        for (uint32_t i = 0; i < n; i++) tl[i] += ll[i], trr[i] += lr[i];
        if (vs >= 0) { /* its own delay / reverb, back into the track */
            float dl[FD_CTRL], dr[FD_CTRL], rl[FD_CTRL], rr[FD_CTRL];
            for (uint32_t i = 0; i < n; i++)
                dl[i] = ll[i] * ly->dsend, dr[i] = lr[i] * ly->dsend, rl[i] = ll[i] * ly->rsend, rr[i] = lr[i] * ly->rsend;
            fd_slot_process(&e->slot[vs], dl, dr, rl, rr, tl, trr, n);
        } else if (tr->slot >= 0 && (ly->dsend > 0.001f || ly->rsend > 0.001f)) {
            for (uint32_t i = 0; i < n; i++)
                sdl[i] += ll[i] * ly->dsend, sdr[i] += lr[i] * ly->dsend, srl[i] += ll[i] * ly->rsend, srr[i] += lr[i] * ly->rsend;
        }
        any = true;
    }
    /* the track bus */
    float pk = 0.f;
    bool src = gf_mod_taps(&e->mod, (uint8_t)t); /* pre-fader: a "Track" source (a muted ghost kick ducks), its copy out */
    float pfl[FD_CTRL], pfr[FD_CTRL];
    for (uint32_t i = 0; i < n; i++) {
        float x = tl[i], y = trr[i];
        if (tr->eq.on)
            for (int b = 0; b < 3; b++) x = fd_bq_tick(&tr->eqs[0][b], &tr->eq.c[b], x), y = fd_bq_tick(&tr->eqs[1][b], &tr->eq.c[b], y);
        if (tr->ftype) {
            float g = tr->fg, k = tr->fk, a1 = 1.f / (1.f + g * (g + k)), a2 = g * a1, a3 = g * a2;
            for (int c = 0; c < 2; c++) {
                float *s = tr->svf[c], in = c ? y : x;
                float v3 = in - s[1], v1 = a1 * s[0] + a2 * v3, v2 = s[1] + a2 * s[0] + a3 * v3;
                s[0] = gf_flush(2.f * v1 - s[0]);
                s[1] = gf_flush(2.f * v2 - s[1]);
                float o = tr->ftype == FD_FILTER_LP ? v2 : tr->ftype == FD_FILTER_BP ? v1 * k : in - k * v1 - v2;
                if (c) y = o;
                else x = o;
            }
        }
        float lev = fabsf(x) > fabsf(y) ? fabsf(x) : fabsf(y);
        if (tr->comp_on) {
            float g = fd_comp_gain(&tr->comp, lev);
            x *= g, y *= g;
        }
        if (tr->punch > 0.01f) { /* transient shaper: lift what jumps above the slow envelope */
            tr->pf += (lev - tr->pf) * (lev > tr->pf ? 0.5f : 0.01f);
            tr->ps += (lev - tr->ps) * 0.0015f;
            tr->pf = gf_flush(tr->pf), tr->ps = gf_flush(tr->ps);
            float boost = tr->pf > tr->ps ? (tr->pf - tr->ps) / (tr->pf + 1e-4f) : 0.f;
            float g = 1.f + tr->punch * 1.5f * boost;
            x *= g, y *= g;
        }
        if (tr->vint > 0.01f) {
            float k = 1.f + tr->vint * 1.5f;
            x = gf_tanh(x * k) / k * (1.f + tr->vint * 0.4f);
            y = gf_tanh(y * k) / k * (1.f + tr->vint * 0.4f);
            tr->vlp[0] += (x - tr->vlp[0]) * tr->vlpc;
            tr->vlp[1] += (y - tr->vlp[1]) * tr->vlpc;
            x = tr->vlp[0] = gf_flush(tr->vlp[0]);
            y = tr->vlp[1] = gf_flush(tr->vlp[1]);
        }
        if (src) pfl[i] = x, pfr[i] = y;
        tr->gl += (tr->tl - tr->gl) * sm;
        tr->gr += (tr->tr - tr->gr) * sm;
        x *= tr->gl, y *= tr->gr;
        ml[i] += x, mr[i] += y;
        if (tr->slot >= 0)
            sdl[i] += x * tr->dsend, sdr[i] += y * tr->dsend, srl[i] += x * tr->rsend, srr[i] += y * tr->rsend;
        float a = fabsf(x) > fabsf(y) ? fabsf(x) : fabsf(y);
        if (a > pk) pk = a;
    }
    if (src) gf_mod_tap(&e->mod, (uint8_t)t, pfl, pfr, n);
    if (tr->slot >= 0) fd_slot_process(&e->slot[tr->slot], sdl, sdr, srl, srr, ml, mr, n);
    if (pk > tr->peak) tr->peak = pk;
    if (busy || any) tr->idle = 0;
    else tr->idle += n;
}

static float ring_at(const fd_t *e, int c, float pos)
{
    while (pos < 0.f) pos += FD_PERF_LEN;
    uint32_t i0 = (uint32_t)pos % FD_PERF_LEN, i1 = (i0 + 1) % FD_PERF_LEN;
    float f = pos - floorf(pos);
    return e->ring[c][i0] + (e->ring[c][i1] - e->ring[c][i0]) * f;
}

static void master_span(fd_t *e, float *l, float *r, uint32_t n)
{
    float spb = e->sr / e->bps, amt = gm(e, FD_G_PERFAMT);
    for (uint32_t i = 0; i < n; i++) {
        float x = l[i], y = r[i];
        for (int b = 0; b < 4; b++) x = fd_bq_tick(&e->ms[0][b], &e->mc[b], x), y = fd_bq_tick(&e->ms[1][b], &e->mc[b], y);
        float lev = fabsf(x) > fabsf(y) ? fabsf(x) : fabsf(y);
        float g = fd_comp_gain(&e->mcomp, lev);
        x *= g, y *= g;
        x = gf_tanh(x * e->drive_k) * e->drive_n;
        y = gf_tanh(y * e->drive_k) * e->drive_n;
        /* performance FX: the dry signal goes into a ring; the effect reads it back */
        e->ring[0][e->rpos] = x;
        e->ring[1][e->rpos] = y;
        float wx = x, wy = y;
        uint8_t p = e->perf;
        if (p != FD_PERF_OFF) {
            float t = (float)e->perf_t;
            switch (p) {
            case FD_PERF_STUTTER4: case FD_PERF_STUTTER8: case FD_PERF_STUTTER16: case FD_PERF_STUTTER32: {
                float len = spb * (p == FD_PERF_STUTTER4 ? 1.f : p == FD_PERF_STUTTER8 ? 0.5f : p == FD_PERF_STUTTER16 ? 0.25f : 0.125f);
                if (len > FD_PERF_LEN / 2) len = FD_PERF_LEN / 2;
                float ph = fmodf(t, len), pos = (float)e->anchor - len + ph;
                float fade = ph < 64.f ? ph / 64.f : (len - ph < 64.f ? (len - ph) / 64.f : 1.f);
                wx = ring_at(e, 0, pos) * fade, wy = ring_at(e, 1, pos) * fade;
                break;
            }
            case FD_PERF_TAPESTOP: {
                e->perf_speed -= 1.f / (spb * (2.f - amt * 1.5f));
                if (e->perf_speed < 0.f) e->perf_speed = 0.f;
                e->perf_rp += e->perf_speed;
                float lag = (float)e->rpos - e->perf_rp;
                if (lag < 0.f) lag += FD_PERF_LEN;
                if (lag > FD_PERF_LEN - 4) e->perf_rp = (float)e->rpos;
                wx = ring_at(e, 0, e->perf_rp) * e->perf_speed, wy = ring_at(e, 1, e->perf_rp) * e->perf_speed;
                break;
            }
            case FD_PERF_LPF: case FD_PERF_HPF: {
                float prog = t / (spb * 2.f);
                if (prog > 1.f) prog = 1.f;
                float hz = p == FD_PERF_LPF ? 18000.f * powf((150.f + (1.f - amt) * 3000.f) / 18000.f, prog)
                                            : 20.f * powf((300.f + amt * 6000.f) / 20.f, prog);
                float gg = gf_tpt_g(hz, e->sr), k = 0.7f, a1 = 1.f / (1.f + gg * (gg + k)), a2 = gg * a1, a3 = gg * a2;
                for (int c = 0; c < 2; c++) {
                    float *s = e->psvf[c], in = c ? wy : wx;
                    float v3 = in - s[1], v1 = a1 * s[0] + a2 * v3, v2 = s[1] + a2 * s[0] + a3 * v3;
                    s[0] = gf_flush(2.f * v1 - s[0]);
                    s[1] = gf_flush(2.f * v2 - s[1]);
                    float o = p == FD_PERF_LPF ? v2 : in - k * v1 - v2;
                    if (c) wy = o;
                    else wx = o;
                }
                break;
            }
            case FD_PERF_CRUSH: {
                if (e->crush_left == 0) {
                    e->crush[0] = x, e->crush[1] = y;
                    e->crush_left = 1u + (uint32_t)(amt * amt * 40.f);
                }
                e->crush_left--;
                float q = gf_exp2(12.f - amt * 9.f);
                wx = floorf(e->crush[0] * q) / q, wy = floorf(e->crush[1] * q) / q;
                break;
            }
            case FD_PERF_REVERSE: {
                float len = spb * 2.f;
                if (len > FD_PERF_LEN / 2) len = FD_PERF_LEN / 2;
                float pos = (float)e->anchor - fmodf(t, len);
                wx = ring_at(e, 0, pos), wy = ring_at(e, 1, pos);
                break;
            }
            default: break;
            }
            e->perf_t++;
        }
        float target = p == FD_PERF_OFF || p == FD_PERF_ECHO ? 0.f : 1.f;
        e->perf_mix += (target - e->perf_mix) * 0.004f;
        x = x + (wx - x) * e->perf_mix;
        y = y + (wy - y) * e->perf_mix;
        e->rpos = (e->rpos + 1) % FD_PERF_LEN;
        /* echo throw: the master into a synced echo while held; its tail rings on */
        float ein = p == FD_PERF_ECHO ? 1.f : 0.f;
        e->echo_in += (ein - e->echo_in) * 0.004f;
        if (e->echo_in > 1e-4f || e->echo.quiet < (uint32_t)(e->sr * 3.f)) {
            float il = x * e->echo_in * amt, ir = y * e->echo_in * amt, z = 0.f, ox = 0.f, oy = 0.f;
            fd_slot_process(&e->echo, &il, &ir, &z, &z, &ox, &oy, 1);
            x += ox, y += oy;
        }
        /* level, then a limiter (instant attack, ~80 ms release) and a soft ceiling */
        x *= e->mgain, y *= e->mgain;
        float pk = fabsf(x) > fabsf(y) ? fabsf(x) : fabsf(y);
        float want = pk > 0.95f ? 0.95f / pk : 1.f;
        if (want < e->lim) e->lim = want;
        else e->lim += (1.f - e->lim) * 0.0003f;
        x *= e->lim, y *= e->lim;
        x = fabsf(x) < 0.9f ? x : (x > 0 ? 1.f : -1.f) * (0.9f + 0.0999f * gf_tanh((fabsf(x) - 0.9f) * 10.f));
        y = fabsf(y) < 0.9f ? y : (y > 0 ? 1.f : -1.f) * (0.9f + 0.0999f * gf_tanh((fabsf(y) - 0.9f) * 10.f));
        l[i] = gf_flush(x), r[i] = gf_flush(y);
        if (fabsf(x) > e->opeak[0]) e->opeak[0] = fabsf(x);
        if (fabsf(y) > e->opeak[1]) e->opeak[1] = fabsf(y);
        /* transients (the logo): a fast envelope jumping over a slow one */
        float m = 0.5f * (fabsf(x) + fabsf(y));
        e->hit_fast += (m - e->hit_fast) * (m > e->hit_fast ? 0.3f : 0.002f);
        e->hit_slow += (m - e->hit_slow) * 0.0004f;
        if (e->hit_hold) e->hit_hold--;
        else if (e->hit_fast > 0.04f && e->hit_fast > e->hit_slow * 1.8f + 0.02f) {
            e->mhits++;
            e->mhitpeak = e->hit_fast;
            e->hit_hold = (uint32_t)(e->sr * 0.06f);
        }
        e->hit_fast = gf_flush(e->hit_fast), e->hit_slow = gf_flush(e->hit_slow);
    }
}

static void span(fd_t *e, float *l, float *r, uint32_t n)
{
    float ml[FD_CTRL] = {0}, mr[FD_CTRL] = {0};
    for (int t = 0; t < FD_TRACKS; t++) track_span(e, t, ml, mr, n);
    master_span(e, ml, mr, n);
    memcpy(l, ml, n * sizeof(float));
    memcpy(r, mr, n * sizeof(float));
}

static void fd_render(void *st, float *l, float *r, uint32_t frames)
{
    fd_t *e = st;
    while (frames > 0) {
        if (e->ctrl_left == 0) {
            control(e);
            e->ctrl_left = FD_CTRL;
        }
        while (e->nev && (int32_t)(e->evq[0].time - e->clock) <= 0) {
            fd_ev_t ev = e->evq[0];
            memmove(&e->evq[0], &e->evq[1], (size_t)(e->nev - 1) * sizeof ev);
            e->nev--;
            handle(e, &ev);
        }
        uint32_t n = frames < e->ctrl_left ? frames : e->ctrl_left;
        if (e->nev) {
            uint32_t until = e->evq[0].time - e->clock;
            if (until < n) n = until;
        }
        uint32_t due = pending_run(e); /* nudged voices */
        if (due < n) n = due;
        span(e, l, r, n);
        gf_mod_advance(&e->mod, n);
        l += n, r += n, frames -= n;
        e->clock += n;
        e->ctrl_left -= n;
    }
}

static void fd_all_off(void *st, bool hard)
{
    fd_t *e = st;
    for (int t = 0; t < FD_TRACKS; t++) {
        voices_release(e, t, hard ? 0.f : 30.f);
        if (hard)
            for (int l = 0; l < FD_LAYERS; l++) e->tr[t].ly[l].v[0].active = e->tr[t].ly[l].v[1].active = false;
    }
    flush_ext(e);
    if (hard) {
        for (int s = 0; s < FD_FX_SLOTS; s++) {
            if (e->slot[s].owner < 0) continue;
            int o = e->slot[s].owner;
            fd_slot_clear(&e->slot[s]);
            e->slot[s].quiet = (uint32_t)(e->sr * 10.f);
            (void)o;
        }
        fd_slot_clear(&e->echo);
        e->echo.quiet = (uint32_t)(e->sr * 10.f);
        memset(e->ring, 0, sizeof e->ring);
    }
}

static void fd_status(void *st, gf_engine_status_t *s)
{
    fd_t *e = st;
    memset(s, 0, sizeof *s);
    for (int t = 0; t < FD_TRACKS; t++) {
        s->part_peak[t] = e->tr[t].peak;
        e->tr[t].peak = 0.f;
        for (int l = 0; l < FD_LAYERS; l++)
            for (int k = 0; k < 2; k++) s->part_voices[t] += e->tr[t].ly[l].v[k].active;
        s->chains_used += s->part_voices[t];
    }
    s->chains_total = FD_TRACKS * FD_LAYERS * 2;
    s->out_peak[0] = e->opeak[0], s->out_peak[1] = e->opeak[1];
    e->opeak[0] = e->opeak[1] = 0.f;
}

static void fd_audio_in(void *st, const float *const *in, uint32_t frames) { gf_mod_audio_in(&((fd_t *)st)->mod, in, frames); }
static void fd_audio_out(void *st, float *const *out, uint32_t frames) { gf_mod_audio_out(&((fd_t *)st)->mod, out, frames); }

static uint32_t fd_status_ex(void *st, float *o, uint32_t cap)
{
    fd_t *e = st;
    float x[FD_EX_COUNT];
    memset(x, 0, sizeof x);
    for (int t = 0; t < FD_TRACKS; t++) {
        for (int l = 0; l < FD_LAYERS; l++) {
            x[FD_EX_VOICE + t * FD_LAYERS + l] = e->tr[t].ly[l].peak;
            e->tr[t].ly[l].peak = 0.f;
        }
        x[FD_EX_TRACK + t] = e->tr[t].peak > e->tpeak[t] ? e->tr[t].peak : e->tpeak[t];
        e->tpeak[t] = 0.f;
        x[FD_EX_THITS + t] = (float)e->tr[t].hits;
        x[FD_EX_THITPEAK + t] = e->tr[t].hitpeak;
    }
    for (int k = 0; k < FD_EXT; k++) {
        x[FD_EX_TRACK + 16 + k] = e->tpeak[16 + k];
        e->tpeak[16 + k] = 0.f;
        x[FD_EX_THITS + 16 + k] = (float)e->ext_hits[k];
        x[FD_EX_THITPEAK + 16 + k] = e->ext_hitpeak[k];
    }
    x[FD_EX_MASTER] = e->opeak[0];
    x[FD_EX_MASTER + 1] = e->opeak[1];
    x[FD_EX_PLAYING] = e->running ? 1.f : 0.f;
    x[FD_EX_PATTERN] = e->seq.pat;
    x[FD_EX_QUEUED] = e->seq.queued;
    x[FD_EX_HITS] = (float)e->mhits;
    x[FD_EX_HITPEAK] = e->mhitpeak;
    for (int t = 0; t < GF_SEQ_TRACKS && t < 32; t++) x[FD_EX_STEP + t] = e->running ? e->seq.playhead[t] : -1.f;
    x[FD_EX_BEAT] = (float)(e->pos - e->seq.origin);
    x[FD_EX_FILL] = e->running && gf_seq_fill_at(&e->seq, e->pos) ? 1.f : 0.f;
    int used = 0;
    for (int s = 0; s < FD_FX_SLOTS; s++) used += e->slot[s].owner >= 0;
    x[FD_EX_SLOTS] = (float)used;
    x[FD_EX_BPM] = e->bps * 60.f;
    gf_mod_status(&e->mod, x + FD_EX_MOD);
    uint32_t n = cap < FD_EX_COUNT ? cap : FD_EX_COUNT;
    memcpy(o, x, n * sizeof(float));
    return n;
}

static uint32_t fd_midi_out(void *st, gf_engine_midi_t *out, uint32_t max, uint32_t *now)
{
    fd_t *e = st;
    uint32_t n = e->nmout < max ? e->nmout : max;
    memcpy(out, e->mout, n * sizeof *out);
    e->nmout = 0;
    *now = e->clock;
    return n;
}

static void fd_command(void *st, const uint8_t *cmd)
{
    fd_t *e = st;
    gf_seq_apply(&e->data, cmd);
    if (cmd[0] == GF_SEQ_OP_LOCK || e->nudge_locks) scan_nudge_locks(e); /* a lock set, or maybe cleared */
}

static uint32_t fd_command_out(void *st, uint8_t *cmds, uint32_t max)
{
    fd_t *e = st;
    uint32_t n = e->ncout < max ? e->ncout : max;
    memcpy(cmds, e->cout, n * GF_SEQ_CMD);
    memmove(e->cout, e->cout[n], (size_t)(e->ncout - n) * GF_SEQ_CMD);
    e->ncout = (uint16_t)(e->ncout - n);
    return n;
}

gf_seq_data_t *fd_data(void *st) { return &((fd_t *)st)->data; }

void fd_data_load(void *st, const gf_seq_data_t *d)
{
    fd_t *e = st;
    e->data = *d;
    if (e->seq.pat >= GF_SEQ_PATTERNS) e->seq.pat = 0;
    scan_nudge_locks(e);
}

_Static_assert(GF_SEQ_CMD == GF_ENGINE_CMD, "sequencer commands are engine commands");
_Static_assert(FD_EX_COUNT <= 1024, "status_ex fits the shell's array");

const synth_engine_t fd_engine = {
    "formula-drum", sizeof(fd_t), &fd_params, fd_init,     fd_note_on,     fd_note_off,   fd_cc,
    fd_bend,        fd_pressure,  fd_set_param, fd_get_param, fd_render,     fd_all_off,    fd_status,
    fd_clock,       fd_transport, fd_midi_out,  fd_status_ex, fd_command,    fd_command_out,
    fd_audio_in, fd_audio_out,
};
