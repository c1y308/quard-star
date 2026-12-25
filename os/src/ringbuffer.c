#include <timeros/os.h>
#include <timeros/ringbuffer.h>

void ring_init(RingBuffer *r, u8 *storage, unsigned capacity)
{
    assert(capacity && storage);
    *r = (RingBuffer){.data=storage, .capacity=capacity};
}

void ring_put(RingBuffer *r, u8 byte)
{
    assert(!ring_full(r));
    r->data[(r->head + r->count) % r->capacity] = byte;
    ++r->count;
}

u8 ring_get(RingBuffer *r)
{
    assert(!ring_empty(r));
    u8 byte = r->data[r->head];
    r->head = (r->head + 1) % r->capacity;
    --r->count;
    return byte;
}
