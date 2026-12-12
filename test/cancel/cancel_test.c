#include "selftest.h"

static WaitQueue queue;
static SleepMutex lock;
static unsigned done, cancelled, bytes, acquired;

static void request(TaskControlBlock *t)
{
    CHECK(!intr_get());
    t->exit_requested = true;
    wait_queue_interrupt(t);
}

static int saved_waiter(u64 mode)
{
    intr_on();
    reg_t outer = irq_save(), inner = irq_save();
    if (mode == 0) current_thread()->exit_requested = true;
    if (mode == 2) {
        sleep_on(&queue);
        CHECK(current_thread()->exit_requested);
    } else {
        CHECK(sleep_on_interruptible(&queue) == -1);
        ++cancelled;
    }
    CHECK(!intr_get() && !current_thread()->wait_entry && !current_thread()->wait_interruptible);
    irq_restore(inner);
    irq_restore(outer);
    CHECK(intr_get());
    intr_off();
    current_thread()->exit_requested = false; /* Unit-test request, no PCB exit. */
    ++done;
    return 0;
}

static int uart_waiter(u64 cancel)
{
    int ch = uart0_getchar();
    if (cancel) { CHECK(ch == -1); ++cancelled; }
    else { CHECK(ch == 'Z'); ++bytes; }
    current_thread()->exit_requested = false;
    ++done;
    return 0;
}

static int mutex_waiter(u64 cancel)
{
    intr_on();
    int result = mutex_lock_interruptible(&lock);
    CHECK(intr_get());
    if (cancel) { CHECK(result == -1 && lock.owner != current_thread()); ++cancelled; }
    else { CHECK(result == 0 && lock.owner == current_thread()); ++acquired; mutex_unlock(&lock); }
    intr_off();
    current_thread()->exit_requested = false;
    ++done;
    return 0;
}

void suite_early(void) { wait_queue_init(&queue); mutex_init(&lock); }

int suite_main(u64 unused)
{
    (void)unused;
    u64 pages = selftest_free_pages();
    for (unsigned mode = 0; mode < 3; ++mode) {
        ProcessControlBlock *p = test_process();
        TaskControlBlock *t = selftest_thread(p, saved_waiter, mode);
        CHECK(t);
        if (mode) {
            schedule();
            CHECK(t->task_state == Blocked && t->wait_interruptible == (mode == 1));
            request(t);
            if (mode == 2) {
                CHECK(t->task_state == Blocked); /* Uninterruptible is not exit-woken. */
                wake_one(&queue);
            } else CHECK(t->task_state == Ready);
        }
        test_reap(p);
        CHECK(selftest_free_pages() == pages);
    }
    /* A normal wake races cancellation before the selected reader runs.
     * The surviving process must receive the byte with no second input. */
    ProcessControlBlock *a = test_process(), *b = test_process();
    TaskControlBlock *ta = selftest_thread(a, uart_waiter, 1);
    TaskControlBlock *tb = selftest_thread(b, uart_waiter, 0);
    CHECK(ta && tb);
    schedule();
    CHECK(ta->task_state == Blocked && tb->task_state == Blocked);
    selftest_uart_receive('Z');
    CHECK(ta->task_state == Ready && tb->task_state == Blocked);
    request(ta);
    CHECK(tb->task_state == Blocked && !bytes);
    test_reap(a);
    test_reap(b);
    CHECK(bytes == 1 && !selftest_uart_buffered());

    a = test_process(); b = test_process();
    ta = selftest_thread(a, mutex_waiter, 1);
    tb = selftest_thread(b, mutex_waiter, 0);
    CHECK(ta && tb);
    mutex_lock(&lock);
    schedule();
    CHECK(ta->task_state == Blocked && tb->task_state == Blocked);
    mutex_unlock(&lock);
    CHECK(ta->task_state == Ready && tb->task_state == Blocked);
    request(ta);
    test_reap(a);
    test_reap(b);
    CHECK(acquired == 1 && !lock.held && list_empty(&lock.queue.head));
    CHECK(cancelled == 4 && done == 7 && selftest_free_pages() == pages);
    printk("CANCEL_HANDOFF_PASS irq_unwind=3 uart=1 mutex=1\n");
    return 0;
}
