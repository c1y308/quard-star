#include <timeros/os.h>
#include <timeros/waitqueue.h>

/* Reference: NXOS waitqueue.c FIFO enqueue/unlink pattern. Single-hart only:
 * the caller's interrupt exclusion replaces its queue lock, timed waits,
 * signal handling and per-entry callbacks. No allocation or saved stack
 * pointers survive wakeup/exit. */

static void check_queue(WaitQueue *q);
static int sleep_common(WaitQueue *q, bool interruptible);
static void wake_first(WaitQueue *q);

/* 初始化队列，等待，再按需唤醒或移除等待线程。 */
void wait_queue_init(WaitQueue *q)
{
    assert(q);
    list_init(&q->head);
}

void sleep_on(WaitQueue *q)
{
    (void)sleep_common(q, false);
}

int sleep_on_interruptible(WaitQueue *q)
{
    return sleep_common(q, true);
}

static int sleep_common(WaitQueue *q, bool interruptible)
{
    check_queue(q);
    TaskControlBlock *t = current_thread();
    assert(!intr_get());
    assert(!in_hard_interrupt());
    assert(t && t->task_state == Running);
    assert(!t->wait_entry && !t->wait_queue);

    if (interruptible && t->exit_requested) return -1;
    WaitEntry entry = {.thread = t};
    list_init(&entry.list);
    list_add_tail(&entry.list, &q->head);
    t->wait_queue = q;
    t->wait_entry = &entry;
    t->wait_interruptible = interruptible;
    t->task_state = Blocked;
    schedule();

    assert(!intr_get() && current_thread() == t && t->task_state == Running);
    /* Normally the waker already detached us. Keep finish idempotent. */
    if (t->wait_entry) wait_queue_remove(t);
    assert(list_empty(&entry.list));
    return interruptible && t->exit_requested ? -1 : 0;
}

void wait_queue_interrupt(TaskControlBlock *t)
{
    assert(!intr_get() && t);
    if (t->task_state == Blocked && t->wait_interruptible) {
        wait_queue_remove(t);
        t->task_state = Ready;
    }
}

void wait_queue_remove(TaskControlBlock *t)
{
    assert(!intr_get());
    if (t->wait_entry) {
        assert(t->wait_queue && t->wait_entry->thread == t);
        list_del_init(&t->wait_entry->list);
    } else {
        assert(!t->wait_queue);
    }
    t->wait_entry = 0;
    t->wait_queue = 0;
    t->wait_interruptible = false;
}

void wake_one(WaitQueue *q)
{
    check_queue(q);
    reg_t sie = irq_save();
    if (!list_empty(&q->head)) wake_first(q);
    irq_restore(sie);
}

void wake_all(WaitQueue *q)
{
    check_queue(q);
    reg_t sie = irq_save();
    while (!list_empty(&q->head)) wake_first(q);
    irq_restore(sie);
}

static void wake_first(WaitQueue *q)
{
    WaitEntry *entry = list_entry(q->head.next, WaitEntry, list);
    TaskControlBlock *t = entry->thread;
    assert(t && t->task_state == Blocked);
    assert(t->wait_queue == q && t->wait_entry == entry);
    wait_queue_remove(t);
    t->task_state = Ready;
}

static void check_queue(WaitQueue *q)
{
    assert(q && q->head.next && q->head.prev);
}
