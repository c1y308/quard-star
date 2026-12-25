#ifndef TIMEROS_MUTEX_H
#define TIMEROS_MUTEX_H

#include <timeros/types.h>
#include <timeros/waitqueue.h>

struct TaskControlBlock;
typedef struct sleep_mutex {
    struct TaskControlBlock *owner; // 为空时锁可用
    WaitQueue queue;                // 等待队列
} SleepMutex;


void mutex_init(SleepMutex *m);

void mutex_lock(SleepMutex *m);
int mutex_lock_interruptible(SleepMutex *m);

void mutex_unlock(SleepMutex *m);

void mutex_assert_unheld(struct TaskControlBlock *t);

#endif
