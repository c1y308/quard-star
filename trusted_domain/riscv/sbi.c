#include "sbi.h"
#include "quard_star.h"

/* SBI v0.2 TIME and IPI both use function 0. IPI mask base is hart 0. */
static void sbi_call(unsigned long extension, unsigned long arg)
{
    register unsigned long a0 asm("a0") = arg;
    register unsigned long a1 asm("a1") = 0;
    register unsigned long a6 asm("a6") = 0;
    register unsigned long a7 asm("a7") = extension;
    asm volatile("ecall" : "+r"(a0), "+r"(a1) : "r"(a6), "r"(a7) : "memory");
    if (a0) panic("SBI call failed");
}

void sbi_set_timer(unsigned long deadline)
{
    sbi_call(0x54494d45, deadline);
}

void sbi_send_ipi(unsigned long hart_mask)
{
    sbi_call(0x735049, hart_mask);
}
