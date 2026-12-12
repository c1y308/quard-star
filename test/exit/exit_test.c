#include "selftest.h"

static ProcessControlBlock *target;
static TaskControlBlock *input, *writer, *fs_waiter, *last;
static unsigned cancelled_input, cancelled_lock, complete_write, chunks;
static int shared_fd;
static char verify[1536];
static u64 preflight_pages;
static unsigned exec_cancelled;

static void chunk_finished(void)
{
    fs_assert_locked();
    CHECK(current_thread()->exit_requested && current_thread()->held_count == 1);
    ++chunks;
}

static int read_input(u64 unused)
{
    (void)unused;
    intr_on();
    reg_t outer = irq_save();
    CHECK(uart0_getchar() == -1 && current_thread()->exit_requested);
    CHECK(!intr_get() && !current_thread()->wait_entry);
    irq_restore(outer);
    CHECK(intr_get());
    intr_off();
    ++cancelled_input;
    return 0;
}

static int write_file(u64 unused)
{
    (void)unused;
    TaskControlBlock *t = current_thread();
    u64 va = t->ustack - PAGE_SIZE;
    PageTableEntry *pte = find_pte(&target->pagetable, floor_virts(virt_addr_from_size_t(va)));
    CHECK(pte);
    memset((void *)PTE2PA(pte->bits), 0x5a, 1536);
    CHECK(__SYSCALL(__NR_write, shared_fd, va, 1536) == 1536);
    CHECK(t->exit_requested && !t->held_count && !t->wait_entry);
    ++complete_write;
    return 0;
}

static int wait_fs(u64 unused)
{
    (void)unused;
    CHECK(fs_open(target, "must-not-open", FS_CREATE | FS_RDWR) == -1);
    CHECK(current_thread()->exit_requested && !current_thread()->held_count);
    ++cancelled_lock;
    return 0;
}

static int request_exit(u64 unused)
{
    (void)unused;
    CHECK(input->task_state == Blocked && writer->task_state == Blocked);
    CHECK(input->wait_interruptible && !writer->wait_interruptible);
    CHECK(writer->held_count == 2 && selftest_fs_mutex()->owner == writer);
    CHECK(fs_waiter->task_state == Blocked && fs_waiter->wait_interruptible);
    selftest_request_exit(target, 41);
    selftest_request_exit(target, 99);
    CHECK(target->exit_code == 41 && target->live_threads == 4 && !target->zombie);
    CHECK(writer->task_state == Blocked && input->task_state == Ready && fs_waiter->task_state == Ready);
    CHECK(fs_open(target, "denied", FS_CREATE | FS_RDWR) == -1);
    CHECK(thread_create(0, 0, 0) == -1 && __sys_fork() == -1 && exec("thread_test") == -1);
    CHECK(waittid(writer->tid) == -2);
    exit_current_and_run_next(99);
    return 1;
}

static int nothing(u64 unused) { (void)unused; return 0; }

static void verify_preflight(void)
{
    test_assert_action = 0;
    CHECK(target->used && !target->zombie && !target->cleanup_done && target->live_threads == 1);
    CHECK(last->task_state == Blocked && !last->wait_interruptible && last->kstack_paddr);
    CHECK(last->wait_queue == &selftest_fs_mutex()->queue);
    CHECK(selftest_free_pages() == preflight_pages);
    printk("PREFLIGHT_UNCHANGED_PASS\n");
}

static int cancel_exec(void)
{
    CHECK(!current_thread()->held_count);
    selftest_request_exit(current_proc(), 73);
    return 0; /* The real pending-request branch must perform the rollback. */
}

static int exec_cancel(u64 unused)
{
    (void)unused;
    u64 pages = selftest_free_pages(), root = current_proc()->pagetable.root_ppn.value;
    u64 trap = current_thread()->trap_cx_paddr, stack = current_thread()->ustack;
    test_exec_precommit_action = cancel_exec;
    CHECK(exec("thread_test") == -1);
    test_exec_precommit_action = 0;
    CHECK(current_thread()->exit_requested && !current_thread()->held_count);
    CHECK(selftest_free_pages() == pages && current_proc()->pagetable.root_ppn.value == root);
    CHECK(current_thread()->trap_cx_paddr == trap && current_thread()->ustack == stack);
    ++exec_cancelled;
    return 0;
}

void suite_early(void) { fs_init(); }

int suite_main(u64 unused)
{
    (void)unused;
    u64 pages = selftest_free_pages();
    if (SELFTEST_CASE == 5) {
        for (unsigned phase = 0; phase < 2; ++phase) {
            target = test_process();
            TaskControlBlock *ended = selftest_thread(target, nothing, 0);
            CHECK(ended && selftest_thread(target, read_input, 0));
            schedule();
            CHECK(ended->task_state == Zombie && ended->exit_code == 0 && target->live_threads == 1);
            int first = phase ? 29 : 13, second = phase ? 13 : 29;
            selftest_request_exit(target, first);
            selftest_request_exit(target, second);
            while (!target->zombie) schedule();
            CHECK(target->exit_code == first && ended->exit_code == 0);
            test_reap(target);
            CHECK(selftest_free_pages() == pages);
        }
        printk("EXIT_FIRST_CODE_PASS ended_thread_preserved=1\n");
        return 0;
    }
    if (SELFTEST_CASE == 1 || SELFTEST_CASE == 2) {
        target = test_process();
        CHECK((last = selftest_thread(target, nothing, 0)));
        fs_lock();
        schedule();
        CHECK(last->task_state == Blocked && target->live_threads == 1 && !target->zombie);
        CHECK(!last->wait_interruptible && !last->held_count && !target->cleanup_done);
        selftest_request_exit(target, 71);
        CHECK(last->task_state == Blocked); /* Final close cannot be cancelled. */
        if (SELFTEST_CASE == 2) {
            preflight_pages = selftest_free_pages();
            test_assert_action = verify_preflight;
            freeproc(target);
            CHECK(0);
        }
        fs_unlock();
        while (!target->zombie) schedule();
        CHECK(last->exit_code == 71 && target->exit_code == 71 && target->cleanup_done);
        test_reap(target);
        CHECK(selftest_free_pages() == pages);
        printk("EXIT_FINALIZER_PASS\n");
        return 0;
    }
    if (SELFTEST_CASE == 3) {
        for (unsigned cycle = 0; cycle < 24; ++cycle) {
            target = test_process();
            CHECK(selftest_thread(target, read_input, 0));
            schedule();
            selftest_request_exit(target, 52);
            int pid = target->pid;
            CHECK(wait() == pid && !target->used);
            CHECK(selftest_free_pages() == pages && list_empty(&selftest_uart_queue()->head));
        }
        CHECK(cancelled_input == 24);
        printk("EXIT_REUSE_PASS cycles=24\n");
        return 0;
    }
    if (SELFTEST_CASE == 4) {
        target = test_process();
        CHECK(selftest_thread(target, exec_cancel, 0));
        int pid = target->pid;
        CHECK(wait() == pid && exec_cancelled == 1 && selftest_free_pages() == pages);
        printk("EXIT_EXEC_ROLLBACK_PASS\n");
        return 0;
    }
    CHECK(SELFTEST_CASE == 0);
    shared_fd = fs_open(current_proc(), "exitsafe", FS_CREATE | FS_RDWR);
    CHECK(shared_fd >= 3);
    target = test_process();
    fs_lock();
    fs_fd_clone_locked(target, current_proc());
    fs_unlock();
    CHECK((input = selftest_thread(target, read_input, 0)));
    CHECK((writer = selftest_thread(target, write_file, 0)));
    CHECK((fs_waiter = selftest_thread(target, wait_fs, 0)));
    CHECK(selftest_thread(target, request_exit, 0));
    test_fs_chunk_action = chunk_finished;
    int pid = target->pid;
    CHECK(wait() == pid);
    test_fs_chunk_action = 0;
    CHECK(cancelled_input == 1 && cancelled_lock == 1 && complete_write == 1 && chunks == 3);
    CHECK(!target->used && list_empty(&selftest_uart_queue()->head));
    CHECK(fs_close(current_proc(), shared_fd) == 0);
    int fd = fs_open(current_proc(), "exitsafe", FS_RDONLY);
    CHECK(fd >= 3 && fs_read(current_proc(), fd, verify, sizeof(verify)) == sizeof(verify));
    for (unsigned i = 0; i < sizeof(verify); ++i) CHECK(verify[i] == 0x5a);
    CHECK(fs_close(current_proc(), fd) == 0);
    fs_lock();
    CHECK(!selftest_fs_open_refs() && !selftest_cache_refs());
    fs_unlock();
    SelftestDiskState disk = selftest_disk_state();
    CHECK(disk.free_desc == NUM && disk.active_head == -1 && disk.submissions == disk.completions);
    CHECK(selftest_free_pages() == pages);
    printk("EXIT_IO_DRAIN_PASS chunks=3 first_code=41\n");
    return 0;
}
