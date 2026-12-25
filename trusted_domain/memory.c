#include <string.h>

/* Freestanding lp64 firmware, independent of the host toolchain's libc ABI. */
void *memset(void *dst, int value, size_t size)
{
    unsigned char *p = dst;
    while (size--) *p++ = value;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t size)
{
    unsigned char *p = dst;
    const unsigned char *q = src;
    while (size--) *p++ = *q++;
    return dst;
}
