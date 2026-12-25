#include <timeros/os.h>
#include "task_internal.h"

void thread_exit(int code)
{
    intr_off();
    TaskControlBlock *t = current_thread();
    ProcessControlBlock *p = t->process;
    mutex_assert_unheld(t);
    irq_assert_thread_clean(t);
    assert(t->task_state == Running && !t->wait_entry && !t->wait_interruptible);
    if (p->pid == 0 && p->live_threads == 1)
        panic("init exiting");
    if (p->exiting)
        code = p->exit_code;
    if (p->live_threads == 1) {
        // 最后一次关闭文件可能阻塞。完成前保持线程存活，避免父进程提前回收内核栈。
        fs_fd_close_all(p);
        mutex_assert_unheld(t);
        irq_assert_thread_clean(t);
        p->cleanup_done = true;
        proc_reparent_children(p);
    }
    if (p->exiting)
        code = p->exit_code; /* 关闭文件期间可能收到退出请求。 */
    t->exit_code = code;
    sched_exit_current();
    --p->live_threads;
    if (!p->live_threads) {
        assert(p->cleanup_done);
        if (!p->exiting)
            p->exit_code = code;
        p->zombie = true;
        if (p->parent)
            wake_all(&p->parent->child_exit_wait);
    }
    schedule();
    panic("thread_exit returned");
}

/* Reference: NXOS process/thread exit notification. Termination is a
 * request here, not forced stack disposal or automatic mutex unlocking. */
static void proc_request_exit(ProcessControlBlock *p, int code)
{
    assert(!intr_get() && !in_hard_interrupt() && p && p->used && p->pid != 0);
    if (p->zombie)
        return;
    if (!p->exiting) {
        p->exiting = true;
        p->exit_code = code;
    }
    for (unsigned i = 0; i < MAX_THREADS; ++i) {
        TaskControlBlock *t = task_at(i);
        if (t->process != p || t->task_state == Zombie)
            continue;
        t->exit_requested = true;
        interrupt_wait(t);
    }
}

void proc_exit(u64 exit_code)
{
    intr_off();
    TaskControlBlock *self = current_thread();
    mutex_assert_unheld(self);
    irq_assert_thread_clean(self);
    proc_request_exit(self->process, (int)exit_code);
    thread_exit(self->process->exit_code);
}

void task_exit_if_requested(void)
{
    assert(!intr_get() && !in_hard_interrupt());
    TaskControlBlock *t = current_thread();
    if (t->exit_requested)
        thread_exit(t->process->exit_code);
}

// 查询同进程线程的退出码，尚未退出时返回 -2。
int waittid(u64 tid)
{
    ProcessControlBlock *p = proc_current();
    if (tid >= MAX_THREADS || tid == (u64)current_thread()->tid || !p->tid_used[tid])
        return -1;
    for (int i = 0; i < MAX_THREADS; i++) {
        TaskControlBlock *t = task_at(i);
        if (t->process != p || (u64)t->tid != tid)
            continue;
        if (t->task_state != Zombie)
            return -2;
        int code = t->exit_code;
        thread_reap(t);
        return code;
    }
    return -1;
}

// 有子进程但还没有僵尸进程时，阻塞等待子进程退出。
int proc_wait(void)
{
    assert(!in_hard_interrupt() && current_thread() && !current_thread()->held_count);
    ProcessControlBlock *p = proc_current();
    reg_t sie = irq_save();
    int result = -1;
    for (;;) {
        if (current_thread()->exit_requested)
            break;
        bool havekids = false;
        for (int i = 0; i < MAX_TASKS; i++) {
            ProcessControlBlock *child = proc_at(i);
            if (!child->used || child->parent != p)
                continue;
            havekids = true;
            if (child->zombie) {
                result = child->pid;
                proc_free(child);
                goto out_wait;
            }
        }
        if (!havekids)
            break;
        if (sleep_on_interruptible(&p->child_exit_wait) < 0)
            break;
    }
out_wait:
    irq_restore(sie);
    return result; /* Cancellation unwinds to the caller's safe boundary. */
}
