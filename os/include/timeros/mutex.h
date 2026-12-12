#ifndef TIMEROS_MUTEX_H
#define TIMEROS_MUTEX_H

#include <timeros/types.h>
#include <timeros/waitqueue.h>

struct TaskControlBlock;
typedef struct sleep_mutex {
    bool held;
    struct TaskControlBlock *owner;
    WaitQueue queue;
} SleepMutex;

/* Initialize before publication; never reinitialize an in-use mutex.
 * The object must outlive every owner and waiter. */
void mutex_init(SleepMutex *m);
/* Thread context only. Preserve SIE; no recursion, timeout or trylock. */
void mutex_lock(SleepMutex *m);
/* -1 on cancellation (no ownership), 0 acquired. Preserve caller SIE. */
int mutex_lock_interruptible(SleepMutex *m);
void mutex_unlock(SleepMutex *m);
/* Internal lifecycle preflight, SIE=0. Does not release any locks. */
void mutex_assert_unheld(struct TaskControlBlock *t);

#endif
