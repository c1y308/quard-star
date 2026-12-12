#ifndef TIMEROS_IRQSTATE_H
#define TIMEROS_IRQSTATE_H

#include <timeros/types.h>

#ifndef TIMEROS_IRQ_DEBUG
#define TIMEROS_IRQ_DEBUG 1
#endif
#if TIMEROS_IRQ_DEBUG != 0 && TIMEROS_IRQ_DEBUG != 1
#error "TIMEROS_IRQ_DEBUG must be 0 or 1"
#endif

#define IRQ_SAVE_DEPTH 8
#if TIMEROS_IRQ_DEBUG
typedef struct irq_state {
    reg_t saved[IRQ_SAVE_DEPTH];
    unsigned depth;
} IrqState;
/* Internal selector for thread / boot / idle; hard IRQ is selected separately. */
IrqState *irq_task_context(void);
#endif

struct TaskControlBlock;

/* LIFO pairs, original SIE value only; switching does not consume a pair. */
reg_t irq_save(void);
void irq_restore(reg_t sie);
void irq_assert_current_clean(void);
void irq_assert_hardirq_clean(void);
void irq_assert_thread_clean(struct TaskControlBlock *t);

#endif
