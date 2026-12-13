#include "selftest.h"

static unsigned progress[2];
static unsigned rr_order[12], rr_count;
static unsigned high_steps, low_steps, awakened, wake_order[2];
static WaitQueue priority_wait, strict_wait;

static int rr_worker(u64 arg)
{
    for (unsigned round = 0; round < 4; ++round) {
        CHECK(rr_count < sizeof(rr_order) / sizeof(rr_order[0]));
        rr_order[rr_count++] = (unsigned)arg;
        schedule();
    }
    return (int)arg;
}

static int strict_high(u64 arg)
{
    (void)arg;
    for (unsigned i = 0; i < 8; ++i) {
        ++high_steps;
        schedule(); /* A lower-priority task must not run on yield. */
        CHECK(low_steps == 0);
    }
    return 0;
}

static int strict_low(u64 arg)
{
    (void)arg;
    CHECK(high_steps == 8);
    ++low_steps;
    wake_one(&strict_wait);
    return 0;
}

static int priority_waiter(u64 arg)
{
    sleep_on(&priority_wait);
    CHECK(current_thread()->priority == 31);
    CHECK(awakened < sizeof(wake_order) / sizeof(wake_order[0]));
    wake_order[awakened++] = (unsigned)arg;
    return 0;
}
static int worker(u64 arg)
{
    volatile u64 local = 0x123456780000UL + arg;
    CHECK(current_proc() && current_proc()->pid != 0);
    CHECK(!current_thread()->wait_entry && !current_thread()->exit_requested);
    for (unsigned i = 0; i < 100; ++i) {
        if (arg) intr_on();
        else intr_off();
        CHECK(intr_get() == (int)arg);
        schedule();
        CHECK(intr_get() == (int)arg);
        CHECK(local == 0x123456780000UL + arg);
        ++progress[arg];
    }
    intr_off();
    return (int)arg;
}

static int return_arg(u64 arg) { return (int)arg; }

static void bad_irq_schedule(void) { schedule(); }

void suite_early(void) { }

int suite_main(u64 unused)
{
    (void)unused;
    CHECK(current_thread()->priority == DEFAULT_PRIORITY);
    CHECK(selftest_scheduler_consistent());
    if (SELFTEST_CASE == 1) {
        test_tick_action = bad_irq_schedule;
        sbi_set_timer(r_mtime() + 10000);
        intr_on();
        for (;;) asm volatile("wfi" ::: "memory");
    }

    /* Nested save/restore changes SIE only. */
    intr_on();
    reg_t outer = irq_save();
    reg_t inner = irq_save();
    irq_restore(inner);
    CHECK(!intr_get());
    irq_restore(outer);
    CHECK(intr_get());
    schedule(); /* No other runnable task: the no-switch path restores SIE. */
    CHECK(intr_get());
    intr_off();

    u64 free_pages = selftest_free_pages();
    ProcessControlBlock *p = test_process();
    CHECK(selftest_thread(p, worker, 0));
    CHECK(selftest_thread(p, worker, 1));
    test_reap(p);
    CHECK(progress[0] == 100 && progress[1] == 100);
    CHECK(!intr_get());
    CHECK(selftest_free_pages() == free_pages);

    /* Same-priority rotation and selected-node removal as workers exit. */
    p = test_process();
    CHECK(selftest_thread_priority(p, rr_worker, 0, 20));
    CHECK(selftest_thread_priority(p, rr_worker, 1, 20));
    CHECK(selftest_thread_priority(p, rr_worker, 2, 20));
    CHECK(!selftest_thread_priority(p, return_arg, 9, 32));
    CHECK(selftest_scheduler_consistent());
    test_reap(p);
    CHECK(rr_count == 12);
    for (unsigned i = 0; i < rr_count; ++i) CHECK(rr_order[i] == i % 3);
    CHECK(selftest_scheduler_consistent());

    /* Strict priority: yields stay at priority 31; priority 0 runs afterward. */
    wait_queue_init(&strict_wait);
    p = test_process();
    CHECK(selftest_thread_priority(p, strict_low, 0, 0));
    CHECK(selftest_thread_priority(p, strict_high, 0, 31));
    CHECK(!selftest_thread_priority(p, return_arg, 0, 32));
    CHECK(selftest_scheduler_consistent());
    sleep_on(&strict_wait); /* Remove the priority-15 controller while low runs. */
    test_reap(p);
    CHECK(high_steps == 8 && low_steps == 1);
    CHECK(selftest_scheduler_consistent());

    /* wake_one queues a high-priority waiter; the next safe point preempts. */
    wait_queue_init(&priority_wait);
    p = test_process();
    TaskControlBlock *waiter0 = selftest_thread_priority(p, priority_waiter, 0, 31);
    TaskControlBlock *waiter1 = selftest_thread_priority(p, priority_waiter, 1, 31);
    CHECK(waiter0 && waiter1 && waiter0->priority == 31 && waiter1->priority == 31);
    schedule();
    CHECK(waiter0->task_state == Blocked && waiter1->task_state == Blocked && awakened == 0);
    wake_one(&priority_wait);
    CHECK(waiter0->task_state == Ready && waiter1->task_state == Blocked && awakened == 0);
    wake_one(&priority_wait); /* Appends to the already nonempty priority-31 queue. */
    CHECK(waiter1->task_state == Ready && awakened == 0);
    CHECK(selftest_scheduler_consistent());
    schedule_if_requested();
    CHECK(awakened == 2 && wake_order[0] == 0 && wake_order[1] == 1);
    test_reap(p);
    CHECK(selftest_scheduler_consistent());

    /* One controller + 31 workers fills all slots: idle uses none. */
    p = test_process();
    TaskControlBlock *first = 0;
    for (unsigned i = 0; i < MAX_THREADS - 1; ++i) {
        TaskControlBlock *t = selftest_thread(p, return_arg, i);
        CHECK(t && t->tid == (int)i);
        if (!i) first = t;
    }
    CHECK(!selftest_thread(p, return_arg, 99));
    test_reap(p);
    CHECK(selftest_free_pages() == free_pages);
    for (unsigned cycle = 0; cycle < 16; ++cycle) {
        ProcessControlBlock *again = test_process();
        CHECK(again == p);
        TaskControlBlock *t = selftest_thread(again, return_arg, cycle);
        CHECK(t == first && t->tid == 0);
        CHECK(!t->wait_entry && !t->wait_queue && !t->exit_requested);
        test_reap(again);
        CHECK(selftest_free_pages() == free_pages);
    }
    printk("SCHED_CHECKS_PASS progress=%d/%d\n", progress[0], progress[1]);
    return 0;
}
