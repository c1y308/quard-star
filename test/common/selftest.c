#include "selftest.h"

const char *test_device_fail_name;
void (*test_irq_complete_action)(unsigned);
bool test_disk_status_error, test_disk_invalid_id;
void (*test_tick_action)(void);
void (*test_idle_action)(void);
void (*test_assert_action)(void);
unsigned test_irq_count;
unsigned test_idle_count;
void (*test_fs_chunk_action)(void);
int (*test_exec_precommit_action)(void);
void (*test_exec_read_action)(void);
void (*test_exec_stack_action)(void);
void (*test_wait_before_sleep_action)(void);
void (*test_reparent_action)(void);
int test_alloc_fail_after = -1, test_map_fail_after = -1;
unsigned test_alloc_failure_count, test_map_failure_count;
void (*test_disk_submit_action)(void);
void (*test_disk_boot_wait_action)(void);

void selftest_timer_irq(void)
{
    ++test_irq_count;
    /* Tests explicitly arm each event. A later periodic tick must not rescue
     * a missed wakeup in the WFI boundary test. */
    sbi_set_timer(~0UL);
    if (test_tick_action) test_tick_action();
}

void selftest_before_wfi(void)
{
    ++test_idle_count;
    if (test_idle_action) test_idle_action();
}

ProcessControlBlock *test_process(void)
{
    CHECK(!intr_get());
    ProcessControlBlock *p = allocproc();
    CHECK(p && p->pid != 0 && !p->zombie);
    p->parent = current_proc();
    CHECK(p->parent && p->parent->pid == 0);
    CHECK(p->fds[0] && p->fds[1]); /* Initialized, never used for I/O. */
    return p;
}

void test_reap(ProcessControlBlock *p)
{
    CHECK(!intr_get() && current_proc()->pid == 0);
    while (!p->zombie) schedule();
    CHECK(p->live_threads == 0);
    freeproc(p);
    CHECK(!p->used && !p->pagetable.root_ppn.value);
}

static int controller(u64 arg)
{
    CHECK(!intr_get() && current_proc()->pid == 0);
    int result = suite_main(arg);
    CHECK(result == 0);
    irq_assert_current_clean();
    mutex_assert_unheld(current_thread());
    printk("SELFTEST_PASS case=%d\n", SELFTEST_CASE);
    /* The host terminates this firmware after observing the marker. PID 0
     * does not exit, and no test ever continues into the normal boot path. */
    for (;;) asm volatile("wfi" ::: "memory");
    __builtin_unreachable();
}

void selftest_boot(void)
{
    CHECK(!intr_get() && !current_thread());
    sbi_set_timer(~0UL);
    suite_early();
    ProcessControlBlock *p = allocproc();
    CHECK(p && p->pid == 0);
    CHECK(selftest_thread(p, controller, 0));
    run_first_task();
    panic("selftest boot returned");
    __builtin_unreachable();
}
