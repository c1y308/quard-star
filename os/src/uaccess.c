#include <timeros/os.h>

static int user_page(u64 va, int write, unsigned char **physical)
{
    if (va >= TRAMPOLINE)
        return -1;
    PageTableEntry *pte = find_pte(&proc_current()->pagetable,
                                   floor_virt(virt_addr_from_size_t(va)));
    u64 required = PTE_V | PTE_U | (write ? PTE_W : PTE_R);
    if (!pte || (pte->bits & required) != required) return -1;
    *physical = (unsigned char *)(PTE2PA(pte->bits) + (va & (PAGE_SIZE - 1)));
    return 0;
}

int access_ok(u64 va, size_t len, int write)
{
    if (va >= TRAMPOLINE || len > TRAMPOLINE - va)
        return -1;
    for (u64 page = va & ~(PAGE_SIZE - 1); page < va + len; page += PAGE_SIZE) {
        unsigned char *physical;
        if (user_page(page, write, &physical) < 0) return -1;
    }
    return 0;
}

int copy_to_user(u64 dst, const void *src, size_t len)
{
    size_t done = 0;
    while (done < len) {
        unsigned char *physical;
        if (user_page(dst + done, 1, &physical) < 0) return -1;
        size_t n = PAGE_SIZE - ((dst + done) & (PAGE_SIZE - 1));
        if (n > len - done) n = len - done;
        memcpy(physical, (const unsigned char *)src + done, n);
        done += n;
    }
    return 0;
}

int copy_from_user(void *dst, u64 src, size_t len)
{
    size_t done = 0;
    while (done < len) {
        unsigned char *physical;
        if (user_page(src + done, 0, &physical) < 0) return -1;
        size_t n = PAGE_SIZE - ((src + done) & (PAGE_SIZE - 1));
        if (n > len - done) n = len - done;
        memcpy((unsigned char *)dst + done, physical, n);
        done += n;
    }
    return 0;
}

int copy_string_from_user(char *dst, u64 src, size_t limit)
{
    for (size_t i = 0; i < limit; ++i) {
        if (copy_from_user(dst + i, src + i, 1) < 0) return -1;
        if (!dst[i]) return i ? 0 : -1;
    }
    return -1;
}
