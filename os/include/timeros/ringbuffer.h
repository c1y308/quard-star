#ifndef TIMEROS_RINGBUFFER_H
#define TIMEROS_RINGBUFFER_H
#include <timeros/types.h>

/* Serialized by the owning UART's interrupt exclusion. */
typedef struct {
    u8 *data;
    unsigned head, count, capacity;
} RingBuffer;
void ring_init(RingBuffer *, u8 *storage, unsigned capacity);
static inline unsigned ring_count(const RingBuffer *r) { return r->count; }
static inline unsigned ring_space(const RingBuffer *r) { return r->capacity - r->count; }
static inline bool ring_empty(const RingBuffer *r) { return !ring_count(r); }
static inline bool ring_full(const RingBuffer *r) { return !ring_space(r); }
void ring_put(RingBuffer *, u8);
u8 ring_get(RingBuffer *);
#endif
