#include "selftest.h"

static WaitQueue children_gate, finished;
static unsigned release_children, waiters_done, cancelled, observed_adoption, boundary_cancel;
static int results[2];
static ProcessControlBlock *parent, *orphan;
static TaskControlBlock *controller, *parent_thread, *disk_thread;
static struct buf disk_buf;

static int child(u64 code)
{
    while (!release_children) sleep_on(&children_gate);
    return code;
}

static int immediate(u64 code) { return code; }

static int parent_waiter(u64 slot)
{
    results[slot] = wait();
    ++waiters_done;
    wake_one(&finished);
    return 0;
}

static int cancel_parent(u64 unused)
{
    (void)unused;
    CHECK(wait() == -1 && current_thread()->exit_requested);
    CHECK(!current_thread()->wait_entry && !current_thread()->wait_interruptible);
    irq_assert_thread_clean(current_thread());
    ++cancelled;
    return 0;
}

static int read_disk(u64 unused)
{
    (void)unused;
    disk_buf.blockno = 8;
    CHECK(block_device_read(test_device("virtio0"), disk_buf.blockno, disk_buf.data) == 0);
    return 0;
}

static void pending_disk_in_idle(void)
{
    CHECK(!current_thread() && !intr_get());
    CHECK(controller->task_state == Blocked && controller->wait_interruptible);
    CHECK(controller->wait_queue == &controller->process->child_exit_wait);
    CHECK(disk_thread->task_state == Blocked && disk_thread->wait_queue == selftest_disk_queue());
    reg_t pending;
    do { asm volatile("csrr %0, sip" : "=r"(pending)); }
    while (!(pending & SIE_SEIE));
    test_idle_action = 0; /* No timer exists to rescue a lost exit wake. */
}

static void adoption_notify(void)
{
    CHECK(current_proc() == parent && !parent->zombie && parent->cleanup_done);
    CHECK(orphan->zombie && orphan->parent == controller->process);
    CHECK(controller->task_state == Ready && !controller->wait_entry);
    ++observed_adoption;
    test_reparent_action = 0;
}

static void cancel_at_boundary(void)
{
    if (current_proc() != parent) return;
    CHECK(!intr_get() && !current_thread()->wait_entry);
    test_wait_before_sleep_action = 0;
    ++boundary_cancel;
    selftest_request_exit(parent, 62);
}

void suite_early(void)
{
    wait_queue_init(&children_gate);
    wait_queue_init(&finished);
    fs_init();
}

int suite_main(u64 unused)
{
    (void)unused;
    controller = current_thread();
    u64 pages = selftest_free_pages();
    if (SELFTEST_CASE == 1) {
        for (unsigned enabled = 0; enabled < 2; ++enabled) {
            ProcessControlBlock *p = test_process();
            CHECK((disk_thread = selftest_thread(p, read_disk, 0)));
            unsigned before = test_idle_count;
            test_idle_action = pending_disk_in_idle;
            int pid = p->pid;
            if (enabled) intr_on();
            CHECK(wait() == pid && intr_get() == (int)enabled);
            intr_off();
            CHECK(test_idle_count > before && !p->used && !selftest_disk_state().pending);
            CHECK(selftest_free_pages() == pages);
        }
        CHECK(!test_irq_count);
        printk("PROCWAIT_REAL_IRQ_PASS sie=0/1\n");
        return 0;
    }
    if (SELFTEST_CASE == 2 || SELFTEST_CASE == 4) {
        parent = test_process(); orphan = test_process();
        orphan->parent = parent;
        CHECK((parent_thread = selftest_thread(parent, cancel_parent, 0)));
        CHECK(selftest_thread(orphan, child, 0));
        int pid = parent->pid, orphan_pid = orphan->pid;
        if (SELFTEST_CASE == 2) {
            schedule();
            CHECK(parent_thread->task_state == Blocked && parent_thread->wait_queue == &parent->child_exit_wait);
            selftest_request_exit(parent, 61);
        } else test_wait_before_sleep_action = cancel_at_boundary;
        CHECK(wait() == pid && cancelled == 1 && orphan->parent == current_proc());
        CHECK(!parent->used && (!boundary_cancel || boundary_cancel == 1));
        release_children = 1;
        wake_all(&children_gate);
        CHECK(wait() == orphan_pid && wait() == -1);
        CHECK(selftest_free_pages() == pages);
        printk("PROCWAIT_CANCEL_PASS boundary=%d\n", boundary_cancel);
        return 0;
    }
    if (SELFTEST_CASE == 3) {
        parent = test_process(); orphan = test_process();
        orphan->parent = parent;
        CHECK((parent_thread = selftest_thread(parent, child, 0)));
        CHECK(selftest_thread(orphan, immediate, 0));
        schedule();
        CHECK(parent_thread->task_state == Blocked && orphan->zombie);
        int pid = parent->pid, orphan_pid = orphan->pid;
        test_reparent_action = adoption_notify;
        release_children = 1;
        wake_all(&children_gate);
        CHECK(wait() == pid && observed_adoption == 1);
        CHECK(wait() == orphan_pid && wait() == -1);
        CHECK(selftest_free_pages() == pages);
        printk("PROCWAIT_ZOMBIE_ADOPTION_PASS\n");
        return 0;
    }
    CHECK(SELFTEST_CASE == 0 && wait() == -1);
    ProcessControlBlock *p = test_process();
    int pid = p->pid;
    CHECK(selftest_thread(p, immediate, 3));
    schedule();
    CHECK(p->zombie && wait() == pid && wait() == -1); /* Exit before wait. */

    for (unsigned child_count = 1; child_count <= 2; ++child_count) {
        waiters_done = release_children = 0;
        TaskControlBlock *a = selftest_thread(current_proc(), parent_waiter, 0);
        TaskControlBlock *b = selftest_thread(current_proc(), parent_waiter, 1);
        CHECK(a && b);
        int tid_a = a->tid, tid_b = b->tid, pids[2];
        for (unsigned i = 0; i < child_count; ++i) {
            p = test_process(); pids[i] = p->pid;
            CHECK(selftest_thread(p, child, 0));
        }
        schedule();
        CHECK(a->task_state == Blocked && b->task_state == Blocked);
        CHECK(waittid(tid_a) == -2 && waittid(tid_b) == -2);
        wake_all(&current_proc()->child_exit_wait); /* Spurious exit notification. */
        schedule();
        CHECK(!waiters_done && a->task_state == Blocked && b->task_state == Blocked);
        release_children = 1;
        wake_all(&children_gate);
        while (waiters_done < 2) sleep_on(&finished);
        CHECK(results[0] != results[1]);
        if (child_count == 1)
            CHECK((results[0] == pids[0] && results[1] == -1) ||
                  (results[1] == pids[0] && results[0] == -1));
        else CHECK((results[0] == pids[0] && results[1] == pids[1]) ||
                   (results[1] == pids[0] && results[0] == pids[1]));
        CHECK(waittid(tid_a) == 0 && waittid(tid_b) == 0);
        CHECK(wait() == -1 && list_empty(&current_proc()->child_exit_wait.head));
        CHECK(selftest_free_pages() == pages);
    }
    printk("PROCWAIT_MULTI_PASS early=1 waiters=2 children=1/2 waittid=-2\n");
    return 0;
}
