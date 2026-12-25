#include "quard_star.h"
.section .init,"ax"
.globl _start
_start:
    li t0, PRIM_HART
    bne a0, t0, .Lpark
    csrci sstatus, 2
    csrw sie, zero
    csrci sip, 2
    li t0, 0x6000
    csrc sstatus, t0
    .option push
    .option norelax
    la gp, __global_pointer$
    .option pop
    la sp, _stack_top
    csrw sscratch, sp
    la t0, _data_lma
    la t1, _data
    la t2, _edata
1:
    bgeu t1, t2, 2f
    ld t3, (t0)
    sd t3, (t1)
    addi t0, t0, 8
    addi t1, t1, 8
    j 1b
2:
    la t1, _bss
    la t2, _ebss
3:
    bgeu t1, t2, 4f
    sd zero, (t1)
    addi t1, t1, 8
    j 3b
4:
    call main
.Lpark:
    wfi
    j .Lpark
