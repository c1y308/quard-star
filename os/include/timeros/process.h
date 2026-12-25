#ifndef TIMEROS_PROCESS_H
#define TIMEROS_PROCESS_H

#include <timeros/address.h>
#include <timeros/task.h>
#include <timeros/waitqueue.h>

#define MAX_TASKS 10
#define MAX_FD 32

typedef struct OpenFile OpenFile;

// 进程控制块
typedef struct ProcessControlBlock {
    // 进程身份
    int pid;
    struct ProcessControlBlock *parent;

    // 内存管理
    PageTable pagetable;
    VirtAddr base_size;   // ELF 映射区结束地址（页对齐）
    u64 ustack_base; // 各线程用户栈槽位的基址
    u64 entry;

    // 线程管理
    int live_threads;
    bool tid_used[MAX_THREADS]; // 线程回收后才释放 TID

    // 生命周期
    bool used; // PCB 槽位已分配
    int exit_code;
    bool zombie;       // 等待父进程回收
    bool exiting;      // 已请求整个进程退出
    bool cleanup_done; // 最后一个线程已关闭文件

    // 共享资源
    WaitQueue child_exit_wait;
    OpenFile *fds[MAX_FD];

} ProcessControlBlock;

void proc_init(void);
ProcessControlBlock *proc_alloc(void);
void proc_free(ProcessControlBlock *p);

ProcessControlBlock *proc_current(void);

int proc_fork(void);
int proc_execve(const char *name);
void proc_exit(u64 exit_code);
// 等待并回收一个子进程，无子进程时返回 -1。
int proc_wait(void);

#endif
