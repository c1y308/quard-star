#include <timeros/os.h>
#ifdef TIMEROS_SCHED_SELFTEST
#include <selftest.h>
#endif

#define UART_RBR 0
#define UART_IER 1
#define UART_FCR 2
#define UART_LCR 3
#define UART_MCR 4
#define UART_LSR 5
#define UART_SCR 7
#define UART_RX_CAPACITY 256

struct uart {
    reg_t base;
    unsigned char buffer[UART_RX_CAPACITY];
    unsigned read, write, count;
    u64 dropped;
    WaitQueue wait;
};
static struct uart uarts[2];

static volatile u8 *uart_reg(struct uart *u, unsigned offset)
{
    return (volatile u8 *)(u->base + offset);
}

static int uart_init(Device *dev)
{
    unsigned instance = dev->resource->instance;
    if (instance >= 2 || dev->resource->size < 8) return DEV_EINVAL;
    struct uart *u = &uarts[instance];
    memset(u, 0, sizeof(*u));
    u->base = dev->resource->base;
    dev->private = u;
    wait_queue_init(&u->wait);
    *uart_reg(u, UART_LCR) &= ~0x80U;
    *uart_reg(u, UART_IER) = 0;
    /* Scratch register probe restores firmware state, including on failure. */
    u8 scratch = *uart_reg(u, UART_SCR);
    *uart_reg(u, UART_SCR) = 0x5a;
    bool present = *uart_reg(u, UART_SCR) == 0x5a;
    *uart_reg(u, UART_SCR) = scratch;
    if (!present) return DEV_ENODEV;
    if (!dev->preserve_config) {
        /* Confirmed DTS convention: 3686400 / (16 * 115200) = 2.
         * Keep the existing QEMU/DTS clock discrepancy out of this change. */
        if (!dev->clock || !dev->baud || dev->clock % ((u64)16*dev->baud)) return DEV_EINVAL;
        u32 divisor = dev->clock / ((u64)16*dev->baud);
        if (!divisor || divisor > 65535) return DEV_EINVAL;
        *uart_reg(u, UART_LCR) = 0x80;
        *uart_reg(u, 0) = divisor & 0xff;
        *uart_reg(u, 1) = divisor >> 8;
        *uart_reg(u, UART_LCR) = 3; /* 8N1 */
    }
    /* Preserve pending firmware output on the console, regardless of which
     * instance enumeration assigned to it. Both paths reset the RX FIFO. */
    *uart_reg(u, UART_FCR) = dev->preserve_config ? 3 : 7;
    while (*uart_reg(u, UART_LSR) & 1) (void)*uart_reg(u, UART_RBR);
    *uart_reg(u, UART_MCR) = 0x0b;
    return 0;
}

static void uart_start(Device *dev)
{
    *uart_reg(dev->private, UART_IER) = 1;
}

static long uart_read(Device *dev, void *buf, size_t len)
{
    assert(!in_hard_interrupt());
    TaskControlBlock *self = current_thread();
    assert(self && self->task_state == Running);
    if (!len) return 0;
    struct uart *u = dev->private;
    reg_t saved_sie = irq_save();
    assert(!self->held_count); /* Never park on input with FS/resources held. */
    for (;;) {
        if (self->exit_requested) {
            if (u->count) wake_one(&u->wait);
            irq_restore(saved_sie);
            return DEV_ECANCELLED;
        }
        if (u->count) break;
        (void)sleep_on_interruptible(&u->wait);
    }
    *(u8 *)buf = u->buffer[u->read];
    u->read = (u->read + 1) % UART_RX_CAPACITY;
    --u->count;
    irq_restore(saved_sie);
    return 1;
}

static long uart_write(Device *dev, const void *buf, size_t len)
{
    assert(!in_hard_interrupt());
    TaskControlBlock *self = current_thread();
    assert(self && self->task_state == Running);
    if (!len) return 0;
    if (self->exit_requested) return DEV_ECANCELLED;
    struct uart *u = dev->private;
    const u8 *bytes = buf;
    /* Kernel threads are nonpreemptive: no yield/lock while polling TX.
     * Keep SIE unchanged so RX/device IRQs can still run when enabled. */
    for (size_t i = 0; i < len; ++i) {
        while (!(*uart_reg(u, UART_LSR) & 0x20)) asm volatile("nop" ::: "memory");
        *uart_reg(u, 0) = bytes[i];
    }
    return len;
}

u64 uart_rx_dropped(Device *dev)
{
    assert(dev && dev->driver == &uart_driver && dev->state == DEVICE_READY);
    reg_t saved_sie = irq_save();
    u64 count = ((struct uart *)dev->private)->dropped;
    irq_restore(saved_sie);
    return count;
}

/* NXOS ioqueue.c / tty.c notification model, independently implemented.
 * Single-hart exclusion replaces semaphores; readers recheck conditions. */
static void receive_byte(struct uart *u, u8 ch)
{
    assert(!intr_get());
    if (u->count == UART_RX_CAPACITY) { ++u->dropped; return; }
    u->buffer[u->write] = ch;
    u->write = (u->write + 1) % UART_RX_CAPACITY;
    ++u->count;
    wake_one(&u->wait);
}

static void uart_irq(unsigned irq, void *context)
{
    Device *dev = context;
    assert(in_hard_interrupt() && !intr_get());
    assert(dev->resource->irq == irq && dev->state == DEVICE_READY);
    struct uart *u = dev->private;
    while (*uart_reg(u, UART_LSR) & 1) receive_byte(u, *uart_reg(u, UART_RBR));
}

const Driver uart_driver = {
    .type = DEVICE_CHAR, .init = uart_init, .start = uart_start, .irq = uart_irq,
    .read = uart_read, .write = uart_write,
};

int uart0_getchar(void)
{
    Device *dev;
    u8 byte;
    dev = board_console();
    if (char_device_read(dev, &byte, 1) != 1) return -1;
    return byte;
}
u64 uart0_rx_dropped(void) { return uart_rx_dropped(board_console()); }

#ifdef TIMEROS_SCHED_SELFTEST
static struct uart *test_uart(unsigned index) {
    Device *dev;
    assert(index<2 && !device_find(index?"uart1":"uart0",&dev));
    return dev->private;
}
void selftest_uart_receive_at(unsigned index, u8 ch) { receive_byte(test_uart(index), ch); }
WaitQueue *selftest_uart_queue_at(unsigned index) { return &test_uart(index)->wait; }
unsigned selftest_uart_buffered_at(unsigned index) { assert(!intr_get()); return test_uart(index)->count; }
void selftest_uart_receive(u8 ch) { selftest_uart_receive_at(0, ch); }
WaitQueue *selftest_uart_queue(void) { return selftest_uart_queue_at(0); }
unsigned selftest_uart_buffered(void) { return selftest_uart_buffered_at(0); }
#endif

static int uart_probe(PlatformDevice *p, const DtMatch *match) { (void)match; return board_probe_device(p); }
static const DtMatch uart_matches[]={{"ns16550a",0},{0,0}};
static const PlatformDriver uart_platform_driver={"uart16550",uart_matches,PLATFORM_UART,uart_probe};
static int uart_register(void) { return platform_driver_register(&uart_platform_driver); }
DRIVER_INITCALL(uart_register);
