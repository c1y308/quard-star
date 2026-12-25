#include "quard_star.h"

static void putch(char c)
{
    volatile unsigned char *uart = (volatile unsigned char *)UART2_BASE;
    while (!(uart[5] & 0x20)) {}
    uart[0] = c;
}

void uart_puts(const char *s)
{
    while (*s) {
        if (*s == '\n') putch('\r');
        putch(*s++);
    }
}

_Noreturn void panic(const char *reason)
{
    __asm__ volatile("csrci sstatus, 2" ::: "memory");
    uart_puts("[FreeRTOS] ERROR ");
    uart_puts(reason);
    uart_puts("\n");
    for (;;) __asm__ volatile("wfi");
}

static void hex(unsigned long value)
{
    for (int shift = 60; shift >= 0; shift -= 4)
        putch("0123456789abcdef"[(value >> shift) & 15]);
}

void handle_trap(unsigned long cause, unsigned long pc, unsigned long value)
{
    uart_puts("scause=0x");
    hex(cause);
    uart_puts(" sepc=0x");
    hex(pc);
    uart_puts(" stval=0x");
    hex(value);
    panic("unexpected trap");
}
