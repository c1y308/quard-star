#include "selftest.h"

static unsigned done, received[3];
static unsigned input_round;

static int reader(u64 slot)
{
    if (slot & 1) intr_on();
    int ch = uart0_getchar();
    CHECK(intr_get() == (int)(slot & 1));
    intr_off();
    if (ch < 0) { CHECK(current_thread()->exit_requested); return 0; }
    CHECK(slot < 3);
    received[slot] = ch;
    ++done;
    return 0;
}

static int cancel_readers(u64 unused)
{
    (void)unused;
    CHECK(!list_empty(&selftest_uart_queue()->head));
    exit_current_and_run_next(42);
    return 1;
}

static void input_in_idle(void)
{
    CHECK(!current_thread() && scheduler_is_started() && !intr_get());
    CHECK(!list_empty(&selftest_uart_queue()->head));
    test_idle_action = 0;
    printk("UARTIO_INPUT_READY round=%d\n", input_round);
}

static void irq_read(void) { (void)uart0_getchar(); }

void suite_early(void)
{
    CHECK(!scheduler_is_started() && !current_thread());
    CHECK(!uart0_rx_dropped() && !selftest_uart_buffered());
    if (SELFTEST_CASE == 2) (void)uart0_getchar();
}

int suite_main(u64 unused)
{
    (void)unused;
    CHECK(scheduler_is_started());
    if (SELFTEST_CASE == 3) {
        test_tick_action = irq_read;
        sbi_set_timer(r_mtime() + 10000);
        intr_on();
        for (;;) asm volatile("wfi" ::: "memory");
    }
    if (SELFTEST_CASE == 1) {
        for (input_round = 0; input_round < 8; ++input_round) {
            unsigned idle_before = test_idle_count;
            test_idle_action = input_in_idle;
            CHECK(uart0_getchar() == 'Q' + (int)input_round);
            CHECK(!intr_get() && test_idle_count > idle_before);
            CHECK(!selftest_uart_buffered() && list_empty(&selftest_uart_queue()->head));
        }
        CHECK(!test_irq_count); /* Real UART IRQs, no timer rescue. */
        printk("UARTIO_REAL_IRQ_PASS rounds=%d\n", input_round);
        return 0;
    }
    CHECK(SELFTEST_CASE == 0);

    /* Fill, discard newest, consume half, wrap, and drain in byte order. */
    u64 dropped = uart0_rx_dropped();
    for (unsigned i = 0; i < 273; ++i) selftest_uart_receive((unsigned char)i);
    CHECK(selftest_uart_buffered() == 256 && uart0_rx_dropped() == dropped + 17);
    for (unsigned i = 0; i < 128; ++i) CHECK(uart0_getchar() == (int)i);
    for (unsigned i = 0; i < 128; ++i) selftest_uart_receive(i ^ 0xa5);
    for (unsigned i = 128; i < 256; ++i) CHECK(uart0_getchar() == (int)i);
    for (unsigned i = 0; i < 128; ++i) CHECK(uart0_getchar() == (int)(i ^ 0xa5));
    CHECK(!selftest_uart_buffered() && uart0_rx_dropped() == dropped + 17);
    for (unsigned enabled = 0; enabled < 2; ++enabled) {
        selftest_uart_receive(0xff);
        if (enabled) intr_on();
        CHECK(uart0_getchar() == 255);
        CHECK(uart0_rx_dropped() == dropped + 17 && intr_get() == (int)enabled);
        intr_off();
    }
    unsigned char data[8] = {0};
    CHECK(fs_read(current_proc(), 0, data, 0) == 0);
    selftest_uart_receive(0);
    CHECK(fs_read(current_proc(), 0, data, sizeof(data)) == 1 && !data[0]);
    CHECK(!selftest_uart_buffered());

    ProcessControlBlock *p = test_process();
    TaskControlBlock *threads[3];
    for (unsigned i = 0; i < 3; ++i) CHECK((threads[i] = selftest_thread(p, reader, i)));
    schedule();
    for (unsigned i = 0; i < 3; ++i)
        CHECK(threads[i]->task_state == Blocked && threads[i]->wait_queue == selftest_uart_queue());
    wake_one(selftest_uart_queue()); /* False notification must recheck. */
    CHECK(!done && threads[0]->task_state == Ready);
    schedule();
    CHECK(!done && threads[0]->task_state == Blocked);
    volatile unsigned progress = 0;
    for (unsigned i = 0; i < 10000; ++i) ++progress;
    CHECK(progress == 10000 && !done);
    selftest_uart_receive('a');
    selftest_uart_receive('b');
    unsigned ready = 0;
    TaskControlBlock *remaining = 0;
    for (unsigned i = 0; i < 3; ++i) {
        ready += threads[i]->task_state == Ready;
        if (threads[i]->task_state == Blocked) remaining = threads[i];
    }
    CHECK(!done && ready == 2 && remaining);
    schedule();
    CHECK(done == 2 && remaining->task_state == Blocked);
    selftest_uart_receive('c');
    CHECK(done == 2); /* Wakeup does not execute a reader in the producer. */
    test_reap(p);
    CHECK(done == 3);
    unsigned seen = 0;
    for (unsigned i = 0; i < 3; ++i) {
        CHECK(received[i] >= 'a' && received[i] <= 'c');
        seen |= 1U << (received[i] - 'a');
    }
    CHECK(seen == 7 && !selftest_uart_buffered());
    CHECK(list_empty(&selftest_uart_queue()->head));

    for (unsigned cycle = 0; cycle < 24; ++cycle) {
        u64 pages = selftest_free_pages();
        p = test_process();
        TaskControlBlock *t = selftest_thread(p, reader, 1);
        CHECK(t && selftest_thread(p, cancel_readers, 0));
        schedule();
        while (!p->zombie) schedule();
        CHECK(p->zombie && p->exit_code == 42);
        CHECK(t->task_state == Zombie && !t->wait_entry && !t->wait_queue);
        CHECK(list_empty(&selftest_uart_queue()->head) && done == 3);
        test_reap(p);
        CHECK(selftest_free_pages() == pages);
        wake_all(selftest_uart_queue());
    }
    printk("UARTIO_CHECKS_PASS progress=%d dropped=%d cancelled=24\n", progress,
           (unsigned)uart0_rx_dropped());
    return 0;
}
