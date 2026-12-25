#ifndef TIMEROS_SCHED_H
#define TIMEROS_SCHED_H

#include <timeros/task.h>

#define MAX_PRIORITIES 32
#define DEFAULT_PRIORITY 15

void sched_init(void);
void sched_start(void);
int scheduler_is_started(void);
TaskControlBlock *current_thread(void);

void schedule(void);
// 以下两个入口由关中断且已退出硬中断处理的调用方使用。
void sched_yield(void);
void sched_preempt_if_needed(void);

// 调用时保持关中断，阻塞和唤醒只改变状态与队列。
void task_block_current(void);
void task_wake(TaskControlBlock *t);

#endif
