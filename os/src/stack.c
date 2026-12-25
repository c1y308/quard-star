#include <timeros/stack.h>
#include <timeros/assert.h>

void stack_init(Stack *stack)
{
    stack->top = -1;
}

bool stack_is_empty(const Stack *stack)
{
    return stack->top == -1;
}

void stack_push(Stack *stack, u64 value)
{
    assert(stack->top + 1 < FRAME_STACK_SIZE);
    stack->data[++stack->top] = value;
}

u64 stack_pop(Stack *stack)
{
    assert(!stack_is_empty(stack));
    return stack->data[stack->top--];
}
