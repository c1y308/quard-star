#include "selftest.h"

static WaitQueue queue;
static unsigned workers_done;
static unsigned fired;
static int boundary_mode;

static int waiter(u64 arg)
{
    volatile u64 local = arg + 0xabcdefUL;
    sleep_on(&queue);
    CHECK(!intr_get() && local == arg + 0xabcdefUL);
    ++workers_done;
    return 0;
}

static void release_waiters(void)
{
    CHECK(in_hard_interrupt() && !intr_get());
    CHECK(!current_thread() && !current_proc());
    ++fired;
    wake_all(&queue);
    CHECK(!intr_get());
    test_tick_action = 0;
}

static void arm_in_idle(void)
{
    CHECK(!intr_get() && !current_thread());
    test_idle_action = 0;
    unsigned before = fired;
    u64 deadline = r_mtime() + 10000; /* 1 ms at the board's 10 MHz timebase. */
    sbi_set_timer(deadline);
    if (boundary_mode) {
        /* Inject exactly after the empty check, before WFI. SIE stays zero.
         * Wait for STIP itself, not elapsed time or a later periodic tick. */
        reg_t pending;
        do { asm volatile("csrr %0, sip" : "=r"(pending)); }
        while (!(pending & SIE_STIE));
        CHECK(r_mtime() >= deadline && fired == before);
    }
}

void suite_early(void) { wait_queue_init(&queue); }

int suite_main(u64 unused)
{
    (void)unused;
    for (unsigned phase = 0; phase < 2; ++phase) {
        ProcessControlBlock *p = test_process();
        CHECK(selftest_thread(p, waiter, 1));
        CHECK(selftest_thread(p, waiter, 2));
        schedule(); /* Both workers blocked; controller still running. */
        CHECK(!list_empty(&queue.head));
        unsigned before = test_idle_count;
        boundary_mode = phase;
        test_tick_action = release_waiters;
        test_idle_action = arm_in_idle;
        /* This makes EVERY thread blocked, so an actual idle switch occurs. */
        sleep_on(&queue);
        CHECK(!intr_get() && test_idle_count > before && fired == phase + 1);
        CHECK(current_proc()->pid == 0 && !in_hard_interrupt());
        test_reap(p);
        CHECK(workers_done == 2 * (phase + 1) && list_empty(&queue.head));
    }
    CHECK(test_irq_count == 2); /* No periodic rescue interrupts. */
    printk("IDLE_CHECKS_PASS interrupts=%d idle=%d\n", test_irq_count, test_idle_count);
    return 0;
}
