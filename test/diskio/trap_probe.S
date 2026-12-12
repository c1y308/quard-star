# Selftest only. Seed every integer register except SP and polling scratch t0,
# interrupt in supervisor mode, then report the registers and post-SRET status.
.section .text
.globl selftest_trap_probe
selftest_trap_probe:
    addi sp, sp, -400
    sd x1, 256(sp)
    sd x3, 264(sp)
    sd x4, 272(sp)
    sd x8, 280(sp)
    sd x9, 288(sp)
    sd x18, 296(sp)
    sd x19, 304(sp)
    sd x20, 312(sp)
    sd x21, 320(sp)
    sd x22, 328(sp)
    sd x23, 336(sp)
    sd x24, 344(sp)
    sd x25, 352(sp)
    sd x26, 360(sp)
    sd x27, 368(sp)
    sd a0, 376(sp)
    csrr t0, sstatus
    sd t0, 384(sp)
    li t0, (1 << 18)
    csrs sstatus, t0
    li x1, 1
    li x3, 3
    li x4, 4
    li x5, 5
    li x6, 6
    li x7, 7
    li x8, 8
    li x9, 9
    li x10, 10
    li x11, 11
    li x12, 12
    li x13, 13
    li x14, 14
    li x15, 15
    li x16, 16
    li x17, 17
    li x18, 18
    li x19, 19
    li x20, 20
    li x21, 21
    li x22, 22
    li x23, 23
    li x24, 24
    li x25, 25
    li x26, 26
    li x27, 27
    li x28, 28
    li x29, 29
    li x30, 30
    li x31, 31
    csrsi sstatus, 2
1:
    la t0, selftest_trap_fired
    lw t0, 0(t0)
    beqz t0, 1b
    csrci sstatus, 2
    sd x1, 8(sp)
    sd x3, 24(sp)
    sd x4, 32(sp)
    sd x5, 40(sp)
    sd x6, 48(sp)
    sd x7, 56(sp)
    sd x8, 64(sp)
    sd x9, 72(sp)
    sd x10, 80(sp)
    sd x11, 88(sp)
    sd x12, 96(sp)
    sd x13, 104(sp)
    sd x14, 112(sp)
    sd x15, 120(sp)
    sd x16, 128(sp)
    sd x17, 136(sp)
    sd x18, 144(sp)
    sd x19, 152(sp)
    sd x20, 160(sp)
    sd x21, 168(sp)
    sd x22, 176(sp)
    sd x23, 184(sp)
    sd x24, 192(sp)
    sd x25, 200(sp)
    sd x26, 208(sp)
    sd x27, 216(sp)
    sd x28, 224(sp)
    sd x29, 232(sp)
    sd x30, 240(sp)
    sd x31, 248(sp)
    sd sp, 16(sp)
    csrr t0, sstatus
    sd t0, 0(sp)
    ld a0, 376(sp)
    mv a1, sp
    li t0, 32
2:
    ld t1, 0(a1)
    sd t1, 0(a0)
    addi a0, a0, 8
    addi a1, a1, 8
    addi t0, t0, -1
    bnez t0, 2b
    ld t0, 384(sp)
    csrw sstatus, t0
    ld x1, 256(sp)
    ld x3, 264(sp)
    ld x4, 272(sp)
    ld x8, 280(sp)
    ld x9, 288(sp)
    ld x18, 296(sp)
    ld x19, 304(sp)
    ld x20, 312(sp)
    ld x21, 320(sp)
    ld x22, 328(sp)
    ld x23, 336(sp)
    ld x24, 344(sp)
    ld x25, 352(sp)
    ld x26, 360(sp)
    ld x27, 368(sp)
    addi sp, sp, 400
    ret
