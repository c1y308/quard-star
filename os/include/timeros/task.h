#ifndef TIMEROS_TASK_H
#define TIMEROS_TASK_H

#include <timeros/context.h>
#include <timeros/irqstate.h>
#include <timeros/list.h>

#define MAX_THREADS 32
#define MAX_HELD_LOCKS 2

struct ProcessControlBlock;
struct wait_queue;
struct wait_entry;
struct sleep_mutex;

// 线程状态
typedef enum TaskState {
    UnInit,  // 未初始化
    Ready,   // 准备运行
    Running, // 正在运行
    Blocked, // 在显式等待队列中，不可调度
    Zombie,  // 已退出，等待 waittid 或父进程 wait 回收
} TaskState;


// 线程控制块
typedef struct TaskControlBlock {
    // 线程身份
    struct ProcessControlBlock *process; // 关联进程
    int tid;

    // 调度管理
    TaskState task_state;
    unsigned  priority;
    struct list_head ready_node;

    // 内核上下文
    TaskContext task_context;

    // 用户上下文
    u64 trap_cx_paddr;
    u64 trap_cx_va;

    // 栈管理
    u64 kstack;
    u64 kstack_paddr;
    u64 ustack;

    // 阻塞管理
    struct wait_queue *wait_queue;
    struct wait_entry *wait_entry;

    // 退出管理
    int  exit_code;
    bool exit_requested;
    bool wait_interruptible;

    // 互斥锁管理
    struct sleep_mutex *held_locks[MAX_HELD_LOCKS];
    unsigned held_count;

#if TIMEROS_IRQ_DEBUG
    IrqState irq_state;
#endif
} TaskControlBlock;

void task_init(void);
void app_init(void);
u64  current_trap_cx(void);

int  thread_create(u64 entry, u64 arg, u64 return_stub);
void thread_exit(int code);
// 关中断且已释放资源时检查退出请求。
void task_exit_if_requested(void);
// 非阻塞查询，目标线程尚未退出时返回 -2。
int waittid(u64 tid);

#endif
