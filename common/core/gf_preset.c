#include "gf_preset.h"

#include <math.h>
#include <string.h>

#include "settings.h" /* midi-ranger: settings_write / settings_read */

enum { REC_ENGINE = 1, REC_NAME = 2, REC_VALUES = 3, REC_RANGER = 4, REC_EXTRA = 5, REC_DATA = 6 };

typedef struct {
    uint8_t *buf;
    size_t cap, len;
    bool ok;
} wr_t;

static void put(wr_t *w, const void *data, size_t n)
{
    if (!w->ok || w->len + n > w->cap) {
        w->ok = false;
        return;
    }
    memcpy(w->buf + w->len, data, n);
    w->len += n;
}
static void put8(wr_t *w, uint8_t v) { put(w, &v, 1); }
static void put16(wr_t *w, uint16_t v)
{
    uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    put(w, b, 2);
}

/* Starts a record; returns where its length goes. */
static size_t rec_begin(wr_t *w, uint8_t id)
{
    put8(w, id);
    size_t at = w->len;
    put16(w, 0);
    return at;
}
static void rec_end(wr_t *w, size_t at)
{
    if (!w->ok) return;
    size_t n = w->len - at - 2;
    if (n > 0xFFFF) {
        w->ok = false;
        return;
    }
    w->buf[at] = (uint8_t)n;
    w->buf[at + 1] = (uint8_t)(n >> 8);
}

static uint16_t norm16(double n)
{
    long q = lround(n * 65535.0);
    return (uint16_t)(q < 0 ? 0 : q > 65535 ? 65535 : q);
}

size_t gf_preset_write(const gf_preset_io_t *io, const char *name, const app_config_t *ranger, uint8_t *buf,
                       size_t cap)
{
    wr_t w = {buf, cap, 0, true};
    put(&w, "GF", 2);
    put8(&w, GF_PRESET_VERSION);
    size_t at = rec_begin(&w, REC_ENGINE);
    put(&w, io->engine, strlen(io->engine));
    rec_end(&w, at);
    if (name) {
        at = rec_begin(&w, REC_NAME);
        size_t n = strlen(name);
        put(&w, name, n < GF_PRESET_NAME_MAX - 1 ? n : GF_PRESET_NAME_MAX - 1);
        rec_end(&w, at);
    }
    at = rec_begin(&w, REC_VALUES);
    for (uint8_t t = 0; t < GF_PRESET_TABLES; t++) {
        const gf_param_table_t *tab = io->table[t];
        if (!tab) continue;
        for (size_t i = 0; i < tab->count; i++) {
            const gf_param_t *p = &tab->params[i];
            for (uint8_t k = 0; k < gf_param_instances(p); k++) {
                uint16_t id = (uint16_t)(p->id + k);
                uint16_t v = norm16(gf_param_to_norm(p, io->get(io->ctx, t, id)));
                if (v == norm16(gf_param_to_norm(p, gf_param_default(p, k)))) continue;
                put8(&w, t);
                put16(&w, id);
                put16(&w, v);
            }
        }
    }
    rec_end(&w, at);
    if (ranger) {
        static uint8_t blob[SETTINGS_MAX_BYTES]; /* not on the stack: small-stack targets */
        size_t n = settings_write(ranger, blob, sizeof blob);
        if (!n) return 0;
        at = rec_begin(&w, REC_RANGER);
        put(&w, blob, n);
        rec_end(&w, at);
    }
    if (io->extra_write) {
        static uint8_t extra[GF_PRESET_MAX / 2];
        size_t n = io->extra_write(io->ctx, extra, sizeof extra);
        if (!n) return 0;
        at = rec_begin(&w, REC_EXTRA);
        put(&w, extra, n);
        rec_end(&w, at);
    }
    if (io->data_write) {
        at = rec_begin(&w, REC_DATA);
        if (w.ok) {
            size_t avail = w.cap - w.len;
            size_t n = io->data_write(io->ctx, w.buf + w.len, avail);
            if (!n || n > avail) {
                w.ok = false;
            } else {
                w.len += n;
            }
        }
        rec_end(&w, at);
    }
    return w.ok ? w.len : 0;
}

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

bool gf_preset_read(const gf_preset_io_t *io, const uint8_t *buf, size_t len, char *name, app_config_t *ranger,
                    bool *has_ranger)
{
    if (has_ranger) *has_ranger = false;
    if (len < 3 || buf[0] != 'G' || buf[1] != 'F' || buf[2] < 1) return false;
    /* First pass: check the structure and the engine, before anything is set. */
    bool engine_ok = false;
    for (size_t at = 3; at < len;) {
        if (at + 3 > len) return false;
        size_t n = get16(buf + at + 1);
        if (at + 3 + n > len) return false;
        if (buf[at] == REC_ENGINE)
            engine_ok = n == strlen(io->engine) && memcmp(buf + at + 3, io->engine, n) == 0;
        at += 3 + n;
    }
    if (!engine_ok) return false;
    if (name) name[0] = 0;
    for (uint8_t t = 0; t < GF_PRESET_TABLES; t++) {
        const gf_param_table_t *tab = io->table[t];
        if (!tab) continue;
        for (size_t i = 0; i < tab->count; i++) {
            const gf_param_t *p = &tab->params[i];
            for (uint8_t k = 0; k < gf_param_instances(p); k++)
                io->set(io->ctx, t, (uint16_t)(p->id + k), gf_param_default(p, k));
        }
    }
    for (size_t at = 3; at < len;) {
        uint8_t id = buf[at];
        size_t n = get16(buf + at + 1);
        const uint8_t *d = buf + at + 3;
        if (id == REC_NAME && name) {
            size_t k = n < GF_PRESET_NAME_MAX - 1 ? n : GF_PRESET_NAME_MAX - 1;
            memcpy(name, d, k);
            name[k] = 0;
        } else if (id == REC_VALUES) {
            for (size_t k = 0; k + 5 <= n; k += 5) {
                uint8_t t = d[k];
                uint16_t pid = get16(d + k + 1);
                if (t >= GF_PRESET_TABLES || !io->table[t]) continue;
                const gf_param_t *p = gf_param_find(io->table[t], pid, NULL);
                if (!p) continue; /* a setting this build doesn't have */
                io->set(io->ctx, t, pid, gf_param_to_plain(p, get16(d + k + 3) / 65535.0));
            }
        } else if (id == REC_RANGER && ranger) {
            app_config_t next = *ranger;
            if (settings_read(&next, d, n)) {
                *ranger = next;
                if (has_ranger) *has_ranger = true;
            }
        } else if (id == REC_EXTRA && io->extra_read) {
            io->extra_read(io->ctx, d, n);
        } else if (id == REC_DATA && io->data_read) {
            io->data_read(io->ctx, d, n);
        }
        at += 3 + n;
    }
    return true;
}

/* 7 bytes -> 8: a byte of high bits (bit k = byte k's top bit), then the 7 low parts. */
static size_t pack7(const uint8_t *in, size_t n, uint8_t *out)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 7) {
        size_t m = n - i < 7 ? n - i : 7;
        uint8_t hi = 0;
        for (size_t k = 0; k < m; k++) hi |= (uint8_t)((in[i + k] >> 7) << k);
        out[o++] = hi;
        for (size_t k = 0; k < m; k++) out[o++] = in[i + k] & 0x7F;
    }
    return o;
}

static size_t unpack7(const uint8_t *in, size_t n, uint8_t *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 8) {
        uint8_t hi = in[i];
        for (size_t k = 1; k < 8 && i + k < n; k++) {
            if (o >= cap) return o;
            out[o++] = (uint8_t)(in[i + k] | (((hi >> (k - 1)) & 1u) << 7));
        }
    }
    return o;
}

size_t gf_preset_to_sysex(const uint8_t *blob, size_t len, uint8_t *out, size_t cap)
{
    size_t count = (len + GF_PRESET_CHUNK - 1) / GF_PRESET_CHUNK, o = 0;
    if (count == 0 || count > 127) return 0;
    for (size_t c = 0; c < count; c++) {
        size_t n = len - c * GF_PRESET_CHUNK;
        if (n > GF_PRESET_CHUNK) n = GF_PRESET_CHUNK;
        if (o + 8 + (n * 8 + 6) / 7 + 1 > cap) return 0;
        static const uint8_t head[] = {0xF0, 0x7D, 'G', 'F', GF_PRESET_SYSEX_CHUNK};
        memcpy(out + o, head, sizeof head);
        o += sizeof head;
        out[o++] = (uint8_t)c;
        out[o++] = (uint8_t)count;
        o += pack7(blob + c * GF_PRESET_CHUNK, n, out + o);
        out[o++] = 0xF7;
    }
    return o;
}

size_t gf_preset_from_sysex(const uint8_t *msgs, size_t len, uint8_t *blob, size_t cap)
{
    size_t got = 0, expect = 0, total = 0;
    for (size_t i = 0; i < len; i++) {
        if (msgs[i] != 0xF0) continue;
        size_t end = i + 1;
        while (end < len && msgs[end] != 0xF7) end++;
        if (end >= len) break;
        const uint8_t *m = msgs + i;
        size_t n = end - i + 1;
        if (n >= 9 && m[1] == 0x7D && m[2] == 'G' && m[3] == 'F' && m[4] == GF_PRESET_SYSEX_CHUNK) {
            size_t chunk = m[5], count = m[6];
            if (chunk == 0) {
                got = 0;
                total = 0;
                expect = count;
            }
            if (chunk == got && count == expect && chunk * GF_PRESET_CHUNK < cap) {
                size_t k = unpack7(m + 7, n - 8, blob + chunk * GF_PRESET_CHUNK, cap - chunk * GF_PRESET_CHUNK);
                total = chunk * GF_PRESET_CHUNK + k;
                if (++got == expect) return total;
            } else {
                got = expect = 0; /* out of order: start over */
            }
        }
        i = end;
    }
    return 0;
}

void gf_preset_rx_init(gf_preset_rx_t *rx) { memset(rx, 0, sizeof *rx); }

size_t gf_preset_rx_byte(gf_preset_rx_t *rx, uint8_t byte, uint8_t *blob, size_t cap)
{
    static const uint8_t head[] = {0xF0, 0x7D, 'G', 'F', GF_PRESET_SYSEX_CHUNK};
    if (byte == 0xF0) {
        rx->n = 0;
        rx->ours = true;
    }
    if (byte >= 0xF8) return 0; /* realtime bytes may sit inside SysEx */
    if (!rx->ours) return 0;
    if (rx->n < sizeof head && byte != head[rx->n]) {
        rx->ours = false;
        return 0;
    }
    if (rx->n >= sizeof rx->msg) {
        rx->ours = false;
        return 0;
    }
    rx->msg[rx->n++] = byte;
    if (byte != 0xF7) return 0;
    rx->ours = false;
    if (rx->n < 9) return 0;
    size_t chunk = rx->msg[5], count = rx->msg[6];
    if (chunk == 0) {
        rx->got = 0;
        rx->expect = (uint8_t)count;
    }
    if (chunk != rx->got || count != rx->expect || chunk * GF_PRESET_CHUNK >= cap) {
        rx->got = rx->expect = 0;
        return 0;
    }
    size_t k = unpack7(rx->msg + 7, rx->n - 8, blob + chunk * GF_PRESET_CHUNK, cap - chunk * GF_PRESET_CHUNK);
    if (++rx->got == rx->expect) {
        rx->got = rx->expect = 0;
        return chunk * GF_PRESET_CHUNK + k;
    }
    return 0;
}

bool gf_preset_sysex_slot(const uint8_t *msg, size_t len, uint8_t *slot)
{
    if (len != 7 || msg[0] != 0xF0 || msg[1] != 0x7D || msg[2] != 'G' || msg[3] != 'F' ||
        msg[4] != GF_PRESET_SYSEX_SLOT || msg[6] != 0xF7) {
        return false;
    }
    if (msg[5] >= 16u) return false;
    if (slot) *slot = msg[5];
    return true;
}
