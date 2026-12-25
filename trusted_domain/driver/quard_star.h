#pragma once
#define PRIM_HART 7
#define UART2_BASE 0x10002000UL
#ifndef __ASSEMBLER__
void uart_puts(const char *s);
_Noreturn void panic(const char *reason);
#endif
