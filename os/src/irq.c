#include <timeros/os.h>

/* Reference: NXOS io/irq.c handler + context binding, independently written.
 * No shared lines, allocation, unbind, or driver-specific PLIC operations. */
static struct { irq_handler_t handler; void *context; } handlers[BOARD_IRQ_SOURCES];
static bool initialized;

static volatile u32 *plic_reg(size_t offset)
{
    return (volatile u32 *)(board_plic.base + offset);
}

static size_t enable_offset(unsigned irq)
{
    return 0x2000UL + board_plic.context * 0x80UL + (irq / 32U) * 4UL;
}

static size_t claim_offset(void)
{
    return 0x200000UL + board_plic.context * 0x1000UL + 4;
}

void irq_init(void)
{
    assert(!intr_get() && !scheduler_is_started() && !initialized);
    memset(handlers, 0, sizeof(handlers));
    for (unsigned word = 0; word < (board_plic.sources + 31) / 32; ++word)
        *plic_reg(enable_offset(word * 32)) = 0;
    *plic_reg(claim_offset() - 4) = 0;
    initialized = true;
}

int irq_register(unsigned irq, irq_handler_t handler, void *context)
{
    if (!initialized || !irq || irq >= board_plic.sources || !handler) return DEV_EINVAL;
    reg_t sie=irq_save();
    if (handlers[irq].handler) { irq_restore(sie); return DEV_EEXIST; }
    handlers[irq].handler=handler; handlers[irq].context=context;
    irq_restore(sie); return 0;
}
int irq_enable(unsigned irq)
{
    if (!initialized || !irq || irq>=board_plic.sources) return DEV_EINVAL;
    reg_t sie=irq_save();
    if (!handlers[irq].handler) { irq_restore(sie); return DEV_ENODEV; }
    *plic_reg(irq*4UL)=1;
    *plic_reg(enable_offset(irq)) |= 1U << (irq%32U);
    irq_restore(sie); return 0;
}
int irq_disable(unsigned irq)
{
    if (!initialized || !irq || irq>=board_plic.sources) return DEV_EINVAL;
    reg_t sie=irq_save(); *plic_reg(enable_offset(irq)) &= ~(1U << (irq%32U));
    irq_restore(sie); return 0;
}
int irq_unregister(unsigned irq, void *context)
{
    if (!initialized || !irq || irq>=board_plic.sources) return DEV_EINVAL;
    reg_t sie=irq_save();
    if (!handlers[irq].handler || handlers[irq].context!=context) { irq_restore(sie); return DEV_ENODEV; }
    *plic_reg(enable_offset(irq)) &= ~(1U << (irq%32U));
    handlers[irq].handler=0; handlers[irq].context=0;
    irq_restore(sie); return 0;
}

static void handle_claim(unsigned id)
{
    if (id < board_plic.sources && handlers[id].handler) {
        handlers[id].handler(id, handlers[id].context);
        *plic_reg(claim_offset()) = id;
    } else {
        *plic_reg(claim_offset()) = id;
        printk("unexpected PLIC IRQ %d\n", id);
        panic("unexpected PLIC IRQ");
    }
}

void irq_handler(void)
{
    unsigned id;
    while ((id = *plic_reg(claim_offset())) != 0) handle_claim(id);
}
