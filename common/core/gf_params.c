#include "gf_params.h"

#include <math.h>
#include <string.h>

#include "strbuf.h" /* midi-ranger's: display strings without printf (FM-1) */

const gf_param_t *gf_param_find(const gf_param_table_t *t, uint16_t id, uint8_t *inst)
{
    /* Binary search: the table is in ID order and rows don't overlap. */
    size_t lo = 0, hi = t->count;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        const gf_param_t *p = &t->params[mid];
        if (id < p->id) {
            hi = mid;
        } else if (id >= p->id + gf_param_instances(p)) {
            lo = mid + 1;
        } else {
            if (inst) *inst = (uint8_t)(id - p->id);
            return p;
        }
    }
    return NULL;
}

const gf_param_t *gf_param_by_key(const gf_param_table_t *t, const char *key)
{
    for (size_t i = 0; i < t->count; i++) {
        if (strcmp(t->params[i].key, key) == 0) return &t->params[i];
    }
    return NULL;
}

uint8_t gf_param_instances(const gf_param_t *p) { return p->scope == GF_SCOPE_PART ? GF_PARTS : 1; }

uint16_t gf_param_edit_id(const gf_param_t *p, uint8_t part)
{
    return (uint16_t)(p->id + (p->scope == GF_SCOPE_PART && part < GF_PARTS ? part : 0));
}

uint32_t gf_param_steps(const gf_param_t *p)
{
    switch (p->kind) {
    case GF_KIND_LIST: return p->count > 1 ? (uint32_t)p->count - 1u : 1u;
    case GF_KIND_INT: return (uint32_t)lroundf(p->max - p->min);
    case GF_KIND_TOGGLE: return 1;
    default: return 0;
    }
}

/* GF_CURVE_FADER. Square-law gain below unity, linear dB above it. The square law reaches `lo`
 * (the "-inf" end) at `knee` (~2.4 % of the travel for -60 dB); below that it's off. */
static double fader_knee(double lo) { return GF_FADER_UNITY * pow(10.0, lo / 40.0); }

static double fader_to_db(double n, double lo, double hi)
{
    if (n >= GF_FADER_UNITY) return hi * (n - GF_FADER_UNITY) / (1.0 - GF_FADER_UNITY);
    double knee = fader_knee(lo);
    if (n > knee) return 40.0 * log10(n / GF_FADER_UNITY);
    return lo; /* the bottom of the travel: off */
}

static double fader_to_norm(double db, double lo, double hi)
{
    if (db >= 0) return GF_FADER_UNITY + (1.0 - GF_FADER_UNITY) * db / hi;
    if (db <= lo) return 0;
    return GF_FADER_UNITY * pow(10.0, db / 40.0);
}

float gf_param_to_plain(const gf_param_t *p, double norm)
{
    if (norm < 0) norm = 0;
    if (norm > 1) norm = 1;
    uint32_t steps = gf_param_steps(p);
    if (steps) return p->min + (float)lround(norm * steps);
    double lo = p->min, hi = p->max, v;
    switch (p->curve) {
    case GF_CURVE_EXP: v = lo * pow(hi / lo, norm); break;
    case GF_CURVE_SQR: v = lo + norm * norm * (hi - lo); break;
    case GF_CURVE_CUBE: v = lo + norm * norm * norm * (hi - lo); break;
    case GF_CURVE_FADER: v = fader_to_db(norm, lo, hi); break;
    default: v = lo + norm * (hi - lo); break;
    }
    return (float)v;
}

double gf_param_to_norm(const gf_param_t *p, float plain)
{
    plain = gf_param_clamp(p, plain);
    uint32_t steps = gf_param_steps(p);
    if (steps) return (plain - p->min) / (double)steps;
    double lo = p->min, hi = p->max, x = plain;
    if (hi <= lo) return 0;
    switch (p->curve) {
    case GF_CURVE_EXP: return log(x / lo) / log(hi / lo);
    case GF_CURVE_SQR: return sqrt((x - lo) / (hi - lo));
    case GF_CURVE_CUBE: return cbrt((x - lo) / (hi - lo));
    case GF_CURVE_FADER: return fader_to_norm(x, lo, hi);
    default: return (x - lo) / (hi - lo);
    }
}

float gf_param_clamp(const gf_param_t *p, float v)
{
    if (!(v == v)) v = p->def; /* NaN */
    if (v < p->min) v = p->min;
    if (v > p->max) v = p->max;
    if (gf_param_steps(p)) v = p->min + (float)lroundf(v - p->min);
    return v;
}

uint8_t gf_gm_drum_note(uint8_t inst)
{
    static const uint8_t k[GF_PARTS] = {36, 38, 42, 46, 39, 41, 45, 48, 49, 51, 37, 56, 54, 63, 64, 70};
    return k[inst % GF_PARTS];
}

float gf_param_default(const gf_param_t *p, uint8_t inst)
{
    if (p->flags & GF_PF_DEF_GM) return gf_param_clamp(p, gf_gm_drum_note(inst));
    if (p->flags & GF_PF_DEF_INST) return gf_param_clamp(p, p->min + inst);
    if (p->flags & GF_PF_DEF_LAYER) return inst < GF_DEFAULT_PARTS ? p->max : p->min;
    return p->def;
}

/* A number with `dec` decimals (rounded), no printf. */
static void sb_fixed(strbuf_t *s, double v, int dec)
{
    double scale = 1;
    for (int i = 0; i < dec; i++) scale *= 10;
    long long q = llround(v * scale);
    if (q < 0) {
        sb_char(s, '-');
        q = -q;
    }
    long long whole = q / (long long)scale, frac = q % (long long)scale;
    sb_int(s, (long)whole, false);
    if (dec > 0) {
        sb_char(s, '.');
        char d[8];
        for (int i = dec - 1; i >= 0; i--) {
            d[i] = (char)('0' + frac % 10);
            frac /= 10;
        }
        for (int i = 0; i < dec; i++) sb_char(s, d[i]);
    }
}

/* About 3 significant digits: 1.23, 12.3, 123. */
static void sb_sig3(strbuf_t *s, double v)
{
    double a = fabs(v);
    int dec = a < 9.995 ? 2 : a < 99.95 ? 1 : 0;
    sb_fixed(s, v, dec);
}

size_t gf_param_format(const gf_param_t *p, float plain, char *buf, size_t cap)
{
    strbuf_t s = sb_init(buf, cap);
    float v = gf_param_clamp(p, plain);
    switch (p->kind) {
    case GF_KIND_TOGGLE: sb_str(&s, v >= 0.5f ? "On" : "Off"); return s.len;
    case GF_KIND_LIST: {
        int i = (int)lroundf(v);
        sb_str(&s, (p->labels && i >= 0 && i < p->count) ? p->labels[i] : "?");
        return s.len;
    }
    default: break;
    }
    switch (p->unit) {
    case GF_UNIT_PCT: sb_fixed(&s, v * 100.0, 0); sb_str(&s, " %"); break;
    case GF_UNIT_BIPCT:
        if (v > 0.0049f) sb_char(&s, '+');
        sb_fixed(&s, v * 100.0, 0);
        sb_str(&s, " %");
        break;
    case GF_UNIT_HZ:
        if (v >= 1000) {
            sb_sig3(&s, v / 1000.0);
            sb_str(&s, " kHz");
        } else {
            sb_sig3(&s, v);
            sb_str(&s, " Hz");
        }
        break;
    case GF_UNIT_SEC:
        if (v < 0.9995f) {
            sb_sig3(&s, v * 1000.0);
            sb_str(&s, " ms");
        } else {
            sb_sig3(&s, v);
            sb_str(&s, " s");
        }
        break;
    case GF_UNIT_DB:
        if (v <= p->min + 1e-4f) {
            sb_str(&s, "-inf");
        } else {
            if (v > 0.05f) sb_char(&s, '+');
            sb_fixed(&s, v, 1);
            sb_str(&s, " dB");
        }
        break;
    case GF_UNIT_PAN: {
        long q = lroundf(v * 100.0f);
        if (q == 0) sb_char(&s, 'C');
        else {
            sb_str(&s, q < 0 ? "L " : "R ");
            sb_int(&s, q < 0 ? -q : q, false);
        }
        break;
    }
    case GF_UNIT_ST:
    case GF_UNIT_CENTS:
    case GF_UNIT_OCT:
        if (p->kind == GF_KIND_INT) sb_int(&s, lroundf(v), true);
        else {
            if (v > 0.005f) sb_char(&s, '+');
            sb_fixed(&s, v, p->unit == GF_UNIT_CENTS ? 0 : 2);
        }
        sb_str(&s, p->unit == GF_UNIT_ST ? " st" : p->unit == GF_UNIT_CENTS ? " ct" : " oct");
        break;
    default:
        if (p->kind == GF_KIND_INT) sb_int(&s, lroundf(v), false);
        else sb_sig3(&s, v);
        break;
    }
    return s.len;
}

size_t gf_param_title(const gf_param_t *p, uint8_t inst, char *buf, size_t cap)
{
    strbuf_t s = sb_init(buf, cap);
    if (p->scope == GF_SCOPE_PART) {
        sb_str(&s, "Part ");
        sb_int(&s, inst + 1, false);
        sb_char(&s, ' ');
    }
    sb_str(&s, p->name);
    return s.len;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; }

static bool same_text(const char *a, const char *b)
{
    while (*a && *b && lower(*a) == lower(*b)) a++, b++;
    return *a == 0 && *b == 0;
}

bool gf_param_parse(const gf_param_t *p, const char *text, float *plain)
{
    while (*text == ' ') text++;
    if (p->kind == GF_KIND_LIST) {
        for (int i = 0; i < p->count; i++) {
            if (p->labels && same_text(p->labels[i], text)) {
                *plain = (float)i;
                return true;
            }
        }
        return false;
    }
    if (p->kind == GF_KIND_TOGGLE) {
        if (same_text(text, "on") || same_text(text, "1")) *plain = 1;
        else if (same_text(text, "off") || same_text(text, "0")) *plain = 0;
        else return false;
        return true;
    }
    if (p->unit == GF_UNIT_DB && (same_text(text, "-inf") || same_text(text, "inf"))) {
        *plain = p->min;
        return true;
    }
    if (p->unit == GF_UNIT_PAN) {
        if (same_text(text, "c")) {
            *plain = 0;
            return true;
        }
        if (lower(*text) == 'l' || lower(*text) == 'r') {
            float sign = lower(*text) == 'l' ? -1.f : 1.f;
            text++;
            double n = 0;
            while (*text == ' ') text++;
            if (*text < '0' || *text > '9') return false;
            while (*text >= '0' && *text <= '9') n = n * 10 + (*text++ - '0');
            *plain = gf_param_clamp(p, sign * (float)n / 100.f);
            return true;
        }
    }
    /* A number, then an optional k / m (kilo, milli) and unit. */
    const char *c = text;
    double sign = 1, v = 0, frac = 0.1;
    if (*c == '+' || *c == '-') sign = *c++ == '-' ? -1 : 1;
    if (!((*c >= '0' && *c <= '9') || *c == '.')) return false;
    while (*c >= '0' && *c <= '9') v = v * 10 + (*c++ - '0');
    if (*c == '.') {
        c++;
        while (*c >= '0' && *c <= '9') {
            v += (*c++ - '0') * frac;
            frac /= 10;
        }
    }
    v *= sign;
    while (*c == ' ') c++;
    if (lower(*c) == 'k') v *= 1000;
    else if (lower(*c) == 'm' && lower(c[1]) == 's') v /= 1000;
    if (p->unit == GF_UNIT_PCT || p->unit == GF_UNIT_BIPCT) v /= 100;
    else if (p->unit == GF_UNIT_PAN) v /= 100;
    *plain = gf_param_clamp(p, (float)v);
    return true;
}

bool gf_param_table_valid(const gf_param_table_t *t, char *why, size_t cap)
{
    strbuf_t s = sb_init(why, cap);
    uint32_t next = 0;
    for (size_t i = 0; i < t->count; i++) {
        const gf_param_t *p = &t->params[i];
        if (p->id < next) {
            sb_str(&s, "ID overlap at ");
            sb_str(&s, p->key);
            return false;
        }
        next = (uint32_t)p->id + gf_param_instances(p);
        for (size_t j = 0; j < i; j++) {
            if (strcmp(t->params[j].key, p->key) == 0) {
                sb_str(&s, "duplicate key ");
                sb_str(&s, p->key);
                return false;
            }
        }
        if (!p->short_name || strlen(p->short_name) > 8) {
            sb_str(&s, "short name over 8 chars: ");
            sb_str(&s, p->key);
            return false;
        }
        bool list = p->kind == GF_KIND_LIST;
        if (list && (!p->labels || p->count < 2 || p->max != (float)(p->count - 1) || p->min != 0)) {
            sb_str(&s, "bad list ");
            sb_str(&s, p->key);
            return false;
        }
        if (p->max < p->min || p->def < p->min || p->def > p->max ||
            (p->curve == GF_CURVE_EXP && p->min <= 0) ||
            (p->curve == GF_CURVE_FADER && !(p->min < 0 && p->max > 0))) {
            sb_str(&s, "bad range ");
            sb_str(&s, p->key);
            return false;
        }
    }
    if (next != t->id_end) {
        sb_str(&s, "id_end mismatch");
        return false;
    }
    return true;
}
