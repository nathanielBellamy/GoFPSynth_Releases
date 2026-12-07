#include "transport.h"

static uint32_t clamp_tempo(uint32_t us_per_quarter)
{
    if (us_per_quarter < TRANSPORT_US_PER_QUARTER_MIN) return TRANSPORT_US_PER_QUARTER_MIN;
    if (us_per_quarter > TRANSPORT_US_PER_QUARTER_MAX) return TRANSPORT_US_PER_QUARTER_MAX;
    return us_per_quarter;
}

/* Total elapsed since the anchor, in 1/us_per_quarter ticks. */
static uint64_t elapsed_units(const transport_t *t, uint32_t now_us)
{
    uint32_t elapsed = now_us - t->anchor_us; /* wrap-safe */
    return (uint64_t)elapsed * TRANSPORT_PPQ + t->frac;
}

void transport_init(transport_t *t, uint32_t now_us)
{
    t->us_per_quarter = TRANSPORT_DEFAULT_US_PER_QUARTER;
    t->playing = false;
    t->anchor_us = now_us;
    t->anchor_ticks = 0;
    t->frac = 0;
}

uint32_t transport_ticks(const transport_t *t, uint32_t now_us)
{
    return t->anchor_ticks + (uint32_t)(elapsed_units(t, now_us) / t->us_per_quarter);
}

uint32_t transport_duration_us(const transport_t *t, uint32_t ticks)
{
    return (uint32_t)(((uint64_t)ticks * t->us_per_quarter + TRANSPORT_PPQ / 2) / TRANSPORT_PPQ);
}

void transport_tick(transport_t *t, uint32_t now_us)
{
    uint64_t units = elapsed_units(t, now_us);
    t->anchor_ticks += (uint32_t)(units / t->us_per_quarter);
    t->frac = (uint32_t)(units % t->us_per_quarter);
    t->anchor_us = now_us;
}

void transport_set_tempo(transport_t *t, uint32_t now_us, uint32_t us_per_quarter)
{
    us_per_quarter = clamp_tempo(us_per_quarter);
    if (us_per_quarter == t->us_per_quarter) {
        return;
    }
    transport_tick(t, now_us);
    /* Keep the fractional tick: same fraction of a tick at the new tempo. */
    t->frac = (uint32_t)((uint64_t)t->frac * us_per_quarter / t->us_per_quarter);
    t->us_per_quarter = us_per_quarter;
}

void transport_locate(transport_t *t, uint32_t now_us, uint32_t ticks, uint16_t frac16, bool playing)
{
    t->anchor_us = now_us;
    t->anchor_ticks = ticks;
    t->frac = (uint32_t)(((uint64_t)frac16 * t->us_per_quarter) >> 16); /* in 1/us_per_quarter ticks */
    t->playing = playing;
}

void transport_set_playing(transport_t *t, bool playing)
{
    t->playing = playing;
}

uint32_t transport_time_of(const transport_t *t, uint32_t ticks)
{
    /* Ticks from the anchor to the target, signed (wrap-safe) */
    int32_t dticks = (int32_t)(ticks - t->anchor_ticks);
    int64_t units = (int64_t)dticks * t->us_per_quarter - t->frac; /* in 1/PPQ µs */
    int64_t dus;
    if (units >= 0) {
        dus = (units + (int64_t)TRANSPORT_PPQ - 1) / (int64_t)TRANSPORT_PPQ; /* round up: reached at */
    } else {
        dus = -((-units) / (int64_t)TRANSPORT_PPQ);
    }
    return t->anchor_us + (uint32_t)dus;
}
