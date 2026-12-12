#include "selftest.h"

static unsigned progress[2];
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
