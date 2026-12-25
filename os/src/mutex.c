#include <timeros/os.h>

/* 参考 NXOS 的互斥锁实现。单核下通过关中断保护锁和等待队列。 */
static int mutex_lock_common(SleepMutex *m, bool interruptible);

// 初始化锁
void mutex_init(SleepMutex *m)
{
    assert(m);
    m->owner = 0;
    init_wait_queue(&m->queue);
}

// 加锁（当前线程）
void mutex_lock(SleepMutex *m)
{
    (void)mutex_lock_common(m, false);
}

int mutex_lock_interruptible(SleepMutex *m)
{
    return mutex_lock_common(m, true);
}

static int mutex_lock_common(SleepMutex *m, bool interruptible)
{
    // 获取当前线程
    assert(!in_hard_interrupt());
    TaskControlBlock *self = current_thread();
    assert(self);
    assert(m && m->queue.head.next);

    // 保存当前中断并关闭
    reg_t sie = irq_save();
    assert(m->owner != self);
    assert(self->held_count < MAX_HELD_LOCKS);

    // 循环检查（有可能唤醒后锁被其他线程抢了）
    for (;;) {

        if (interruptible && self->exit_requested) {
            // 若被唤醒的线程取消等待，将空闲锁留给下一个等待者竞争。
            if (!m->owner) {
                wake_one(&m->queue);
            }
            irq_restore(sie);
            return -1;
        }

        // 锁空闲，退出循环检查
        if (!m->owner) {
            break;
        }

        // 锁被占用，阻塞当前线程
        if (interruptible) {
            (void)sleep_on_interruptible(&m->queue);
        } else {
            sleep_on(&m->queue);
        }
    }

    // 加锁（设定锁的主人）
    m->owner = self;
    self->held_locks[self->held_count++] = m;
    irq_restore(sie);

    return 0;
}

// 解锁
void mutex_unlock(SleepMutex *m)
{
    assert(!in_hard_interrupt());
    TaskControlBlock *self = current_thread();
    assert(self);

    // 关闭并保存中断
    reg_t sie = irq_save();

    assert(m && m->owner == self);
    assert(self->held_count > 0);
    assert(self->held_locks[self->held_count - 1] == m);

    self->held_locks[--self->held_count] = 0;
    m->owner = 0;

    // 唤醒一个等待队列中的线程
    wake_one(&m->queue);

    // 恢复中断
    irq_restore(sie);
}

void mutex_assert_unheld(TaskControlBlock *t)
{
    assert(!intr_get() && t);
    if (t->held_count) printk("mutex still held pid=%d tid=%d lock=%lx\n",
                              t->process ? t->process->pid : -1, t->tid, (reg_t)t->held_locks[0]);
    assert(t->held_count == 0);
    for (unsigned i = 0; i < MAX_HELD_LOCKS; ++i) assert(!t->held_locks[i]);
}
