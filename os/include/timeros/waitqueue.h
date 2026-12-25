#ifndef TIMEROS_WAITQUEUE_H
#define TIMEROS_WAITQUEUE_H

#include <timeros/list.h>

struct TaskControlBlock;

// 等待队列头
typedef struct wait_queue {
    struct list_head head;
} WaitQueue;

// 等待队列项
typedef struct wait_entry {
    struct list_head         list;
    struct TaskControlBlock *thread;    // 对应的线程
} WaitEntry;


// 初始化等待队列
void init_wait_queue(WaitQueue *q);

// 当前线程加入指定等待队列
void sleep_on(WaitQueue *q);
// 
int sleep_on_interruptible(WaitQueue *q);

/* SIE=0: detach and ready only this interruptible waiter, never schedule. */
void interrupt_wait(struct TaskControlBlock *thread);

/* Internal lifecycle operation: SIE=0, before making a thread Zombie/free. */
void remove_waiter(struct TaskControlBlock *thread);

/* IRQ-safe, preserve the caller's SIE. FIFO selection, no direct scheduling. */
void wake_one(WaitQueue *q);
void wake_all(WaitQueue *q);

#endif
