#include <timeros/os.h>

static unsigned hard_interrupt_depth;

int in_hard_interrupt(void)
{
    return hard_interrupt_depth != 0;
}

static void dispatch_interrupt(reg_t cause)
{
    assert(!intr_get());
    ++hard_interrupt_depth;
    switch (cause) {
    case 5:
        set_next_trigger();
        poll_tick();
        break;
    case 9:
        irq_handler();
        break;
    default:
        panic("unexpected interrupt");
    }
    irq_assert_hardirq_clean();
    --hard_interrupt_depth;
}

void trap_from_kernel(void)
{
    reg_t scause = r_scause();
    if (scause & (1UL << 63)) {
        dispatch_interrupt(scause & 0xfff);
        return;
    }
    printk("unexpected kernel trap scause:%lx sepc:%lx stval:%lx\n",
           scause, r_sepc(), r_stval());
    panic("unexpected kernel trap");
}

void set_kernel_trap_entry()
{
	w_stvec((reg_t)kernel_trap_entry);
}

void set_user_trap_entry()
{
	w_stvec((reg_t)TRAMPOLINE);  
}

// 处理来自用户态的中断和同步异常
void trap_handler()
{
    // 内核执行期间若再次发生陷阱，硬件通过 stvec 进入 kernel_trap_entry。
    set_kernel_trap_entry();

    TrapContext* cx = (TrapContext*)current_trap_cx();

    // RV64 的 scause 最高位区分中断和同步异常，这里取低 12 位用于分发。
    reg_t scause = r_scause();
    reg_t cause_code = scause & 0xfff;

    // 最高位为 1 表示中断
    if (scause & 0x8000000000000000ULL) {
        switch (cause_code) {
        case 5:  // S 模式时钟中断
            dispatch_interrupt(cause_code);
            // dispatch_interrupt 返回后已退出硬中断处理，此时才能轮转同优先级线程。
            sched_yield();
            break;
        case 9:  // S 模式外部中断
            dispatch_interrupt(cause_code);
            // 若设备处理程序唤醒了更高优先级的线程，允许其抢占，当前线程保留队列位置。
            sched_preempt_if_needed();
            break;
        default:
            printk("undefined interrupt scause:%lx\n", scause);
            panic("unexpected user interrupt");
        }
    }
    // 为同步异常
    else {
        switch (cause_code) {
        case 8: {  // 用户态执行 ecall

            cx->sepc += 4;  // // sepc 指向 ecall 本身，跳过这条 4 字节指令

            // a7 保存系统调用号，a0～a2 保存参数。sys_yield 等调用可能在内核中切出当前线程。
            uint64_t result = __SYSCALL(cx->a7, cx->a0, cx->a1, cx->a2);
            sched_preempt_if_needed();

            // 若发生切换，只有发起调用的线程恢复运行后才会继续到这里。
            // 将结果写入该线程的 TrapContext，__restore 会把它加载到用户寄存器 a0。
            cx = (TrapContext*)current_trap_cx();
            cx->a0 = result;
            break;
        }
        default:
            printk("undefined exception scause:%lx sepc:%lx stval:%lx\n",
                   scause, cx->sepc, r_stval());
            panic("unexpected user exception");
        }
    }
    // 经跳板页 __restore 恢复用户页表和寄存器，最后由 sret 返回用户态。
    trap_return();
}

void trap_return()  
{  
    assert(!intr_get());
    irq_assert_thread_clean(current_thread());
    task_exit_if_requested();
    /* 把 stvec 设置为内核和应用地址空间共享的跳板页面的起始地址 */  
    set_user_trap_entry();
    /* Trap 上下文在应用地址空间中的虚拟地址 */  
    u64 trap_cx_ptr = current_thread()->trap_cx_va;
    // 同一进程的线程共享页表，返回用户态时用根页号构造 satp。
    u64 user_satp = MAKE_SATP(proc_current()->pagetable.root_ppn.value);
	/* 计算_restore函数的虚拟地址 */
    u64  restore_va = (u64)__restore - (u64)__alltraps + TRAMPOLINE;  
	asm volatile (    
			"fence.i\n\t"    
			"mv a0, %0\n\t"  // 将trap_cx_ptr传递给a0寄存器  
			"mv a1, %1\n\t"  // 将user_satp传递给a1寄存器  
			"jr %2\n\t"      // 跳转到restore_va的位置执行代码  
			:    
			: "r" (trap_cx_ptr),    
			"r" (user_satp),
			"r" (restore_va)
			: "a0", "a1"
		);
  
}
