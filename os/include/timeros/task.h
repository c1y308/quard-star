#ifndef TOS_TASK_H__
#define TOS_TASK_H__

#include <timeros/types.h>
#include <timeros/address.h>
#include <timeros/context.h>
#include <timeros/irqstate.h>
#include <timeros/waitqueue.h>
#include <timeros/list.h>

/* 最大任务数, 由 task.c 移至此处, 便于 loader.c 等模块共享 */
#define MAX_TASKS 10
#define MAX_THREADS 32
#define MAX_PRIORITIES 32
#define DEFAULT_PRIORITY 15
#define MAX_FD 32
#define MAX_HELD_LOCKS 2
typedef struct OpenFile OpenFile;
struct wait_queue;
struct wait_entry;
struct sleep_mutex;

typedef enum TaskState
{
	UnInit, // 未初始化
    Ready, // 准备运行
    Running, // 正在运行
    Blocked, // 在显式等待队列中，不可调度
    Zombie, // 已退出，等待 waittid 或父进程 wait 回收
}TaskState;

typedef struct ProcessControlBlock
{
    int pid;
    struct ProcessControlBlock* parent;
    PageTable pagetable;
    u64 base_size;              // ELF 映射区结束地址（页对齐）
    u64 ustack_base;            // 各线程用户栈槽位的基址
    u64 entry;
    int exit_code;
    int live_threads;
    bool used;
    bool zombie;
    bool exiting;
    bool cleanup_done;
    WaitQueue child_exit_wait;
    bool tid_used[MAX_THREADS];
    OpenFile *fds[MAX_FD];
} ProcessControlBlock;

typedef struct TaskControlBlock
{
    TaskState task_state;
    int tid;
    unsigned priority;
    struct list_head ready_node;
    ProcessControlBlock* process;
    TaskContext task_context;
    u64 trap_cx_paddr;
    u64 trap_cx_va;
    u64 kstack;                 // 内核栈顶
    u64 kstack_paddr;
    u64 ustack;                 // 用户栈顶
    int exit_code;
    struct wait_queue *wait_queue;
    struct wait_entry *wait_entry;
    bool exit_requested;
    bool wait_interruptible;
    struct sleep_mutex *held_locks[MAX_HELD_LOCKS];
    unsigned held_count;
#if TIMEROS_IRQ_DEBUG
    IrqState irq_state;
#endif
} TaskControlBlock;

/* 初始化应用程序 */
void app_init(void);
/* 获取当前执行应用程序trap上下文地址 */
u64 get_current_trap_cx();
/*返回当前执行的应用程序的satp token*/
u64 current_thread_user_token();
/* 任务调度*/
void schedule();
void schedule_if_requested(void);
void task_block_current(void);
void task_wake(struct TaskControlBlock *thread);
int scheduler_is_started(void);
/* 启动第一个任务*/
void run_first_task();
/* 初始化所有进程控制块为 UnInit */
void procinit();
TaskControlBlock* current_thread(void);
/* 返回当前进程控制块 */
ProcessControlBlock* current_proc(void);
/* 分配新的 pid */
int allocpid();
/* 分配一个新进程，建立用户页表并映射跳板页 */
ProcessControlBlock* allocproc(void);
/* fork: 复制当前进程 */
int __sys_fork();
/* exec: 在当前进程中装载并运行名为 name 的应用 */
int exec(const char* name);
/* 释放进程资源并重置控制块 */
void freeproc(ProcessControlBlock* p);
/* 把 p 的子进程改挂到 initproc(processes[0]) */
void children_proc_clear(ProcessControlBlock* p);
/* 退出当前进程并调度下一个 */
void exit_current_and_run_next(u64 exit_code);
/* 等待任一子进程退出, 返回其 pid; 无子进程返回 -1 */
int wait();
int thread_create(u64 entry, u64 arg, u64 return_stub);
void thread_exit(int code);
/* SIE=0, at an unwound resource-free boundary. Never returns if exiting. */
void task_exit_if_requested(void);
int waittid(u64 tid);
#endif
