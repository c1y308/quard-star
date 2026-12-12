#include "selftest.h"

static WaitQueue finished;
static unsigned done, chunks, chunk_tid[12];
static int shared_fd;
static char verify[6144];
static char private_data[4][1024], private_readback[4][1024];
static const char *names[] = {"fsworker0", "fsworker1", "fsworker2", "fsworker3"};
static TaskControlBlock *modifier;
static unsigned read_windows, modifications, precommits;
static WaitQueue modify_start;
static int modifier_go;
static unsigned stack_fault;

static int equal_bytes(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < n; ++i) if (x[i] != y[i]) return 0;
    return 1;
}

static void finish_job(void) { ++done; wake_one(&finished); }
static void chunk_yield(void)
{
    fs_assert_locked();
    CHECK(current_thread()->held_count == 1 && chunks < 12);
    chunk_tid[chunks++] = current_thread()->tid;
    schedule(); /* Contenders must stay blocked even between 512-byte chunks. */
    fs_assert_locked();
}

static int shared_writer(u64 id)
{
    TaskControlBlock *t = current_thread();
    u64 va = t->ustack - PAGE_SIZE;
    PageTableEntry *pte = find_pte(&current_proc()->pagetable, floor_virts(virt_addr_from_size_t(va)));
    CHECK(pte);
    memset((void *)PTE2PA(pte->bits), 'A' + id, 1536);
    CHECK(__SYSCALL(__NR_write, shared_fd, va, 1536) == 1536);
    finish_job();
    return 0;
}

static int private_writer(u64 id)
{
    char *data = private_data[id], *readback = private_readback[id];
    for (unsigned cycle = 0; cycle < 8; ++cycle) {
        memset(data, (int)(id + cycle * 7), 1024);
        int fd = fs_open(current_proc(), names[id], FS_CREATE | FS_RDWR);
        CHECK(fd >= 3 && fs_write(current_proc(), fd, data, 1024) == 1024);
        CHECK(fs_close(current_proc(), fd) == 0);
        fd = fs_open(current_proc(), names[id], FS_RDONLY);
        CHECK(fd >= 3 && fs_read(current_proc(), fd, readback, 1024) == 1024);
        CHECK(equal_bytes(data, readback, 1024) && fs_close(current_proc(), fd) == 0);
    }
    finish_job();
    return 0;
}

static int abort_precommit(void)
{
    CHECK(!current_thread()->held_count); /* Borrowed trap mapping already exists. */
    ++precommits;
    return 1;
}

static void fail_stack_stage(void)
{
    CHECK(!current_thread()->held_count);
    if (stack_fault == 0) test_alloc_fail_after = 0;
    else test_map_fail_after = stack_fault - 1; /* Stack map, then borrowed trap map. */
}

static void exec_read_window(void)
{
    fs_assert_locked();
    ++read_windows;
    modifier_go = 1;
    wake_one(&modify_start);
    schedule();
    CHECK(modifier->task_state == Blocked && !modifications);
}

static int modify_elf(u64 unused)
{
    (void)unused;
    while (!modifier_go) sleep_on(&modify_start);
    int fd = fs_open(current_proc(), "thread_test", FS_RDWR);
    CHECK(fd >= 3);
    /* The same executable's writer cannot enter until the loading snapshot ends. */
    CHECK(fs_write(current_proc(), fd, "", 0) == 0 && fs_close(current_proc(), fd) == 0);
    ++modifications;
    finish_job();
    return 0;
}

static int exec_failures(u64 unused)
{
    (void)unused;
    ProcessControlBlock *p = current_proc();
    TaskControlBlock *t = current_thread();
    u64 pages = selftest_free_pages(), root = p->pagetable.root_ppn.value;
    u64 old_stack = t->ustack, trap = t->trap_cx_paddr;
    TrapContext old_cx = *(TrapContext *)trap;
    CHECK(exec("does-not-exist") == -1 && exec("badelf") == -1);
    test_exec_precommit_action = abort_precommit;
    for (unsigned stage = 0; stage < 8; ++stage) {
        unsigned before = test_alloc_failure_count;
        test_alloc_fail_after = stage;
        CHECK(exec("thread_test") == -1);
        test_alloc_fail_after = -1;
        CHECK(test_alloc_failure_count == before + 1);
        CHECK(selftest_free_pages() == pages && !t->held_count);
    }
    for (unsigned stage = 0; stage < 4; ++stage) {
        unsigned before = test_map_failure_count;
        test_map_fail_after = stage;
        CHECK(exec("thread_test") == -1);
        test_map_fail_after = -1;
        CHECK(test_map_failure_count == before + 1);
        CHECK(selftest_free_pages() == pages && !t->held_count);
    }
    test_exec_stack_action = fail_stack_stage;
    for (stack_fault = 0; stack_fault < 3; ++stack_fault) {
        unsigned before = test_alloc_failure_count + test_map_failure_count;
        CHECK(exec("thread_test") == -1);
        test_alloc_fail_after = test_map_fail_after = -1;
        CHECK(test_alloc_failure_count + test_map_failure_count == before + 1);
        CHECK(selftest_free_pages() == pages && !t->held_count);
    }
    test_exec_stack_action = 0;
    test_exec_read_action = exec_read_window;
    CHECK(exec("thread_test") == -1 && read_windows && precommits == 1);
    test_exec_read_action = 0;
    test_exec_precommit_action = 0;
    CHECK(p->pagetable.root_ppn.value == root && t->ustack == old_stack);
    CHECK(t->trap_cx_paddr == trap && equal_bytes((void *)trap, &old_cx, sizeof(old_cx)));
    CHECK(selftest_free_pages() == pages && !t->held_count && !t->wait_entry);
    finish_job();
    return 0;
}

static void invalid_fs_lock(void) { fs_lock(); }

void suite_early(void)
{
    wait_queue_init(&finished);
    wait_queue_init(&modify_start);
    if (SELFTEST_CASE != 2) fs_init();
}

int suite_main(u64 unused)
{
    (void)unused;
    if (SELFTEST_CASE == 2) { (void)bread(1, 8); CHECK(0); }
    if (SELFTEST_CASE == 3) { mutex_lock(selftest_disk_mutex()); fs_lock(); CHECK(0); }
    if (SELFTEST_CASE == 4) {
        test_tick_action = invalid_fs_lock;
        sbi_set_timer(r_mtime() + 10000);
        intr_on();
        for (;;) asm volatile("wfi" ::: "memory");
    }
    if (SELFTEST_CASE == 5) {
        test_idle_action = invalid_fs_lock;
        sleep_on(&finished);
        CHECK(0);
    }
    if (SELFTEST_CASE == 6) { fs_lock(); fs_lock(); CHECK(0); }
    if (SELFTEST_CASE == 1) {
        ProcessControlBlock *p = test_process();
        CHECK(selftest_thread(p, exec_failures, 0));
        ProcessControlBlock *other = test_process();
        CHECK((modifier = selftest_thread(other, modify_elf, 0)));
        while (done < 2) sleep_on(&finished);
        test_reap(p);
        test_reap(other);
        CHECK(modifications == 1);
        printk("EXEC_ROLLBACK_PASS alloc=%d map=%d windows=%d\n",
               test_alloc_failure_count, test_map_failure_count, read_windows);
        return 0;
    }
    CHECK(SELFTEST_CASE == 0);
    u64 pages = selftest_free_pages();
    shared_fd = fs_open(current_proc(), "fsshared", FS_CREATE | FS_RDWR);
    CHECK(shared_fd >= 3);
    ProcessControlBlock *p = test_process();
    fs_lock();
    fs_fd_clone_locked(p, current_proc());
    fs_unlock();
    test_fs_chunk_action = chunk_yield;
    for (unsigned i = 0; i < 4; ++i) CHECK(selftest_thread(p, shared_writer, i));
    while (done < 4) sleep_on(&finished);
    test_fs_chunk_action = 0;
    test_reap(p);
    CHECK(chunks == 12 && fs_close(current_proc(), shared_fd) == 0);
    int fd = fs_open(current_proc(), "fsshared", FS_RDONLY);
    CHECK(fd >= 3 && fs_read(current_proc(), fd, verify, sizeof(verify)) == sizeof(verify));
    CHECK(fs_close(current_proc(), fd) == 0);
    unsigned seen = 0;
    for (unsigned group = 0; group < 4; ++group) {
        unsigned tid = chunk_tid[3 * group];
        CHECK(tid < 4 && chunk_tid[3 * group + 1] == tid && chunk_tid[3 * group + 2] == tid);
        seen |= 1U << tid;
        for (unsigned j = 0; j < 1536; ++j) CHECK(verify[group * 1536 + j] == 'A' + (int)tid);
    }
    CHECK(seen == 15);
    p = test_process();
    for (unsigned i = 0; i < 4; ++i) CHECK(selftest_thread(p, private_writer, i));
    while (done < 8) sleep_on(&finished);
    test_reap(p);
    CHECK(selftest_free_pages() == pages);
    printk("FS_SERIALIZATION_PASS chunks=%d workers=4 cycles=8\n", chunks);
    return 0;
}
