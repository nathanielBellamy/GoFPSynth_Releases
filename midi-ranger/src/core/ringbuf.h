/*
 * ringbuf.h - Lock-free single-producer / single-consumer byte ring buffer.
 *
 * Safe between one ISR and the main loop: the 8-bit indices are loaded and
 * stored atomically on every target. Capacity must be a power of two <= 128.
 */
#ifndef MR_RINGBUF_H
#define MR_RINGBUF_H

#include <stdbool.h>
#include <stdint.h>

#define RINGBUF_DECLARE(name, size)                                         \
    _Static_assert(((size) & ((size) - 1)) == 0 && (size) <= 128,           \
                   "ring buffer size must be a power of two <= 128");       \
    static volatile uint8_t name##_storage[(size)];                         \
    static ringbuf_t name = {name##_storage, (uint8_t)((size) - 1), 0, 0}

typedef struct {
    volatile uint8_t *buf;
    uint8_t mask;          /* size - 1 */
    volatile uint8_t head; /* written by producer only */
    volatile uint8_t tail; /* written by consumer only */
} ringbuf_t;

static inline uint8_t ringbuf_count(const ringbuf_t *rb)
{
    return (uint8_t)(rb->head - rb->tail);
}

static inline uint8_t ringbuf_free(const ringbuf_t *rb)
{
    return (uint8_t)(rb->mask + 1u - ringbuf_count(rb));
}

static inline bool ringbuf_empty(const ringbuf_t *rb) { return rb->head == rb->tail; }

/* Producer side. Returns false if full. */
static inline bool ringbuf_put(ringbuf_t *rb, uint8_t b)
{
    uint8_t h = rb->head;
    if ((uint8_t)(h - rb->tail) > rb->mask) {
        return false;
    }
    rb->buf[h & rb->mask] = b;
    rb->head = (uint8_t)(h + 1u); /* publish after the data write (both volatile) */
    return true;
}

/* Consumer side. Returns false if empty. */
static inline bool ringbuf_get(ringbuf_t *rb, uint8_t *b)
{
    uint8_t t = rb->tail;
    if (t == rb->head) {
        return false;
    }
    *b = rb->buf[t & rb->mask];
    rb->tail = (uint8_t)(t + 1u);
    return true;
}

#endif /* MR_RINGBUF_H */
