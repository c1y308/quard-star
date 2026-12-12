#include "selftest.h"

static Device *serial[2], *block;
static unsigned context_hits, fake_reads, fake_writes, done, round_number;
static int context_token;
static u8 uart0_lcr;
static WaitQueue finished;
static TaskControlBlock *readers[2];
static u8 sector_data[DEVICE_SECTOR_SIZE];

static void context_handler(unsigned irq, void *context)
{
    CHECK(in_hard_interrupt() && !intr_get());
    CHECK(irq == 65 && context == &context_token);
    ++context_hits;
}
static int fake_init(Device *dev)
{
    CHECK(dev->state == DEVICE_INITIALIZING && !selftest_irq_enabled(dev->resource->irq));
    dev->private = &context_token;
    dev->sectors = 1024;
    return 0;
}
static void fake_start(Device *dev)
{
    CHECK(dev->state == DEVICE_READY && !selftest_irq_enabled(dev->resource->irq));
}
static void unused_irq(unsigned irq, void *ctx) { (void)irq; (void)ctx; }
static int fail_init(Device *dev) { CHECK(dev->state == DEVICE_INITIALIZING); return DEV_EIO; }
static int fake_read(Device *dev, u64 sector, void *buf)
{
    CHECK(dev->private == &context_token && sector < 1024);
    memset(buf, 0xa5, DEVICE_SECTOR_SIZE);
    ++fake_reads;
    return 0;
}
static int fake_write(Device *dev, u64 sector, const void *buf)
{
    CHECK(dev->private == &context_token && sector < 1024 && *(const u8 *)buf == 0xa5);
    ++fake_writes;
    return 0;
}
static const Driver fake_char_driver = {
    .type = DEVICE_CHAR, .init = fake_init, .start = fake_start, .irq = unused_irq,
};
static const Driver failed_driver = {
    .type = DEVICE_CHAR, .init = fail_init, .start = fake_start, .irq = unused_irq,
};
static const Driver fake_block_driver = {
    .type = DEVICE_BLOCK, .init = fake_init, .start = fake_start, .irq = unused_irq,
    .read_sector = fake_read, .write_sector = fake_write,
};
static const BoardResource fake_resources[] = {
    {"no-ops", DEVICE_CHAR, 0x10001000, 8, 66, 0, -1, false},
    {"failed", DEVICE_CHAR, 0x10001000, 8, 67, 0, -1, false},
    {"mock-block", DEVICE_BLOCK, 0x10100000, 0x1000, 68, 0, 7, false},
};
static Device fake_devices[] = {
    {.resource = &fake_resources[0], .driver = &fake_char_driver},
    {.resource = &fake_resources[1], .driver = &failed_driver},
    {.resource = &fake_resources[2], .driver = &fake_block_driver},
};

void selftest_device_setup(void)
{
    uart0_lcr = *(volatile u8 *)(board_console()->resource->base + 3);
    if (SELFTEST_CASE == 4) test_device_fail_name = "uart1";
    if (SELFTEST_CASE == 5) test_device_fail_name = "uart0";
    if (SELFTEST_CASE == 6) test_device_fail_name = "virtio0";
}

static void clean_disk(void)
{
    SelftestDiskState s = selftest_disk_state();
    CHECK(s.active_head == -1 && !s.pending && !s.data && s.free_desc == NUM);
    CHECK(s.submissions == s.completions && !selftest_disk_mutex()->held);
    CHECK(!selftest_disk_mutex()->owner && list_empty(&selftest_disk_mutex()->queue.head));
    CHECK(list_empty(&selftest_disk_queue()->head));
}

static void request_errors(void)
{
    for (unsigned enabled = 0; enabled < 2; ++enabled) {
        if (enabled) intr_on();
        CHECK(block_device_write(block, 32, sector_data) == 0);
        CHECK(intr_get() == (int)enabled);
        test_disk_status_error = true;
        CHECK(block_device_read(block, 32, sector_data) == DEV_EIO);
        CHECK(intr_get() == (int)enabled && !test_disk_status_error);
        intr_off();
        clean_disk();
        if (enabled) intr_on();
        test_disk_status_error = true;
        CHECK(block_device_write(block, 32, sector_data) == DEV_EIO);
        CHECK(intr_get() == (int)enabled);
        CHECK(block_device_read(block, 32, sector_data) == 0);
        CHECK(intr_get() == (int)enabled);
        intr_off();
        clean_disk();
    }
}

void suite_early(void)
{
    wait_queue_init(&finished);
    CHECK(device_find("uart0", &serial[0]) == 0);
    CHECK(device_find("uart1", &serial[1]) == 0);
    CHECK(block_device_find(ROOT_BLOCK_DEVICE, &block) == 0);
    CHECK(block == test_device("virtio0") && block->sectors > 0);
    CHECK(serial[0]->driver == serial[1]->driver && serial[0]->private != serial[1]->private);
    CHECK(*(volatile u8 *)(board_console()->resource->base + 3) == uart0_lcr);
    if (serial[1]->state == DEVICE_READY) {
        volatile u8 *regs = (volatile u8 *)serial[1]->resource->base;
        CHECK(regs[3] == 3 && regs[1] == 1);
        regs[3] = 0x83;
        CHECK(regs[0] == 2 && regs[1] == 0);
        regs[3] = 3;
    }
    if (SELFTEST_CASE == 9) (void)char_device_write(serial[1], "x", 1);
    if (SELFTEST_CASE != 0 && SELFTEST_CASE != 3) return;
    if (SELFTEST_CASE == 3) {
        CHECK(device_register(&fake_devices[2]) == 0);
        CHECK(device_initialize(&fake_devices[2]) == 0);
        request_errors(); /* Boot path, including normal errors and recovery. */
        return;
    }
    Device *out = block;
    CHECK(device_find("missing", &out) == DEV_ENODEV && !out);
    CHECK(device_find(0, &out) == DEV_EINVAL && !out);
    CHECK(device_find("", &out) == DEV_EINVAL && !out);
    CHECK(device_find("uart0", 0) == DEV_EINVAL);
    CHECK(block_device_find(-1, &out) == DEV_EINVAL && !out);
    CHECK(block_device_find(99, &out) == DEV_ENODEV && !out);
    CHECK(device_register(0) == DEV_EINVAL);
    CHECK(device_register(serial[0]) == DEV_EEXIST && serial[0]->state == DEVICE_READY);
    static Device duplicate;
    duplicate = *serial[0];
    CHECK(device_register(&duplicate) == DEV_EEXIST);
    duplicate = *block;
    static BoardResource duplicate_resource;
    duplicate_resource = *block->resource;
    duplicate_resource.name = "duplicate-disk-number";
    duplicate.resource = &duplicate_resource;
    CHECK(device_register(&duplicate) == DEV_EEXIST);
    duplicate_resource.name = "";
    CHECK(device_register(&duplicate) == DEV_EINVAL);
    duplicate_resource.name = "invalid-resource";
    duplicate_resource.size = 0;
    CHECK(device_register(&duplicate) == DEV_EINVAL);
    duplicate_resource.size = 0x1000;
    duplicate_resource.base = (reg_t)-8;
    CHECK(device_register(&duplicate) == DEV_EINVAL);
    CHECK(device_initialize(&duplicate) == DEV_ENODEV);
    for (unsigned i = 0; i < 2; ++i) CHECK(device_register(&fake_devices[i]) == 0);
    CHECK(char_device_read(&fake_devices[0], sector_data, 1) == DEV_ENOTREADY);
    CHECK(device_initialize(&fake_devices[0]) == 0);
    CHECK(device_initialize(&fake_devices[0]) == DEV_EEXIST);
    CHECK(device_initialize(&fake_devices[1]) == DEV_EIO);
    CHECK(device_find("failed", &out) == 0 && out == &fake_devices[1]);
    CHECK(out->state == DEVICE_FAILED && out->init_error == DEV_EIO && !selftest_irq_enabled(67));
    CHECK(char_device_read(out, sector_data, 1) == DEV_ENOTREADY);
    CHECK(irq_register(0, context_handler, &context_token) == DEV_EINVAL);
    CHECK(irq_register(BOARD_IRQ_SOURCES, context_handler, &context_token) == DEV_EINVAL);
    CHECK(irq_register(65, 0, 0) == DEV_EINVAL);
    CHECK(irq_enable(65) == DEV_ENODEV && !selftest_irq_enabled(65));
    CHECK(irq_register(65, context_handler, &context_token) == 0);
    CHECK(!selftest_irq_enabled(65));
    CHECK(irq_register(65, unused_irq, 0) == DEV_EEXIST);
    CHECK(irq_enable(65) == 0 && selftest_irq_enabled(65));
    CHECK(irq_enable(0) == DEV_EINVAL && irq_enable(BOARD_IRQ_SOURCES) == DEV_EINVAL);
    CHECK(irq_register(126, unused_irq, 0) == 0 && irq_enable(126) == 0);
    CHECK(selftest_irq_enabled(126));
    CHECK(selftest_irq_enabled(1) && selftest_irq_enabled(10) && selftest_irq_enabled(11));
}

static void context_irq(void) { selftest_irq_claim(65); test_tick_action = 0; }
static void bad_irq_read(void) { (void)char_device_read(serial[1], sector_data, 1); }
static void completed_unknown(unsigned id)
{
    CHECK(id == 11);
    printk("IRQ_COMPLETE_BEFORE_PANIC_PASS id=%d\n", id);
}
static void input_ready(void)
{
    CHECK(readers[0]->task_state == Blocked && readers[1]->task_state == Blocked);
    CHECK(readers[0]->wait_queue == selftest_uart_queue_at(0));
    CHECK(readers[1]->wait_queue == selftest_uart_queue_at(1));
    test_idle_action = 0;
    printk("DEVICE_INPUT_READY round=%d\n", round_number);
}
static int real_reader(u64 index)
{
    u8 byte;
    if (index) intr_on();
    CHECK(char_device_read(serial[index], &byte, 7) == 1);
    CHECK(intr_get() == (int)index);
    intr_off();
    CHECK(byte == (index ? 'a' : 'A') + round_number);
    const char tx0[] = "UART0_TX:\0\xff\nEND0\n";
    const char tx1[] = "UART1_TX:\0\xff\nEND1\n";
    const char *tx = index ? tx1 : tx0;
    if (index) {
        CHECK(readers[0]->task_state == Blocked && !selftest_uart_buffered_at(0));
        printk("DEVICE_UART1_ONLY round=%d\n", round_number);
        intr_on();
    }
    CHECK(char_device_write(serial[index], tx, sizeof(tx0) - 1) == sizeof(tx0) - 1);
    CHECK(intr_get() == (int)index);
    intr_off();
    ++done;
    wake_one(&finished);
    return 0;
}

static int isolated_reader(u64 index)
{
    u8 byte;
    long n = char_device_read(serial[index], &byte, 1);
    if (n < 0) CHECK(n == DEV_ECANCELLED && current_thread()->exit_requested);
    else { CHECK(n == 1 && byte == 0x42); ++done; }
    return 0;
}

int suite_main(u64 unused)
{
    (void)unused;
    if (SELFTEST_CASE == 0) {
        CHECK(char_device_read(&fake_devices[0], sector_data, 1) == DEV_ENOTSUP);
        CHECK(char_device_write(&fake_devices[0], sector_data, 1) == DEV_ENOTSUP);
        CHECK(char_device_read(block, sector_data, 1) == DEV_EINVAL);
        CHECK(block_device_read(serial[0], 0, sector_data) == DEV_EINVAL);
        CHECK(char_device_read(serial[0], 0, 1) == DEV_EINVAL);
        CHECK(char_device_write(serial[0], 0, 1) == DEV_EINVAL);
        CHECK(char_device_write(serial[0], sector_data, (size_t)-1) == DEV_EINVAL);
        CHECK(char_device_read(serial[0], 0, 0) == 0 && char_device_write(serial[1], 0, 0) == 0);
        unsigned before = selftest_disk_state().submissions;
        CHECK(block_device_read(block, block->sectors, sector_data) == DEV_EINVAL);
        CHECK(block_device_write(block, (u64)-1, sector_data) == DEV_EINVAL);
        CHECK(block_device_read(block, 0, 0) == DEV_EINVAL);
        CHECK(before == selftest_disk_state().submissions);
        test_tick_action = context_irq;
        sbi_set_timer(r_mtime() + 10000);
        intr_on();
        while (!context_hits) asm volatile("nop" ::: "memory");
        intr_off();
        CHECK(context_hits == 1);
        printk("DEVICE_REGISTRY_IRQ_PASS\n");
        return 0;
    }
    if (SELFTEST_CASE == 1) {
        for (round_number = 0; round_number < 8; ++round_number) {
            u64 pages = selftest_free_pages();
            ProcessControlBlock *p = test_process();
            done = 0;
            for (unsigned i = 0; i < 2; ++i) CHECK((readers[i] = selftest_thread(p, real_reader, i)));
            test_idle_action = input_ready;
            while (done != 2) sleep_on(&finished);
            test_reap(p);
            CHECK(selftest_free_pages() == pages);
            for (unsigned i = 0; i < 2; ++i)
                CHECK(!selftest_uart_buffered_at(i) && list_empty(&selftest_uart_queue_at(i)->head));
        }
        CHECK(!test_irq_count);
        printk("DEVICE_REAL_DUAL_UART_PASS rounds=8\n");
        return 0;
    }
    if (SELFTEST_CASE == 2) {
        for (unsigned index = 0; index < 2; ++index) {
            for (unsigned j = 0; j < 273; ++j) selftest_uart_receive_at(index, j);
            CHECK(uart_rx_dropped(serial[index]) == 17);
            CHECK(selftest_uart_buffered_at(1 - index) == 0);
            for (unsigned j = 0; j < 128; ++j) {
                u8 byte;
                CHECK(char_device_read(serial[index], &byte, 1) == 1 && byte == (u8)j);
                selftest_uart_receive_at(index, j ^ 0xa5);
            }
            for (unsigned j = 128; j < 384; ++j) {
                u8 byte;
                CHECK(char_device_read(serial[index], &byte, 1) == 1);
                CHECK(byte == (u8)(j < 256 ? j : ((j - 256) ^ 0xa5)));
            }
        }
        for (unsigned cycle = 0; cycle < 24; ++cycle) {
            u64 pages = selftest_free_pages();
            ProcessControlBlock *p[2];
            for (unsigned i = 0; i < 2; ++i) {
                p[i] = test_process();
                CHECK((readers[i] = selftest_thread(p[i], isolated_reader, i)));
            }
            schedule();
            CHECK(readers[0]->task_state == Blocked && readers[1]->task_state == Blocked);
            wake_one(selftest_uart_queue_at(1));
            schedule();
            CHECK(readers[1]->task_state == Blocked && !done);
            volatile unsigned progress = 0;
            for (unsigned i = 0; i < 10000; ++i) ++progress;
            CHECK(progress == 10000);
            unsigned live = cycle & 1, dying = 1 - live;
            selftest_uart_receive_at(live, 0x42);
            CHECK(readers[live]->task_state == Ready && readers[dying]->task_state == Blocked);
            selftest_request_exit(p[dying], 44);
            test_reap(p[dying]); test_reap(p[live]);
            CHECK(done == 1);
            done = 0;
            for (unsigned i = 0; i < 2; ++i)
                CHECK(list_empty(&selftest_uart_queue_at(i)->head) && !selftest_uart_buffered_at(i));
            CHECK(selftest_free_pages() == pages);
        }
        /* Two readers on each instance: cancelling an already-ready reader
         * passes its byte to the other process without another input IRQ. */
        for (unsigned index = 0; index < 2; ++index) {
            u64 pages = selftest_free_pages();
            ProcessControlBlock *dying = test_process(), *live = test_process();
            TaskControlBlock *a = selftest_thread(dying, isolated_reader, index);
            TaskControlBlock *b = selftest_thread(live, isolated_reader, index);
            CHECK(a && b);
            schedule();
            CHECK(a->task_state == Blocked && b->task_state == Blocked);
            selftest_uart_receive_at(index, 0x42);
            CHECK(a->task_state == Ready && b->task_state == Blocked);
            selftest_request_exit(dying, 45);
            test_reap(dying); test_reap(live);
            CHECK(done == 1 && list_empty(&selftest_uart_queue_at(index)->head));
            CHECK(!selftest_uart_buffered_at(index) && selftest_free_pages() == pages);
            done = 0;
        }
        printk("DEVICE_UART_STATE_CANCEL_PASS cycles=24 handoffs=2\n");
        return 0;
    }
    if (SELFTEST_CASE == 3) {
        request_errors();
        unsigned before = selftest_disk_state().submissions;
        fs_lock();
        struct buf *fake = bread(7, 200), *real = bread(ROOT_BLOCK_DEVICE, 200);
        CHECK(fake != real && (u8)fake->data[0] == 0xa5 && real->data[0] == 0);
        CHECK(fake_reads == 1 && selftest_disk_state().submissions == before + 1);
        bwrite(fake);
        CHECK(fake_writes == 1 && selftest_disk_state().submissions == before + 1);
        brelse(fake); brelse(real);
        fake = bread(7, 200); real = bread(ROOT_BLOCK_DEVICE, 200);
        CHECK(fake_reads == 1 && selftest_disk_state().submissions == before + 1);
        brelse(fake); brelse(real);
        fs_unlock();
        clean_disk();
        printk("DEVICE_BLOCK_ERROR_RECOVERY_ROUTING_PASS\n");
        return 0;
    }
    if (SELFTEST_CASE == 4) {
        CHECK(serial[1]->state == DEVICE_FAILED && serial[1]->init_error == DEV_EIO);
        CHECK(!selftest_irq_enabled(11) && selftest_irq_enabled(10) && selftest_irq_enabled(1));
        CHECK(char_device_read(serial[1], sector_data, 1) == DEV_ENOTREADY);
        selftest_uart_receive('x');
        CHECK(char_device_read(serial[0], sector_data, 1) == 1 && sector_data[0] == 'x');
        fs_init();
        fs_lock();
        CHECK(fs_instance()->super.total_blocks > 0);
        fs_unlock();
        printk("DEVICE_OPTIONAL_ABSENT_PASS\n");
        return 0;
    }
    if (SELFTEST_CASE == 7) {
        selftest_irq_drop_handler(11);
        test_irq_complete_action = completed_unknown;
        printk("DEVICE_UNKNOWN_IRQ_READY\n");
        (void)char_device_read(serial[1], sector_data, 1);
    }
    if (SELFTEST_CASE == 8) {
        test_tick_action = bad_irq_read;
        sbi_set_timer(r_mtime() + 10000);
        intr_on();
        for (;;) asm volatile("wfi" ::: "memory");
    }
    if (SELFTEST_CASE == 10 || SELFTEST_CASE == 11) {
        fs_lock();
        test_disk_status_error = SELFTEST_CASE == 10;
        (void)bread(SELFTEST_CASE == 10 ? ROOT_BLOCK_DEVICE : 333, 200);
    }
    if (SELFTEST_CASE == 12) {
        fs_lock();
        struct buf *b = bread(ROOT_BLOCK_DEVICE, 200);
        test_disk_status_error = true;
        bwrite(b);
    }
    if (SELFTEST_CASE == 13) {
        test_disk_invalid_id = true;
        (void)block_device_read(block, 8, sector_data);
    }
    CHECK(false);
    return 1;
}
