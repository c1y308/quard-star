
    .section .text.entry   # 将后续代码放入 .text.entry 段。
    .globl _start

_start:
    la sp, boot_stack_top   # 将栈指针 sp 设置为 boot_stack_top 的地址。
    call os_main


    .section .bss.stack
    .balign 16
    .globl boot_stack_lower_bound
boot_stack_lower_bound:     # 栈底
    .space 4096 * 16
    .globl boot_stack_top
boot_stack_top:             # 栈顶