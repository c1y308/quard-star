# 用户页表和内核页表在同一虚拟地址映射这段跳板代码，切换 satp 后仍能连续取指。
# 下方偏移对应 context.h 中的 TrapContext，每个槽位占 8 字节。
.section .text.trampoline
.globl __alltraps
.align 3

# 用户态发生异常或中断后，硬件已进入 S 模式，仍使用用户页表和用户栈。
__alltraps:
    # 交换后 sp 指向当前线程的 TrapContext，sscratch 暂存用户 sp。
    csrrw sp, sscratch, sp

    # 按寄存器编号保存 x1 和 x3～x31（包括 tp）。x0 恒为零，x2 稍后从 sscratch 取回。
    sd x1, 1*8(sp)
    sd x3, 3*8(sp)
    sd x4, 4*8(sp)
    sd x5, 5*8(sp)
    sd x6, 6*8(sp)
    sd x7, 7*8(sp)
    sd x8, 8*8(sp)
    sd x9, 9*8(sp)
    sd x10,10*8(sp)
    sd x11, 11*8(sp)
    sd x12, 12*8(sp)
    sd x13, 13*8(sp)
    sd x14, 14*8(sp)
    sd x15, 15*8(sp)
    sd x16, 16*8(sp)
    sd x17, 17*8(sp)
    sd x18, 18*8(sp)
    sd x19, 19*8(sp)
    sd x20, 20*8(sp)
    sd x21, 21*8(sp)
    sd x22, 22*8(sp)
    sd x23, 23*8(sp)
    sd x24, 24*8(sp)
    sd x25, 25*8(sp)
    sd x26, 26*8(sp)
    sd x27, 27*8(sp)
    sd x28, 28*8(sp)
    sd x29, 29*8(sp)
    sd x30, 30*8(sp)
    sd x31, 31*8(sp)

    # t0～t2 的用户值已经保存，可以用它们保存 sstatus 和 sepc
    csrr t0, sstatus
    csrr t1, sepc
    sd t0, 32*8(sp)
    sd t1, 33*8(sp)

    # 将 原x2（sp） 写入 TrapContext 的 x2 槽位。
    csrr t2, sscratch
    sd t2, 2*8(sp)

    # 从 TrapContext 依次取出 kernel_satp、trap_handler
    ld t0, 34*8(sp)
    ld t1, 36*8(sp)

    # 最后采用内核栈 sp
    ld sp, 35*8(sp)

    # 切换到内核页表，刷新地址翻译缓存
    csrw satp, t0
    sfence.vma
    
    # 跳转到 trap_handler()
    jr t1


.globl __restore
.align 3
# 首次运行和陷阱返回都由 trap_return() 跳到这里。
# a0 是当前线程的 TrapContext 在用户页表中的虚拟地址，a1 是用户页表的 satp 值。
__restore:
    # 切换到用户页表，CPU 仍处于 S 模式。
    csrw satp, a1
    sfence.vma

    # sscratch 为下次进入 __alltraps 保留上下文地址，sp 用作本次恢复的基址。
    csrw sscratch, a0
    mv sp, a0

    # 恢复 sstatus 和 sepc，供 sret 确定返回的特权级和指令地址。
    ld t0, 32*8(sp)
    ld t1, 33*8(sp)
    csrw sstatus, t0
    csrw sepc, t1

    # 恢复 x1 和 x3～x31，保留 sp 以便继续读取 TrapContext。
    ld x1, 1*8(sp)
    ld x3, 3*8(sp)
    ld x4, 4*8(sp)
    ld x5, 5*8(sp)
    ld x6, 6*8(sp)
    ld x7, 7*8(sp)
    ld x8, 8*8(sp)
    ld x9, 9*8(sp)
    ld x10,10*8(sp)
    ld x11, 11*8(sp)
    ld x12, 12*8(sp)
    ld x13, 13*8(sp)
    ld x14, 14*8(sp)
    ld x15, 15*8(sp)
    ld x16, 16*8(sp)
    ld x17, 17*8(sp)
    ld x18, 18*8(sp)
    ld x19, 19*8(sp)
    ld x20, 20*8(sp)
    ld x21, 21*8(sp)
    ld x22, 22*8(sp)
    ld x23, 23*8(sp)
    ld x24, 24*8(sp)
    ld x25, 25*8(sp)
    ld x26, 26*8(sp)
    ld x27, 27*8(sp)
    ld x28, 28*8(sp)
    ld x29, 29*8(sp)
    ld x30, 30*8(sp)
    ld x31, 31*8(sp)

    # 最后恢复用户栈指针，sscratch 仍指向 TrapContext。
    ld sp, 2*8(sp)

    # 返回 U 模式，从 sepc 指向的用户指令开始执行。
    sret
