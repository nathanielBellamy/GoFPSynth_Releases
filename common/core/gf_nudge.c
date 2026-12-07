#include "gf_nudge.h"

#include <string.h>

#include "gf_midi.h"

void gf_nudge_init(gf_nudge_t *q) { memset(q, 0, sizeof *q); }

void gf_nudge_set(gf_nudge_t *q, uint8_t part, uint32_t samples)
{
    if (part < GF_PARTS) q->delay[part] = samples;
}

static void replay(gf_nudge_t *q, const synth_engine_t *eng, void *st, const gf_nudge_ev_t *e)
{
    q->replaying = true;
    gf_midi_to_part(eng, st, e->part, e->status, e->d1, e->d2);
    q->replaying = false;
}

static void remove_at(gf_nudge_t *q, uint16_t i)
{
    q->n--;
    memmove(&q->q[i], &q->q[i + 1], (size_t)(q->n - i) * sizeof q->q[0]);
}

static void update_busy(gf_nudge_t *q)
{
    q->busy = 0;
    for (uint16_t i = 0; i < q->n; i++) q->busy |= (uint16_t)(1u << q->q[i].part);
}

bool gf_nudge_defer(gf_nudge_t *q, const synth_engine_t *eng, void *st, uint8_t part, uint8_t status, uint8_t d1,
                    uint8_t d2)
{
    if (q->replaying || part >= GF_PARTS) return false;
    if (q->delay[part] == 0 && !((q->busy >> part) & 1u)) return false;
    if (q->n == GF_NUDGE_Q) { /* full: the oldest goes now (still before anything after it) */
        gf_nudge_ev_t old = q->q[0];
        remove_at(q, 0);
        update_busy(q);
        replay(q, eng, st, &old);
    }
    q->q[q->n++] = (gf_nudge_ev_t){q->now + q->delay[part], part, (uint8_t)(status & 0xF0), d1, d2};
    q->busy |= (uint16_t)(1u << part);
    return true;
}

void gf_nudge_clear(gf_nudge_t *q)
{
    q->n = 0;
    q->busy = 0;
}

void gf_nudge_drop(gf_nudge_t *q, uint8_t part)
{
    uint16_t w = 0;
    for (uint16_t i = 0; i < q->n; i++)
        if (q->q[i].part != part) q->q[w++] = q->q[i];
    q->n = w;
    update_busy(q);
}

uint32_t gf_nudge_run(gf_nudge_t *q, const synth_engine_t *eng, void *st, uint32_t frames)
{
    if (!q->n) return frames;
    /* in arrival order; a part's messages wait behind its first one not due yet (its nudge
     * may have shrunk since: they keep their order) */
    uint16_t blocked = 0;
    uint32_t next = frames;
    for (uint16_t i = 0; i < q->n;) {
        gf_nudge_ev_t *e = &q->q[i];
        int32_t left = (int32_t)(e->due - q->now);
        if (!((blocked >> e->part) & 1u) && left <= 0) {
            gf_nudge_ev_t ev = *e;
            remove_at(q, i);
            replay(q, eng, st, &ev); /* (replaying: nothing joins the queue meanwhile) */
            continue;
        }
        blocked |= (uint16_t)(1u << e->part);
        if (left > 0 && (uint32_t)left < next) next = (uint32_t)left;
        i++;
    }
    update_busy(q);
    return next ? next : 1;
}
