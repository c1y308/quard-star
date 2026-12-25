#include <timeros/os.h>
#include "task_internal.h"

// Ready 和 Running 线程都留在队列中，优先级数值越大越先运行。
static struct list_head ready_lists[MAX_PRIORITIES];
// 全局就绪位图
static u32 ready_bitmap;

// 当前运行的线程
static TaskControlBlock *current;

// 启动代码在原栈上进入 idle，首次切出时由 __switch 保存现场。
static TaskContext idle_context;

static bool scheduler_started;
#if TIMEROS_IRQ_DEBUG
static IrqState idle_irq_state;
#endif

void sched_init(void)
{
    ready_bitmap = 0;

    for (unsigned priority = 0; priority < MAX_PRIORITIES; ++priority) {
        list_init(&ready_lists[priority]);
    }
    current = NULL;
    scheduler_started = false;
}


int scheduler_is_started(void)
{
    return scheduler_started;
}


TaskControlBlock *current_thread(void)
{
    return current;
}


#if TIMEROS_IRQ_DEBUG
IrqState *irq_task_context(void)
{
    return current ? &current->irq_state : &idle_irq_state;
}
#endif

/* ── 就绪队列：入队、离队、轮转和选择队头 ── */

// 新建或唤醒的线程加入队尾。
void ready_enqueue(TaskControlBlock *t)
{
    assert(!intr_get());
    unsigned priority = t->priority;

    t->task_state = Ready;

    // 把线程的链表节点加入到对应的优先级队列
    list_add_tail(&t->ready_node, &ready_lists[priority]);

    // 设置位图
    ready_bitmap |= 1U << priority;
}


// 将线程从对应优先级的 ready 队列删除
static void ready_dequeue(TaskControlBlock *t)
{
    assert(!intr_get());
    unsigned priority = t->priority;

    // 把线程的链表节点从对应的优先级队列中删除
    list_del_init(&t->ready_node);

    // 清除位图
    if (list_empty(&ready_lists[priority])) {
        ready_bitmap &= ~(1U << priority);
    }
}


// 时间片轮转
static void ready_rotate(TaskControlBlock *t)
{
    struct list_head *head = &ready_lists[t->priority];
    if (head->prev == &t->ready_node)
        return;

    list_del_init(&t->ready_node);
    list_add_tail(&t->ready_node, head);
}


// 选择最高优先级非空队列的队头。
static TaskControlBlock *pick_next_task(void)
{
    for (int p = MAX_PRIORITIES - 1; p >= 0; --p) {
        if (ready_bitmap & (1U << p))
            return list_entry(ready_lists[p].next, TaskControlBlock, ready_node);
    }
    return NULL;
}


/* ── 线程状态转换 ── */

void task_block_current(void)
{
    TaskControlBlock *t = current_thread();

    // 确保已经关闭中断
    assert(!intr_get() && t && t->task_state == Running);

    // 从就绪链表中移除
    ready_dequeue(t);

    // 将其状态设置为阻塞状态
    t->task_state = Blocked;
}


// 唤醒线程，将其加入 ready 队列
void task_wake(TaskControlBlock *t)
{
    assert(!intr_get() && t && t->task_state == Blocked);
    ready_enqueue(t);
}


void sched_exit_current(void)
{
    ready_dequeue(current);
    current->task_state = Zombie;
}

/* ── 调度 · 轮转、抢占、上下文切换和空闲等待 ── */

// 时间片用完或主动让出 CPU 时，同优先级线程轮转。
void sched_yield(void)
{
    assert(!intr_get() && !in_hard_interrupt());
    assert(current && current->task_state == Running);

    // 将当前线程移动到同优先级队列的末尾。
    ready_rotate(current);
    
    schedule();
}


// 高优先级线程抢占时，当前线程保留原来的队头位置。
void sched_preempt_if_needed(void)
{
    assert(!intr_get() && !in_hard_interrupt());
    assert(current && current->task_state == Running);
    // 右移后 bit 0 是当前优先级，更高位非零才需要抢占。
    if ((ready_bitmap >> current->priority) > 1U)
        schedule();
}


void schedule(void)
{
    // 保存中断状态，关中断保护调度过程。
    reg_t sie = irq_save_raw();
    assert(!in_hard_interrupt());

    TaskControlBlock *prev = current;
    if (!prev)
        irq_assert_current_clean();

    // 运行线程仍在队列中，只需改状态。阻塞和退出的线程保持原状态。
    if (prev && prev->task_state == Running)
        prev->task_state = Ready;

    // 取最高优先级队列的队头，无就绪线程时返回 NULL。
    TaskControlBlock *next = pick_next_task();
    if (next)
        next->task_state = Running;

    if (prev != next) {
        // prev 或 next 为 NULL 时，对应启动栈上的 idle 上下文。
        TaskContext *prev_ctx = prev ? &prev->task_context : &idle_context;
        TaskContext *next_ctx = next ? &next->task_context : &idle_context;
        current = next;
        __switch(prev_ctx, next_ctx);
    }

    // 若发生切换，原线程再次被调度时才会执行到这里。
    irq_restore_raw(sie);
}


// 启动线程直接进入空闲循环，所有普通线程阻塞后从 schedule() 返回。
void sched_start(void)
{
    assert(!intr_get() && !current && !scheduler_started);
    irq_assert_current_clean();
    scheduler_started = true;
    set_kernel_trap_entry();

    for (;;) {
        assert(!intr_get());
        irq_assert_current_clean();
        if (ready_bitmap) {
            schedule();
            continue;
        }
        /* Pending individually-enabled interrupts wake WFI even with SIE=0.
         * Keep the empty check and WFI indivisible to the S-mode handler. */
        asm volatile("wfi" ::: "memory");
        intr_on();
        asm volatile("nop" ::: "memory");
        intr_off();
    }
}
