#include <timeros/os.h>

#include <timeros/ringbuffer.h>
#define UART_THR 0
#define UART_IIR 2
#define IER_RX 1
#define IER_TX 2
#define LSR_THRE 0x20
#define UART_TX_CAPACITY 256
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
    RingBuffer rx, tx;
    u8 input[UART_RX_CAPACITY], output[UART_TX_CAPACITY];
    u8 ier;
    u64 dropped, rx_bytes, tx_bytes;
    WaitQueue rx_wait, tx_wait;
    PollSource poll_source;
};
Driver *uart_driver;

static volatile u8 *uart_reg(struct uart *u, unsigned offset)
{
    return (volatile u8 *)(u->base + offset);
}

static int uart_init(Device *dev)
{
    const DeviceResource *r=device_resource(dev,RESOURCE_MMIO,0);
    if (!r || r->mmio.size<8) return DEV_EINVAL;
    struct uart *u=kzalloc(sizeof(*u)); if (!u) return DEV_ENOMEM;
    u->base=r->mmio.base; dev->private=u;
    ring_init(&u->rx, u->input, sizeof(u->input));
    ring_init(&u->tx, u->output, sizeof(u->output));
    init_wait_queue(&u->rx_wait);
    init_wait_queue(&u->tx_wait);
    list_init(&u->poll_source);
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
    struct uart *u = dev->private;
    *uart_reg(u, UART_IER) = u->ier = IER_RX;
}

static long uart_read(Device *dev, void *buf, size_t len, unsigned flags)
{
    assert(!in_hard_interrupt());
    TaskControlBlock *self = current_thread();
    assert(self && self->task_state == Running);
    if (!len) return 0;
    struct uart *u = dev->private;
    reg_t sie = irq_save();
    assert(!self->held_count);
    long result = 0;
    while (ring_empty(&u->rx) && !self->exit_requested) {
        if (flags & O_NONBLOCK) {
            result = -EAGAIN;
            break;
        }
        sleep_on_interruptible(&u->rx_wait);
    }
    if (self->exit_requested) result = DEV_ECANCELLED;
    if (!result) {
        while ((size_t)result < len && !ring_empty(&u->rx))
            ((u8 *)buf)[result++] = ring_get(&u->rx);
    }
    if (!ring_empty(&u->rx)) wake_one(&u->rx_wait);
    irq_restore(sie);
    return result;
}

/* Enabling THRE on an idle port starts the first transfer. Keep a reference
 * until the IRQ hands the last queued byte to the hardware, even after close. */
static void start_tx(struct uart *u)
{
    if (!(u->ier & IER_TX)) {
        u->ier |= IER_TX;
        *uart_reg(u, UART_IER) = u->ier;
    }
}

static long uart_write(Device *dev, const void *buf, size_t len, unsigned flags)
{
    assert(!in_hard_interrupt());
    TaskControlBlock *self = current_thread();
    assert(self && self->task_state == Running);
    assert(!self->held_count);
    struct uart *u = dev->private;
    reg_t sie = irq_save();
    size_t done = 0;
    long error = 0;
    while (done < len) {
        if (self->exit_requested) { error = DEV_ECANCELLED; break; }
        if (ring_full(&u->tx)) {
            if (flags & O_NONBLOCK) { error = -EAGAIN; break; }
            sleep_on_interruptible(&u->tx_wait);
            continue;
        }
        if (ring_empty(&u->tx) && device_get(dev)) { error = DEV_ENOTREADY; break; }
        while (done < len && !ring_full(&u->tx))
            ring_put(&u->tx, ((const u8 *)buf)[done++]);
        start_tx(u);
    }
    irq_restore(sie);
    return done ? (long)done : error;
}

static void transmit(Device *dev)
{
    struct uart *u = dev->private;
    bool full = ring_full(&u->tx);
    while (!ring_empty(&u->tx) && (*uart_reg(u, UART_LSR) & LSR_THRE)) {
        *uart_reg(u, UART_THR) = ring_get(&u->tx);
        ++u->tx_bytes;
    }
    if (ring_empty(&u->tx)) {
        u->ier &= ~IER_TX;
        *uart_reg(u, UART_IER) = u->ier;
        int error = device_put(dev);
        assert(!error);
    }
    if (full && !ring_full(&u->tx)) {
        wake_all(&u->tx_wait);
        poll_notify(&u->poll_source, POLLOUT);
    }
}

static unsigned uart_poll(Device *dev, PollTable *table)
{
    struct uart *u = dev->private;
    assert(!intr_get());
    poll_wait(&u->poll_source, table);
    return (ring_empty(&u->rx) ? 0 : POLLIN) | (ring_full(&u->tx) ? 0 : POLLOUT);
}

u64 uart_rx_dropped(Device *dev)
{
    DeviceUartRxStats stats;
    assert(dev && !device_control(dev,DEV_CTRL_UART_RX_STATS,&stats));
    return stats.dropped;
}

/* NXOS ioqueue.c / tty.c notification model, independently implemented.
 * Single-hart exclusion replaces semaphores; readers recheck conditions. */
static void receive_byte(struct uart *u, u8 ch)
{
    assert(!intr_get());
    if (ring_full(&u->rx)) { ++u->dropped; return; }
    ring_put(&u->rx, ch);
    ++u->rx_bytes;
    wake_one(&u->rx_wait);
    poll_notify(&u->poll_source, POLLIN);
}

static void uart_irq(unsigned irq, void *context)
{
    Device *dev = context;
    assert(in_hard_interrupt() && !intr_get());
    assert(dev->resource->irq == irq && dev->state == DEVICE_READY);
    struct uart *u = dev->private;
    /* Reading IIR acknowledges THRE. Drain pending causes before PLIC complete. */
    for (;;) {
        switch (*uart_reg(u, UART_IIR) & 0x0f) {
        case 0x01: return;
        case 0x04: /* RX data available */
        case 0x0c: /* RX timeout */
            while (*uart_reg(u, UART_LSR) & 1) receive_byte(u, *uart_reg(u, UART_RBR));
            break;
        case 0x02:
            transmit(dev);
            break;
        default: panic("unexpected UART interrupt");
        }
    }
}

static int uart_stop(Device *dev) {
    if (dev->private) *uart_reg(dev->private,UART_IER)=0;
    return 0;
}
static void uart_release(Device *dev) { kzfree(dev->private); dev->private=0; }
static int uart_control(Device *dev,u32 cmd,void *arg) {
    if (cmd!=DEV_CTRL_UART_CONFIG && cmd!=DEV_CTRL_UART_RX_STATS) return DEV_ENOTSUP;
    if (!arg) return DEV_EINVAL;
    if (cmd==DEV_CTRL_UART_CONFIG) {
        *(DeviceUartConfig *)arg=(DeviceUartConfig){dev->clock,dev->baud,dev->preserve_config};
    } else {
        reg_t sie=irq_save(); struct uart *u=dev->private;
        *(DeviceUartRxStats *)arg=(DeviceUartRxStats){ring_count(&u->rx),u->dropped}; irq_restore(sie);
    }
    return 0;
}
static const DriverOps uart_ops = {
    .init=uart_init,.start=uart_start,.irq=uart_irq,.read=uart_read,.write=uart_write,.poll=uart_poll,
    .stop=uart_stop,.release=uart_release,.control=uart_control,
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


static int uart_validate(const PlatformDevice *p) {
    const DeviceResource *r=platform_resource(p,RESOURCE_MMIO,0);
    return r && r->mmio.size>=8 && platform_resource(p,RESOURCE_IRQ,0) &&
           !platform_resource(p,RESOURCE_MMIO,1) && !platform_resource(p,RESOURCE_IRQ,1) ? 0 : DEV_EINVAL;
}
static int uart_probe(PlatformDevice *p,const DtMatch *match) {
    (void)match;
    Device *d=device_create(p->name,uart_driver,p->resources,p->resource_count);
    if (!d) return DEV_ENOMEM;
    d->identity.instance=p->instance; d->identity.required=p->required;
    d->preserve_config=board_is_console(p->node);
    dt_read_u32(p->node,"clock-frequency",&d->clock);
    dt_read_u32(p->node,"current-speed",&d->baud);
    p->device=d; d->platform=p; return board_probe_device(p);
}
static const DtMatch uart_matches[]={{"ns16550a",0},{0,0}};
static PlatformDriver uart_platform_driver={.name="uart16550",.matches=uart_matches,
    .kind=PLATFORM_UART,.probe=uart_probe,.validate=uart_validate,
    .alias_prefix="serial",.device_prefix="uart",.type=DEVICE_CHAR};
static int uart_register(void) {
    uart_driver=driver_create("uart16550",DEVICE_CHAR,&uart_ops);
    if (!uart_driver) return DEV_ENOMEM;
    uart_platform_driver.owner=uart_driver;
    int e=driver_register(uart_driver);
    if (!e) e=platform_driver_register(&uart_platform_driver);
    if (e) { if (uart_driver->registered) driver_unregister(uart_driver); driver_destroy(uart_driver); uart_driver=0; }
    return e;
}
DRIVER_INITCALL(uart_register);
