#ifndef TIMEROS_TASK_INTERNAL_H
#define TIMEROS_TASK_INTERNAL_H

#include <timeros/process.h>
#include <timeros/sched.h>

// 调用者传入合法槽位，返回的对象可能仍为空闲状态。
TaskControlBlock *task_at(unsigned slot);
ProcessControlBlock *proc_at(unsigned slot);

TaskControlBlock *thread_create_in_proc(ProcessControlBlock *p, u64 entry, u64 arg,
                                        u64 return_stub, unsigned priority);
void trap_context_init(TaskControlBlock *t, u64 entry, u64 arg, u64 return_stub);
void thread_reap(TaskControlBlock *t);
void proc_reparent_children(ProcessControlBlock *p);

// 在关中断时发布新线程或撤下退出线程，由调用者决定何时调度。
void ready_enqueue(TaskControlBlock *t);
void sched_exit_current(void);

#endif
