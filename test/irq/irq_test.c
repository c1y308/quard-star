#include "selftest.h"

static WaitQueue queue;
static unsigned events, continued;

static void clean_thread(TaskControlBlock *t)
{
#if TIMEROS_IRQ_DEBUG
    CHECK(t->irq_state.depth == 0);
    for (unsigned i = 0; i < IRQ_SAVE_DEPTH; ++i) CHECK(!t->irq_state.saved[i]);
#else
    (void)t;
#endif
}

static void nested_irq(void)
{
    CHECK(in_hard_interrupt() && !intr_get());
    reg_t saved = irq_save();
    wake_all(&queue); /* A second IRQ save, isolated from interrupted thread. */
    CHECK(!intr_get());
#if TIMEROS_IRQ_DEBUG
    if (current_thread()) CHECK(current_thread()->irq_state.depth == 1);
#endif
    irq_restore(saved);
    ++events;
    test_tick_action = 0;
}

static void leak_irq(void) { (void)irq_save(); }
static void leak_idle(void) { (void)irq_save(); }

static void balanced_idle(void)
{
    CHECK(!current_thread() && !intr_get());
    reg_t saved[IRQ_SAVE_DEPTH];
    for (unsigned i = 0; i < IRQ_SAVE_DEPTH; ++i) saved[i] = irq_save();
    for (unsigned i = IRQ_SAVE_DEPTH; i; --i) irq_restore(saved[i - 1]);
    irq_assert_current_clean();
    test_idle_action = 0;
    sbi_set_timer(r_mtime() + 10000);
}

static int switching(u64 n)
{
    clean_thread(current_thread());
    for (unsigned i = 0; i < 24; ++i) {
        reg_t saved[3];
        if (n & 1) intr_on();
        for (unsigned d = 0; d < n; ++d) saved[d] = irq_save();
#if TIMEROS_IRQ_DEBUG
        CHECK(current_thread()->irq_state.depth == n);
#endif
        schedule();
        CHECK(!intr_get());
        for (unsigned d = n; d; --d) irq_restore(saved[d - 1]);
        CHECK(intr_get() == (int)(n & 1));
        intr_off();
        clean_thread(current_thread());
    }
    ++continued;
    return 0;
}

static int abandoned(u64 blocked)
{
    intr_on();
    reg_t outer = irq_save(), inner = irq_save();
    if (blocked) CHECK(sleep_on_interruptible(&queue) == -1);
    else schedule();
    CHECK(current_thread()->exit_requested && !intr_get());
    irq_restore(inner);
    irq_restore(outer);
    CHECK(intr_get());
    intr_off();
    return 0;
}

static int terminate(u64 unused)
{
    (void)unused;
    CHECK(!intr_get());
    clean_thread(current_thread());
    exit_current_and_run_next(21);
    return 1;
}

static int leaking_thread(u64 unused)
{
    (void)unused;
    (void)irq_save();
    if (SELFTEST_CASE == 5) trap_return();
    return 0;
}

void suite_early(void)
{
    wait_queue_init(&queue);
    /* Exercise the boot context before procinit has a current task. */
    reg_t saved = irq_save();
    reg_t nested = irq_save();
    irq_restore(nested);
    irq_restore(saved);
    if (SELFTEST_CASE == 7) (void)irq_save();
}

int suite_main(u64 unused)
{
    (void)unused;
    if (SELFTEST_CASE == 1) irq_restore(0);
    if (SELFTEST_CASE == 2) {
        intr_on();
        reg_t outer = irq_save();
        (void)irq_save();
        irq_restore(outer);
    }
    if (SELFTEST_CASE == 3)
        for (unsigned i = 0; i <= IRQ_SAVE_DEPTH; ++i) (void)irq_save();
    if (SELFTEST_CASE == 4 || SELFTEST_CASE == 5) {
        ProcessControlBlock *p = test_process();
        CHECK(selftest_thread(p, leaking_thread, 0));
        test_reap(p);
        CHECK(0);
    }
    if (SELFTEST_CASE == 6) {
        test_tick_action = leak_irq;
        sbi_set_timer(r_mtime() + 10000);
        intr_on();
        for (;;) asm volatile("wfi" ::: "memory");
    }
    if (SELFTEST_CASE == 8) {
        test_idle_action = leak_idle;
        sleep_on(&queue);
        CHECK(0);
    }
    CHECK(SELFTEST_CASE == 0);

    for (unsigned enabled = 0; enabled < 2; ++enabled) {
        if (enabled) intr_on();
        reg_t saved[IRQ_SAVE_DEPTH];
        for (unsigned i = 0; i < IRQ_SAVE_DEPTH; ++i) {
            saved[i] = irq_save();
            CHECK(!intr_get() && saved[i] == (i == 0 && enabled ? SSTATUS_SIE : 0));
        }
        for (unsigned i = IRQ_SAVE_DEPTH; i; --i) irq_restore(saved[i - 1]);
        CHECK(intr_get() == (int)enabled);
        intr_off();
    }
    /* Change another writable status bit AFTER save: restore must preserve
     * the new value, not write a stale whole sstatus value. */
    const reg_t sum = 1UL << 18;
    reg_t old_sum = r_sstatus() & sum;
    reg_t saved = irq_save();
    asm volatile("csrs sstatus, %0" :: "r"(sum) : "memory");
    reg_t expected = r_sstatus() & ~SSTATUS_SIE;
    irq_restore(saved);
    CHECK((r_sstatus() & ~SSTATUS_SIE) == expected);
    if (!old_sum) asm volatile("csrc sstatus, %0" :: "r"(sum) : "memory");
    clean_thread(current_thread());

    ProcessControlBlock *p = test_process();
    for (unsigned n = 1; n <= 3; ++n) CHECK(selftest_thread(p, switching, n));
    test_reap(p);
    CHECK(continued == 3);

    /* Interrupt a thread with an outstanding save; the handler's two saves
     * must not touch the interrupted thread's stack. */
    saved = irq_save();
    test_tick_action = nested_irq;
    sbi_set_timer(r_mtime() + 10000);
    intr_on();
    while (!events) asm volatile("wfi" ::: "memory");
    intr_off();
    irq_restore(saved);
    clean_thread(current_thread());
    CHECK(events == 1);

    saved = irq_save();
    test_idle_action = balanced_idle;
    test_tick_action = nested_irq;
    sleep_on(&queue);
    CHECK(!intr_get() && events == 2 && test_idle_count);
    irq_restore(saved);
    clean_thread(current_thread());

    for (unsigned cycle = 0; cycle < 16; ++cycle) {
        u64 pages = selftest_free_pages();
        p = test_process();
        TaskControlBlock *ready = selftest_thread(p, abandoned, 0);
        TaskControlBlock *blocked = selftest_thread(p, abandoned, 1);
        CHECK(ready && blocked && selftest_thread(p, terminate, 0));
        /* Control keeps its own outstanding save throughout termination. */
        if (cycle & 1) intr_on();
        saved = irq_save();
        schedule();
        while (!p->zombie) schedule();
        CHECK(!intr_get() && p->zombie);
        CHECK(ready->task_state == Zombie && blocked->task_state == Zombie);
        CHECK(list_empty(&queue.head) && !blocked->wait_entry);
        clean_thread(ready);
        clean_thread(blocked);
#if TIMEROS_IRQ_DEBUG
        CHECK(current_thread()->irq_state.depth == 1);
#endif
        irq_restore(saved);
        CHECK(intr_get() == (int)(cycle & 1));
        intr_off();
        test_reap(p);
        CHECK(selftest_free_pages() == pages);
    }
    printk("IRQ_CHECKS_PASS debug=%d\n", TIMEROS_IRQ_DEBUG);
    return 0;
}
