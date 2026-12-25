#ifndef TOS_STACK_H
#define TOS_STACK_H

#include <timeros/address.h>

// 为每个物理页预留一个页号槽位。
#define FRAME_STACK_SIZE ((PHYSTOP - KERNBASE) / PAGE_SIZE)

typedef struct {
    u64 data[FRAME_STACK_SIZE];
    int top;  // -1 表示空栈
} Stack;

void stack_init(Stack *stack);
bool stack_is_empty(const Stack *stack);
void stack_push(Stack *stack, u64 value);
u64 stack_pop(Stack *stack);

#endif
