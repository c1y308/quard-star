#include <timeros/os.h>

/* Reference: NXOS mutex.c state recheck and thread lock records. The existing
 * single-hart wait queue replaces its spinlocks; owner and LIFO diagnostics
 * are always enabled. Wakeup uses Mesa semantics, not ownership handoff. */
#define MUTEX_CHECK(self, m, condition) do { \
        if (!(condition)) \
        printk("mutex error pid=%d tid=%d lock=%lx\n", \
               (self)->process->pid, (self)->tid, (reg_t)(m)); \
        assert(condition); \
} while (0)

static void check_mutex(SleepMutex *m);
static TaskControlBlock *mutex_caller(void);
static int mutex_lock_common(SleepMutex *m, bool interruptible);

/* 初始化、加锁和解锁按使用顺序排列。 */
void mutex_init(SleepMutex *m)
{
    assert(m);
    m->held = false;
    m->owner = 0;
    wait_queue_init(&m->queue);
}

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
    TaskControlBlock *self = mutex_caller();
    reg_t sie = irq_save();
    check_mutex(m);
    MUTEX_CHECK(self, m, m->owner != self);
    MUTEX_CHECK(self, m, self->held_count < MAX_HELD_LOCKS);
    for (;;) {
        if (interruptible && self->exit_requested) {
            /* Unlock may already have selected this waiter. Transfer that
             * notification if cancellation leaves an available lock behind. */
            if (!m->held) wake_one(&m->queue);
            irq_restore(sie);
            return -1;
        }
        if (!m->held) break;
        if (interruptible) (void)sleep_on_interruptible(&m->queue);
        else sleep_on(&m->queue);
    }
    m->held = true;
    m->owner = self;
    self->held_locks[self->held_count++] = m;
    irq_restore(sie);
    return 0;
}

static TaskControlBlock *mutex_caller(void)
{
    assert(!in_hard_interrupt());
    TaskControlBlock *self = current_thread();
    assert(self && self->task_state == Running);
    return self;
}

static void check_mutex(SleepMutex *m)
{
    assert(m && m->queue.head.next && m->queue.head.prev);
    assert(m->held == (m->owner != 0));
}

void mutex_unlock(SleepMutex *m)
{
    TaskControlBlock *self = mutex_caller();
    reg_t sie = irq_save();
    check_mutex(m);
    MUTEX_CHECK(self, m, m->held && m->owner == self);
    MUTEX_CHECK(self, m, self->held_count > 0);
    MUTEX_CHECK(self, m, self->held_locks[self->held_count - 1] == m);
    self->held_locks[--self->held_count] = 0;
    m->held = false;
    m->owner = 0;
    wake_one(&m->queue);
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
