#ifndef TIMEROS_WAITQUEUE_H
#define TIMEROS_WAITQUEUE_H

#include <timeros/list.h>

struct TaskControlBlock;

typedef struct wait_queue {
    struct list_head head;
} WaitQueue;

typedef struct wait_entry {
    struct list_head list;
    struct TaskControlBlock *thread;
} WaitEntry;

/* Initialize before publishing the queue; it must outlive all waiters. */
void wait_queue_init(WaitQueue *q);
/* Thread context only, SIE=0 on entry AND return. Recheck the condition. */
void sleep_on(WaitQueue *q);
/* Same SIE discipline; -1 on exit cancellation, 0 on an ordinary wake. */
int sleep_on_interruptible(WaitQueue *q);
/* SIE=0: detach and ready only this interruptible waiter, never schedule. */
void wait_queue_interrupt(struct TaskControlBlock *thread);
/* Internal lifecycle operation: SIE=0, before making a thread Zombie/free. */
void wait_queue_remove(struct TaskControlBlock *thread);
/* IRQ-safe, preserve the caller's SIE. FIFO selection, no direct scheduling. */
void wake_one(WaitQueue *q);
void wake_all(WaitQueue *q);

#endif
