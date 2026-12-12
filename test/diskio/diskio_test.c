#include "selftest.h"

static struct buf buffers[4];
static WaitQueue finished;
static unsigned done, pending_windows, idle_events, empty_events;
static ProcessControlBlock *preflight_process;
static TaskControlBlock *preflight_uart, *preflight_owner, *preflight_killer;
static u64 preflight_pages;
static SelftestDiskState preflight_disk;
extern void selftest_trap_probe(reg_t *out);
volatile unsigned selftest_trap_fired;

static void clean_disk(void)
{
    CHECK(!intr_get());
    SelftestDiskState s = selftest_disk_state();
    CHECK(s.active_head == -1 && s.free_desc == NUM);
    CHECK(s.submissions == s.completions);
    CHECK(!selftest_disk_mutex()->held && !selftest_disk_mutex()->owner);
    CHECK(list_empty(&selftest_disk_mutex()->queue.head));
    CHECK(list_empty(&selftest_disk_queue()->head));
}

static void check_submit(void)
{
    CHECK(!intr_get() && selftest_disk_state().pending);
    SelftestDiskState s = selftest_disk_state();
    CHECK(s.active_head >= 0 && s.active_head < NUM && s.free_desc == NUM - 3);
    CHECK(s.submissions == s.completions + 1); /* Maximum one in flight. */
    if (current_thread()) {
        CHECK(selftest_disk_mutex()->owner == current_thread());
        CHECK(current_thread()->held_count == 1 || current_thread()->held_count == 2);
    } else CHECK(!scheduler_is_started() && !selftest_disk_mutex()->held);
}

static void pending_before_wfi(void)
{
    CHECK(!intr_get() && !current_thread() && !scheduler_is_started());
    unsigned completed = selftest_disk_state().completions;
    reg_t pending;
    do { asm volatile("csrr %0, sip" : "=r"(pending)); }
    while (!(pending & SIE_SEIE));
    CHECK(selftest_disk_state().completions == completed);
    ++pending_windows;
    test_disk_boot_wait_action = 0;
}

static void early_complete(void)
{
    check_submit();
    CHECK(!current_thread()->wait_entry);
    intr_on();
    while (selftest_disk_pending()) asm volatile("nop" ::: "memory");
    intr_off();
    CHECK(!current_thread()->wait_entry && list_empty(&selftest_disk_queue()->head));
    test_disk_submit_action = check_submit;
}

static int worker(u64 id)
{
    struct buf *b = &buffers[id];
    b->blockno = 32 + id;
    for (unsigned cycle = 0; cycle < 16; ++cycle) {
        unsigned enabled = cycle ? id & 1 : 0;
        for (unsigned j = 0; j < BSIZE; ++j) b->data[j] = (char)(id * 41 + cycle + j);
        if (enabled) intr_on();
        CHECK(block_device_write(test_device("virtio0"), (b)->blockno, (b)->data) == 0);
        CHECK(intr_get() == (int)enabled);
        intr_off();
        memset(b->data, 0, BSIZE);
        if (enabled) intr_on();
        CHECK(block_device_read(test_device("virtio0"), (b)->blockno, (b)->data) == 0);
        CHECK(intr_get() == (int)enabled);
        intr_off();
        for (unsigned j = 0; j < BSIZE; ++j)
            CHECK((unsigned char)b->data[j] == (unsigned char)(id * 41 + cycle + j));
    }
    ++done;
    wake_one(&finished);
    return 0;
}

static void idle_disk(void)
{
    CHECK(!current_thread() && !intr_get());
    SleepMutex *m = selftest_disk_mutex();
    CHECK(m->held && m->owner->task_state == Blocked);
    CHECK(m->owner->wait_queue == selftest_disk_queue());
    ++idle_events;
    test_idle_action = 0;
}

static int uart_waiter(u64 unused)
{
    (void)unused;
    CHECK(uart0_getchar() == -1 && current_thread()->exit_requested);
    return 0;
}

static int disk_owner(u64 unused)
{
    (void)unused;
    buffers[0].blockno = 8;
    CHECK(block_device_read(test_device("virtio0"), (&buffers[0])->blockno, (&buffers[0])->data) == 0);
    CHECK(current_thread()->exit_requested && !selftest_disk_state().pending && !current_thread()->held_count);
    return 0;
}

static int child_io(u64 unused)
{
    (void)unused;
    buffers[0].blockno = 8;
    CHECK(block_device_read(test_device("virtio0"), (&buffers[0])->blockno, (&buffers[0])->data) == 0);
    return 19;
}

static int exit_with_owner(u64 unused)
{
    (void)unused;
    preflight_pages = selftest_free_pages();
    preflight_disk = selftest_disk_state();
    selftest_request_exit(preflight_process, 7);
    CHECK(preflight_uart->task_state == Ready && preflight_owner->task_state == Blocked);
    CHECK(preflight_owner->wait_queue == selftest_disk_queue() && selftest_disk_state().pending);
    CHECK(preflight_killer->task_state == Running && preflight_process->live_threads == 3);
    CHECK(selftest_disk_state().free_desc == preflight_disk.free_desc);
    CHECK(selftest_free_pages() == preflight_pages && !preflight_process->zombie);
    exit_current_and_run_next(99); /* First exit request wins. */
    return 1;
}

static void irq_disk(void) { CHECK(block_device_read(test_device("virtio0"), (&buffers[0])->blockno, (&buffers[0])->data) == 0); }
static void idle_bad_disk(void) { CHECK(block_device_read(test_device("virtio0"), (&buffers[0])->blockno, (&buffers[0])->data) == 0); }
static void empty_irq(void)
{
    CHECK(in_hard_interrupt());
    unsigned before = selftest_disk_state().completions;
    selftest_disk_empty_irq();
    selftest_disk_empty_irq();
    CHECK(selftest_disk_state().completions == before);
    ++empty_events;
    test_tick_action = 0;
}

static void corrupt_trap_csrs(void)
{
    CHECK(in_hard_interrupt() && !intr_get());
    /* The assembly entry must restore its own CSRs, even when C changes them. */
    asm volatile("csrw sepc, zero\n\tcsrc sstatus, %0" ::
                 "r"((1UL << 18) | SSTATUS_SPP | SSTATUS_SPIE) : "memory");
    selftest_trap_fired = 1;
    test_tick_action = 0;
}

void suite_early(void)
{
    wait_queue_init(&finished);
    test_disk_submit_action = check_submit;
    CHECK(!scheduler_is_started() && !current_thread());
    if (SELFTEST_CASE != 0) return;
    struct buf b = {.blockno = 8};
    for (unsigned enabled = 0; enabled < 2; ++enabled) {
        for (unsigned j = 0; j < BSIZE; ++j) b.data[j] = (char)(j + enabled);
        test_disk_boot_wait_action = pending_before_wfi;
        if (enabled) intr_on();
        CHECK(block_device_write(test_device("virtio0"), (&b)->blockno, (&b)->data) == 0);
        CHECK(intr_get() == (int)enabled);
        intr_off();
        memset(b.data, 0, BSIZE);
        test_disk_boot_wait_action = pending_before_wfi;
        if (enabled) intr_on();
        CHECK(block_device_read(test_device("virtio0"), (&b)->blockno, (&b)->data) == 0);
        CHECK(intr_get() == (int)enabled);
        intr_off();
        for (unsigned j = 0; j < BSIZE; ++j)
            CHECK((unsigned char)b.data[j] == (unsigned char)(j + enabled));
        clean_disk();
    }
    CHECK(pending_windows == 4 && !test_irq_count);
    printk("DISKIO_BOOT_PENDING_PASS windows=%d\n", pending_windows);
}

int suite_main(u64 unused)
{
    (void)unused;
    if (SELFTEST_CASE == 7) {
        for (unsigned enabled = 0; enabled < 2; ++enabled) {
            u64 pages = selftest_free_pages();
            ProcessControlBlock *p = test_process();
            int pid = p->pid;
            CHECK(selftest_thread(p, child_io, 0));
            if (enabled) intr_on();
            CHECK(wait() == pid && intr_get() == (int)enabled);
            intr_off();
            clean_disk();
            CHECK(selftest_free_pages() == pages && !p->used);
        }
        /* The parent now blocks; idle dispatches the real completion IRQ. */
        CHECK(test_idle_count && !test_irq_count);
        CHECK(selftest_disk_state().submissions == 2);
        printk("DISKIO_BLOCKING_WAIT_PASS\n");
        return 0;
    }
    if (SELFTEST_CASE == 3) {
        ProcessControlBlock *p = test_process();
        preflight_process = p;
        CHECK((preflight_uart = selftest_thread(p, uart_waiter, 0)));
        CHECK((preflight_owner = selftest_thread(p, disk_owner, 0)));
        CHECK((preflight_killer = selftest_thread(p, exit_with_owner, 0)));
        int pid = p->pid;
        CHECK(wait() == pid);
        CHECK(!p->used && list_empty(&selftest_uart_queue()->head));
        clean_disk();
        printk("DISKIO_COOPERATIVE_EXIT_PASS\n");
        return 0;
    }
    if (SELFTEST_CASE == 4) {
        test_tick_action = irq_disk;
        sbi_set_timer(r_mtime() + 10000);
        intr_on();
        for (;;) asm volatile("wfi" ::: "memory");
    }
    if (SELFTEST_CASE == 5) {
        test_idle_action = idle_bad_disk;
        sleep_on(&finished);
        CHECK(0);
    }
    if (SELFTEST_CASE == 6) {
        reg_t registers[32];
        test_tick_action = corrupt_trap_csrs;
        sbi_set_timer(r_mtime() + 10000);
        selftest_trap_probe(registers);
        CHECK(!intr_get() && selftest_trap_fired && test_irq_count == 1);
        for (unsigned i = 1; i < 32; ++i) {
            if (i == 2) CHECK(!(registers[i] & 15));
            else CHECK(registers[i] == (i == 5 ? 1 : i));
        }
        CHECK((registers[0] & ((1UL << 18) | SSTATUS_SPIE | SSTATUS_SPP | SSTATUS_SIE)) ==
              ((1UL << 18) | SSTATUS_SPIE));
        printk("TRAP_CSR_REGISTERS_PASS\n");
        return 0;
    }
    if (SELFTEST_CASE == 1) {
        for (unsigned enabled = 0; enabled < 2; ++enabled) {
            test_disk_submit_action = early_complete;
            buffers[0].blockno = 8;
            if (enabled) intr_on();
            CHECK(block_device_read(test_device("virtio0"), (&buffers[0])->blockno, (&buffers[0])->data) == 0);
            CHECK(intr_get() == (int)enabled);
            intr_off();
            clean_disk();
        }
        CHECK(!test_idle_count && !test_irq_count);
        printk("DISKIO_EARLY_COMPLETE_PASS\n");
        return 0;
    }
    if (SELFTEST_CASE == 2) {
        for (unsigned cycle = 0; cycle < 32; ++cycle) {
            unsigned idle_before = test_idle_count;
            buffers[0].blockno = 8;
            test_idle_action = idle_disk;
            CHECK(block_device_read(test_device("virtio0"), (&buffers[0])->blockno, (&buffers[0])->data) == 0);
            CHECK(!intr_get() && test_idle_count > idle_before);
            clean_disk();
        }
        CHECK(idle_events == 32 && !test_irq_count);
        printk("DISKIO_REAL_IDLE_IRQ_PASS requests=%d\n", idle_events);
        return 0;
    }
    CHECK(SELFTEST_CASE == 0);
    u64 pages = selftest_free_pages();
    ProcessControlBlock *p = test_process();
    TaskControlBlock *threads[4];
    for (unsigned i = 0; i < 4; ++i) CHECK((threads[i] = selftest_thread(p, worker, i)));
    schedule();
    CHECK(threads[0]->task_state == Blocked && threads[0]->wait_queue == selftest_disk_queue());
    for (unsigned i = 1; i < 4; ++i)
        CHECK(threads[i]->task_state == Blocked && threads[i]->wait_queue == &selftest_disk_mutex()->queue);
    unsigned submitted = selftest_disk_state().submissions;
    wake_one(selftest_disk_queue());
    schedule();
    CHECK(threads[0]->task_state == Blocked && selftest_disk_state().pending);
    wake_one(&selftest_disk_mutex()->queue);
    schedule();
    CHECK(threads[1]->task_state == Blocked && selftest_disk_state().submissions == submitted);
    volatile unsigned progress = 0;
    for (unsigned i = 0; i < 10000; ++i) ++progress;
    CHECK(progress == 10000 && !done);
    while (done != 4) sleep_on(&finished);
    test_reap(p);
    clean_disk();
    CHECK(selftest_free_pages() == pages);
    CHECK(selftest_disk_state().submissions == 4 + 128);

    /* The real cache miss submits once; a hit must not reach the driver. */
    submitted = selftest_disk_state().submissions;
    fs_lock();
    struct buf *cached = bread(1, 200);
    CHECK(cached->valid && selftest_disk_state().submissions == submitted + 1);
    brelse(cached);
    cached = bread(1, 200);
    CHECK(cached->valid && selftest_disk_state().submissions == submitted + 1);
    brelse(cached);
    clean_disk();
    fs_unlock();
    test_tick_action = empty_irq;
    sbi_set_timer(r_mtime() + 10000);
    intr_on();
    while (!empty_events) asm volatile("nop" ::: "memory");
    intr_off();
    clean_disk();
    CHECK(empty_events == 1 && test_irq_count == 1);
    printk("DISKIO_CHECKS_PASS requests=%d progress=%d free=%d\n",
           selftest_disk_state().submissions, progress, selftest_disk_state().free_desc);
    return 0;
}
