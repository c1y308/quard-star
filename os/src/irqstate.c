#include <timeros/os.h>

#if TIMEROS_IRQ_DEBUG
static IrqState hardirq_state;

static IrqState *current_state(void)
{
    return in_hard_interrupt() ? &hardirq_state : irq_task_context();
}

#endif

/* 配对保存和恢复中断状态，再检查各上下文是否清理完毕。 */
reg_t irq_save(void)
{
    reg_t sie = irq_save_raw();
#if TIMEROS_IRQ_DEBUG
    IrqState *state = current_state();
    assert(state->depth < IRQ_SAVE_DEPTH);
    state->saved[state->depth++] = sie;
#endif
    return sie;
}

void irq_restore(reg_t sie)
{
    intr_off();
#if TIMEROS_IRQ_DEBUG
    IrqState *state = current_state();
    assert(state->depth > 0);
    assert(state->saved[state->depth - 1] == sie);
    state->saved[--state->depth] = 0;
#endif
    irq_restore_raw(sie);
}

void irq_assert_current_clean(void)
{
#if TIMEROS_IRQ_DEBUG
    reg_t sie = irq_save_raw();
    IrqState *state = current_state();
    assert(state->depth == 0);
    irq_restore_raw(sie);
#endif
}

void irq_assert_hardirq_clean(void)
{
#if TIMEROS_IRQ_DEBUG
    assert(!intr_get() && in_hard_interrupt());
    assert(hardirq_state.depth == 0);
#endif
}

void irq_assert_thread_clean(TaskControlBlock *t)
{
#if TIMEROS_IRQ_DEBUG
    assert(!intr_get() && t);
    if (t->irq_state.depth) printk("IRQ leak pid=%d tid=%d depth=%d\n",
                                   t->process ? t->process->pid : -1, t->tid, t->irq_state.depth);
    assert(t->irq_state.depth == 0);
#else
    (void)t;
#endif
}
