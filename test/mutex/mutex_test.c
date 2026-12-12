#include "selftest.h"

static SleepMutex lock, second, third, uninitialized;
static unsigned shared, inside, acquired, witnessed_block;
static ProcessControlBlock *preflight_process;
static TaskControlBlock *preflight_first, *preflight_waiter;
static u64 preflight_pages;

static void verify_preflight(void)
{
    test_assert_action = 0;
    CHECK(preflight_process->used && !preflight_process->zombie);
    CHECK(preflight_process->live_threads == (SELFTEST_CASE == 14 ? 3 : 1));
    CHECK(preflight_first->task_state == (SELFTEST_CASE == 14 ? Blocked : Zombie));
    CHECK(preflight_first->process == preflight_process && preflight_first->kstack_paddr);
    if (preflight_waiter) {
        CHECK(preflight_waiter->task_state == Blocked);
        CHECK(preflight_waiter->wait_queue == &second.queue && preflight_waiter->wait_entry);
        CHECK(list_entry(second.queue.head.next, WaitEntry, list)->thread == preflight_waiter);
    }
    CHECK(lock.held && lock.owner && lock.owner->held_count == 1);
    CHECK(selftest_free_pages() == preflight_pages);
    printk("PREFLIGHT_UNCHANGED_PASS\n");
}

static void empty_records(TaskControlBlock *t)
{
    CHECK(!t->held_count);
    for (unsigned i = 0; i < MAX_HELD_LOCKS; ++i) CHECK(!t->held_locks[i]);
}

static int contender(u64 n)
{
    empty_records(current_thread());
    for (unsigned i = 0; i < 32; ++i) {
        if (n & 1) intr_on();
        mutex_lock(&lock);
        CHECK(intr_get() == (int)(n & 1));
        CHECK(lock.owner == current_thread() && lock.held);
        CHECK(current_thread()->held_count == 1);
        CHECK(!inside);
        ++inside;
        unsigned old = shared;
        schedule(); /* Lock stays owned even though its holder yields. */
        CHECK(intr_get() == (int)(n & 1));
        CHECK(inside == 1 && shared == old);
        if (!list_empty(&lock.queue.head)) {
            TaskControlBlock *waiter = list_entry(lock.queue.head.next, WaitEntry, list)->thread;
            CHECK(waiter != current_thread() && waiter->task_state == Blocked);
            ++witnessed_block;
        }
        shared = old + 1;
        --inside;
        mutex_unlock(&lock);
        CHECK(intr_get() == (int)(n & 1));
        empty_records(current_thread());
        intr_off();
        schedule();
    }
    return 0;
}

static int one_waiter(u64 unused)
{
    if (unused) intr_on();
    if (mutex_lock_interruptible(&lock) < 0) {
        CHECK(current_thread()->exit_requested);
        return 0;
    }
    ++acquired;
    mutex_unlock(&lock);
    return 0;
}

static int kill_waiter(u64 unused)
{
    (void)unused;
    CHECK(lock.owner->process->pid == 0);
    CHECK(!list_empty(&lock.queue.head));
    exit_current_and_run_next(42);
    return 1;
}

static int own_then_yield(u64 unused)
{
    (void)unused;
    mutex_lock(&lock);
    schedule();
    CHECK(SELFTEST_CASE == 14 && current_thread()->exit_requested);
    mutex_unlock(&lock);
    return 0;
}

static int exit_with_sibling_owner(u64 unused)
{
    (void)unused;
    CHECK(lock.owner && lock.owner != current_thread());
    exit_current_and_run_next(1);
    return 1;
}

static int wrong_owner(u64 unused)
{
    (void)unused;
    mutex_unlock(&lock);
    return 1;
}

static int exit_holding(u64 unused)
{
    (void)unused;
    mutex_lock(&lock);
    return 0;
}

static int innocent(u64 unused) { (void)unused; return 0; }
static int preflight_blocked(u64 unused)
{
    (void)unused;
    /* Wait on a separate queue: whole-exit must not unlink this earlier TCB
     * before discovering that a later sibling still owns a mutex. */
    CHECK(sleep_on_interruptible(&second.queue) == -1);
    return 0;
}
static void irq_lock(void) { mutex_lock(&lock); }
static void irq_unlock(void) { mutex_unlock(&lock); }

void suite_early(void)
{
    mutex_init(&lock);
    mutex_init(&second);
    mutex_init(&third);
    if (SELFTEST_CASE == 9) mutex_lock(&lock);
    if (SELFTEST_CASE == 10) mutex_unlock(&lock);
}

int suite_main(u64 unused)
{
    (void)unused;
    if (SELFTEST_CASE == 1) mutex_lock(0);
    if (SELFTEST_CASE == 2) mutex_lock(&uninitialized);
    if (SELFTEST_CASE == 3) { mutex_lock(&lock); mutex_lock(&lock); }
    if (SELFTEST_CASE == 4) {
        mutex_lock(&lock); mutex_lock(&second); mutex_lock(&third);
    }
    if (SELFTEST_CASE == 5) {
        mutex_lock(&lock); mutex_lock(&second); mutex_unlock(&lock);
    }
    if (SELFTEST_CASE == 6) {
        mutex_lock(&lock);
        ProcessControlBlock *p = test_process();
        CHECK(selftest_thread(p, wrong_owner, 0));
        schedule();
        CHECK(0);
    }
    if (SELFTEST_CASE == 7) {
        mutex_lock(&lock); mutex_unlock(&lock); mutex_unlock(&lock);
    }
    if (SELFTEST_CASE == 8) mutex_unlock(&lock);
    if (SELFTEST_CASE == 11 || SELFTEST_CASE == 12) {
        test_tick_action = SELFTEST_CASE == 11 ? irq_lock : irq_unlock;
        sbi_set_timer(r_mtime() + 10000);
        intr_on();
        for (;;) asm volatile("wfi" ::: "memory");
    }
    if (SELFTEST_CASE == 13) {
        ProcessControlBlock *p = test_process();
        CHECK(selftest_thread(p, exit_holding, 0));
        test_reap(p);
        CHECK(0);
    }
    if (SELFTEST_CASE == 14) {
        ProcessControlBlock *p = test_process();
        preflight_process = p;
        TaskControlBlock *first = selftest_thread(p, preflight_blocked, 0);
        preflight_first = preflight_waiter = first;
        CHECK(first && selftest_thread(p, own_then_yield, 0));
        CHECK(selftest_thread(p, exit_with_sibling_owner, 0));
        test_reap(p);
        CHECK(!lock.held && list_empty(&second.queue.head));
        printk("MUTEX_COOPERATIVE_EXIT_PASS\n");
        return 0;
    }
    if (SELFTEST_CASE == 15) {
        ProcessControlBlock *p = test_process();
        preflight_process = p;
        TaskControlBlock *first = selftest_thread(p, innocent, 0);
        preflight_first = first;
        CHECK(first && selftest_thread(p, own_then_yield, 0));
        schedule();
        CHECK(first->task_state == Zombie && p->live_threads == 1);
        preflight_pages = selftest_free_pages();
        test_assert_action = verify_preflight;
        freeproc(p); /* Must preflight every target before freeing first. */
        CHECK(0);
    }
    CHECK(SELFTEST_CASE == 0);

    for (unsigned enabled = 0; enabled < 2; ++enabled) {
        if (enabled) intr_on();
        mutex_lock(&lock);
        CHECK(intr_get() == (int)enabled);
        mutex_lock(&second);
        CHECK(intr_get() == (int)enabled && current_thread()->held_count == 2);
        CHECK(current_thread()->held_locks[0] == &lock);
        CHECK(current_thread()->held_locks[1] == &second);
        mutex_unlock(&second);
        CHECK(intr_get() == (int)enabled && !current_thread()->held_locks[1]);
        mutex_unlock(&lock);
        CHECK(intr_get() == (int)enabled && !lock.held && !lock.owner);
        empty_records(current_thread());
        intr_off();
    }

    ProcessControlBlock *p = test_process();
    for (unsigned i = 0; i < 4; ++i) CHECK(selftest_thread(p, contender, i));
    test_reap(p);
    CHECK(shared == 128 && !inside && witnessed_block);
    CHECK(list_empty(&lock.queue.head) && !lock.held && !lock.owner);

    /* Deliberate spurious wake: lock remains held, so worker rechecks and
     * blocks again. Unlock only marks Ready, without running it. */
    mutex_lock(&lock);
    p = test_process();
    TaskControlBlock *t = selftest_thread(p, one_waiter, 0);
    CHECK(t);
    schedule();
    CHECK(t->task_state == Blocked && !acquired);
    wake_one(&lock.queue);
    CHECK(t->task_state == Ready && !acquired);
    schedule();
    CHECK(t->task_state == Blocked && !acquired && lock.owner == current_thread());
    mutex_unlock(&lock);
    CHECK(t->task_state == Ready && !acquired && list_empty(&lock.queue.head));
    test_reap(p);
    CHECK(acquired == 1);

    /* Entire work process exits while one sibling sleeps in mutex_lock.
     * PID 0 owns the lock, so no target owns a lock. Metadata is canceled
     * before freeing the waiter's stack; the controller's SIE is untouched. */
    for (unsigned cycle = 0; cycle < 24; ++cycle) {
        u64 pages = selftest_free_pages();
        mutex_lock(&lock);
        p = test_process();
        t = selftest_thread(p, one_waiter, cycle & 1);
        CHECK(t && selftest_thread(p, kill_waiter, 0));
        empty_records(t);
        schedule();
        while (!p->zombie) schedule();
        CHECK(!intr_get() && p->zombie && p->exit_code == 42);
        CHECK(t->task_state == Zombie && !t->wait_entry && !t->wait_queue);
        CHECK(list_empty(&lock.queue.head) && acquired == 1);
#if TIMEROS_IRQ_DEBUG
        CHECK(!t->irq_state.depth);
#endif
        empty_records(t);
        test_reap(p);
        CHECK(!t->process && t->task_state == UnInit);
        empty_records(t);
        mutex_unlock(&lock);
        CHECK(selftest_free_pages() == pages);
        wake_all(&lock.queue); /* Freed waiter must be unreachable. */
    }
    printk("MUTEX_CHECKS_PASS debug=%d blocked=%d\n", TIMEROS_IRQ_DEBUG, witnessed_block);
    return 0;
}
