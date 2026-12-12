#include "selftest.h"

static WaitQueue queue, other;
static unsigned resumed[3];
static unsigned condition_ready, condition_done;

static int condition_waiter(u64 unused)
{
    (void)unused;
    while (!condition_ready) sleep_on(&queue);
    CHECK(!intr_get() && !current_thread()->wait_entry);
    ++condition_done;
    return 0;
}

static int waiter(u64 arg)
{
    volatile u64 local = 0xcaf000UL + arg;
    sleep_on(arg == 2 ? &other : &queue);
    CHECK(!intr_get() && local == 0xcaf000UL + arg);
    CHECK(!current_thread()->wait_entry && !current_thread()->wait_queue);
    ++resumed[arg];
    return (int)arg;
}

static int killed_waiter(u64 arg)
{
    (void)arg;
    CHECK(sleep_on_interruptible(&queue) == -1);
    CHECK(current_thread()->exit_requested && !current_thread()->wait_entry);
    return 0;
}

static int killer(u64 arg)
{
    (void)arg;
    CHECK(!list_empty(&queue.head));
    exit_current_and_run_next(37);
    return 1;
}

static int repeat_waiter(u64 arg)
{
    (void)arg;
    for (unsigned i = 0; i < 128; ++i) {
        sleep_on(&queue);
        CHECK(!intr_get() && !current_thread()->wait_entry);
    }
    return 0;
}

static void illegal_irq_sleep(void) { sleep_on(&queue); }

void suite_early(void)
{
    wait_queue_init(&queue);
    wait_queue_init(&other);
    if (SELFTEST_CASE == 3) sleep_on(&queue); /* No current thread. */
}

int suite_main(u64 unused)
{
    (void)unused;
    if (SELFTEST_CASE == 1) { intr_on(); sleep_on(&queue); }
    if (SELFTEST_CASE == 2) sleep_on(0);
    if (SELFTEST_CASE == 4) {
        static WaitQueue uninitialized;
        sleep_on(&uninitialized);
    }
    if (SELFTEST_CASE == 5) {
        test_tick_action = illegal_irq_sleep;
        sbi_set_timer(r_mtime() + 10000);
        intr_on();
        for (;;) asm volatile("wfi" ::: "memory");
    }

    wake_one(&queue);
    wake_all(&queue);
    CHECK(!intr_get());
    intr_on();
    wake_one(&queue);
    wake_all(&queue);
    CHECK(intr_get());
    intr_off();

    ProcessControlBlock *p = test_process();
    TaskControlBlock *a = selftest_thread(p, waiter, 0);
    TaskControlBlock *b = selftest_thread(p, waiter, 1);
    TaskControlBlock *c = selftest_thread(p, waiter, 2);
    CHECK(a && b && c);
    schedule(); /* Workers run until each is Blocked; controller returns. */
    CHECK(a->task_state == Blocked && b->task_state == Blocked);
    CHECK(c->task_state == Blocked);
    CHECK(list_entry(queue.head.next, WaitEntry, list)->thread == a);
    intr_on();
    wake_one(&queue);
    CHECK(intr_get() && a->task_state == Ready && b->task_state == Blocked);
    CHECK(!a->wait_entry && !a->wait_queue);
    CHECK(c->task_state == Blocked && !resumed[0]); /* Wake never schedules. */
    intr_off();
    wake_one(&queue);
    CHECK(b->task_state == Ready && list_empty(&queue.head));
    wake_one(&queue); /* Repeated wake cannot re-enqueue or duplicate work. */
    wake_all(&other);
    test_reap(p);
    CHECK(resumed[0] == 1 && resumed[1] == 1 && resumed[2] == 1);

    /* wake_all with several waiters, rather than only a singleton. */
    p = test_process();
    CHECK(selftest_thread(p, waiter, 0));
    CHECK(selftest_thread(p, waiter, 1));
    schedule();
    wake_all(&queue);
    CHECK(list_empty(&queue.head));
    test_reap(p);
    CHECK(resumed[0] == 2 && resumed[1] == 2);

    p = test_process();
    TaskControlBlock *t = selftest_thread(p, repeat_waiter, 0);
    CHECK(t);
    for (unsigned i = 0; i < 128; ++i) {
        schedule();
        CHECK(t->task_state == Blocked && !list_empty(&queue.head));
        wake_one(&queue);
    }
    test_reap(p);
    CHECK(list_empty(&queue.head));

    /* Cooperative process exit resumes and unwinds a sibling's stack. */
    p = test_process();
    CHECK(selftest_thread(p, killed_waiter, 0));
    CHECK(selftest_thread(p, killer, 0));
    while (!p->zombie) schedule();
    CHECK(p->exit_code == 37 && list_empty(&queue.head));
    freeproc(p);
    wake_all(&queue); /* Must not dereference the now-freed stack. */
    p = test_process();
    t = selftest_thread(p, waiter, 0);
    CHECK(t && !t->wait_entry && !t->wait_queue && !t->exit_requested);
    schedule();
    wake_one(&queue);
    test_reap(p);
    CHECK(list_empty(&queue.head));

    /* An early event is represented by the condition, not a wakeup credit.
     * A spurious wake must recheck false and enqueue again. */
    p = test_process();
    condition_ready = 1;
    wake_one(&queue);
    CHECK(selftest_thread(p, condition_waiter, 0));
    test_reap(p);
    CHECK(condition_done == 1 && list_empty(&queue.head));
    condition_ready = 0;
    p = test_process();
    t = selftest_thread(p, condition_waiter, 0);
    CHECK(t);
    schedule();
    CHECK(t->task_state == Blocked);
    wake_one(&queue);
    schedule();
    CHECK(t->task_state == Blocked && condition_done == 1);
    condition_ready = 1;
    intr_on();
    wake_all(&queue);
    CHECK(intr_get());
    intr_off();
    test_reap(p);
    CHECK(condition_done == 2 && list_empty(&queue.head));
    printk("WAITQUEUE_CHECKS_PASS\n");
    return 0;
}
