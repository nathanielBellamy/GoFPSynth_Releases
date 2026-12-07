/*
 * strbuf.h - Building short display strings without the printf family.
 *
 * The FM-1's C library has no snprintf (FM1 Open keeps printf out to save flash), and a
 * full one costs KBs we don't have. Formatting labels and numbers needs only this. Like
 * snprintf it truncates to the buffer and always NUL-terminates.
 */
#ifndef MR_STRBUF_H
#define MR_STRBUF_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *buf;
    size_t cap; /* bytes, terminator included */
    size_t len; /* characters written (stops at cap - 1) */
} strbuf_t;

static inline strbuf_t sb_init(char *buf, size_t cap)
{
    strbuf_t s = {buf, cap, 0};
    if (cap) buf[0] = '\0';
    return s;
}

static inline void sb_char(strbuf_t *s, char c)
{
    if (s->len + 1 >= s->cap) return;
    s->buf[s->len++] = c;
    s->buf[s->len] = '\0';
}

static inline void sb_str(strbuf_t *s, const char *t)
{
    while (t && *t) sb_char(s, *t++);
}

/* A decimal integer; `plus` puts "+" on positive numbers ("+7"). */
static inline void sb_int(strbuf_t *s, long v, bool plus)
{
    char d[24];
    unsigned n = 0;
    unsigned long u = v < 0 ? 0ul - (unsigned long)v : (unsigned long)v;
    if (v < 0) sb_char(s, '-');
    else if (plus && v > 0) sb_char(s, '+');
    do d[n++] = (char)('0' + u % 10u); while ((u /= 10u) != 0);
    while (n) sb_char(s, d[--n]);
}

#endif /* MR_STRBUF_H */
