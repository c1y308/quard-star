#include <timeros/os.h>
#include "task_internal.h"

extern PageTable kernel_pagetable;
extern u64 kernel_satp;

// 全局线程表
static TaskControlBlock tasks[MAX_THREADS];

static TaskControlBlock *thread_alloc(ProcessControlBlock *p, unsigned priority);
static int thread_alloc_tid(ProcessControlBlock *p);
static int thread_alloc_memory(TaskControlBlock *t);
static TaskContext tcx_init(u64 kstack_top);

void task_init(void)
{
    memset(tasks, 0, sizeof(tasks));

    for (unsigned i = 0; i < MAX_THREADS; ++i)
        list_init(&tasks[i].ready_node);
}

TaskControlBlock *task_at(unsigned slot)
{
    return &tasks[slot];
}

void app_init(void)
{
    ProcessControlBlock *p = proc_at(0);
    if (!p->used || !thread_create_in_proc(p, p->entry, 0, 0, DEFAULT_PRIORITY))
        panic("app_init: no thread");
}


u64 current_trap_cx(void)
{
    return current_thread()->trap_cx_paddr;
}

static int user_executable(ProcessControlBlock *p, u64 va)
{
    if (!va || (va & 1) || va >= TRAMPOLINE - MAX_THREADS * PAGE_SIZE)
        return 0;
    PageTableEntry *pte = find_pte(&p->pagetable, floor_virt(virt_addr_from_size_t(va)));
    return pte && (pte->bits & (PTE_U | PTE_X)) == (PTE_U | PTE_X);
}

// 分配失败和正常回收都要归还进程内的 TID 和全局 TCB 槽位。
static void thread_release_slot(TaskControlBlock *t)
{
    t->process->tid_used[t->tid] = false;
    memset(t, 0, sizeof(*t));
    list_init(&t->ready_node);
}

// 当前进程创建线程
int thread_create(u64 entry, u64 arg, u64 return_stub)
{
    ProcessControlBlock *p = proc_current();
    if (p->exiting || current_thread()->exit_requested)
        return -1;
    if (!user_executable(p, entry) || !user_executable(p, return_stub))
        return -1;
    TaskControlBlock *t = thread_create_in_proc(p, entry, arg, return_stub,
                                                current_thread()->priority); // 继承优先级
    return t ? t->tid : -1;
}

// 依据进程创建线程
TaskControlBlock *thread_create_in_proc(ProcessControlBlock *p, u64 entry, u64 arg,
                                        u64 return_stub, unsigned priority)
{
    if (priority >= MAX_PRIORITIES)
        return 0;

    TaskControlBlock *t = thread_alloc(p, priority);
    if (!t)
        return 0;
    if (thread_alloc_memory(t) < 0) {
        thread_release_slot(t);
        return 0;
    }

    trap_context_init(t, entry, arg, return_stub);
    t->task_context = tcx_init(t->kstack);

    ready_enqueue(t);
    p->live_threads++;
    return t;
}

static TaskControlBlock *thread_alloc(ProcessControlBlock *p, unsigned priority)
{
    int tid = thread_alloc_tid(p);
    if (tid < 0)
        return 0;

    // 在线程表中找到一个 UnInit 的 TCB。
    for (unsigned i = 0; i < MAX_THREADS; ++i) {
        TaskControlBlock *t = &tasks[i];
        if (t->task_state != UnInit)
            continue;

        t->tid = tid;
        t->process = p;
        t->priority = priority;
        return t;
    }

    p->tid_used[tid] = false;
    return 0;
}

// 在当前进程内分配 TID
static int thread_alloc_tid(ProcessControlBlock *p)
{
    for (int i = 0; i < MAX_THREADS; i++)
        if (!p->tid_used[i]) {
            p->tid_used[i] = true;
            return i;
        }
    return -1;
}


static int thread_alloc_memory(TaskControlBlock *t)
{
    ProcessControlBlock *p = t->process;
    int tid = t->tid;

    // 1. Trap 上下文映射到进程页表，仅内核可访问。
    t->trap_cx_va = THREAD_TRAPFRAME(tid);
    VirtPageNum trap_vpn = floor_virt((VirtAddr){t->trap_cx_va});
    if (find_pte(&p->pagetable, trap_vpn))
        return -1;

    PhysPageNum page = kalloc();
    if (!page.value)
        return -1;

    t->trap_cx_paddr = phys_addr_from_phys_page_num(page).value;
    if (page_table_try_map(&p->pagetable, trap_vpn, page, PTE_R | PTE_W) < 0) {
        kfree(page);
        return -1;
    }

    // 2. 用户栈按进程内的 TID 分配，每个栈下方留一页作为保护页。
    if (p->ustack_base > THREAD_TRAPFRAME(MAX_THREADS - 1) - (2 * MAX_THREADS + 2) * PAGE_SIZE)
        goto unmap_trap;

    u64 stack_bottom = p->ustack_base + ((u64)tid * 2 + 1) * PAGE_SIZE;
    VirtPageNum stack_vpn = floor_virt((VirtAddr){stack_bottom});
    t->ustack = stack_bottom + PAGE_SIZE;
    if (t->ustack <= stack_bottom || t->ustack >= t->trap_cx_va - PAGE_SIZE || find_pte(&p->pagetable, stack_vpn))
        goto unmap_trap;

    page = kalloc();
    if (!page.value)
        goto unmap_trap;

    if (page_table_try_map(&p->pagetable, stack_vpn, page, PTE_R | PTE_W | PTE_U) < 0) {
        kfree(page);
        goto unmap_trap;
    }

    // 3. 内核栈按全局线程表下标分配，映射到内核页表。
    unsigned slot = (unsigned)(t - tasks);
    u64 kstack_bottom = KSTACK(slot);
    t->kstack = kstack_bottom + PAGE_SIZE;

    page = kalloc();
    if (!page.value)
        goto unmap_user_stack;

    t->kstack_paddr = phys_addr_from_phys_page_num(page).value;
    if (page_table_try_map(&kernel_pagetable, floor_virt((VirtAddr){kstack_bottom}),
                          page, PTE_R | PTE_W) < 0) {
        kfree(page);
        goto unmap_user_stack;
    }

    sfence_vma();
    return 0;

    // 按映射的逆序回收本次创建的页面。
unmap_user_stack:
    page_table_unmap_free(&p->pagetable, stack_vpn);
unmap_trap:
    page_table_unmap_free(&p->pagetable, trap_vpn);
    return -1;
}

// 线程创建和 exec 共用用户态初始现场。
void trap_context_init(TaskControlBlock *t, u64 entry, u64 arg, u64 return_stub)
{
    TrapContext *cx = (TrapContext *)t->trap_cx_paddr;
    memset(cx, 0, sizeof(*cx));
    cx->sstatus = (r_sstatus() & ~SSTATUS_SPP) | SSTATUS_SPIE;
    cx->sepc = entry;
    cx->sp = t->ustack;
    cx->ra = return_stub;
    cx->a0 = arg;
    cx->kernel_satp = kernel_satp;
    cx->kernel_sp = t->kstack;
    cx->trap_handler = (u64)trap_handler;
}

// 首次切换到新线程时，从内核栈上的 trap_return 进入用户态。
static TaskContext tcx_init(u64 kstack_top)
{
    TaskContext cx;
    memset(&cx, 0, sizeof(cx));
    cx.ra = (reg_t)trap_return;
    cx.sp = kstack_top;
    return cx;
}

// 释放线程内存
static void thread_free_memory(TaskControlBlock *t)
{
    ProcessControlBlock *p = t->process;
    u64 stack_bottom = t->ustack - PAGE_SIZE;
    page_table_unmap_free(&p->pagetable, floor_virt(virt_addr_from_size_t(stack_bottom)));
    page_table_unmap_free(&p->pagetable, floor_virt(virt_addr_from_size_t(t->trap_cx_va)));

    VirtPageNum stack_vpn = floor_virt(virt_addr_from_size_t(t->kstack - PAGE_SIZE));
    page_table_unmap_free(&kernel_pagetable, stack_vpn);
}


void thread_reap(TaskControlBlock *t)
{
    ProcessControlBlock *p = t->process;

    if (!p || t == current_thread())
        panic("reap running thread");

    reg_t sie = irq_save();
    mutex_assert_unheld(t);
    irq_assert_thread_clean(t);

    assert(t->task_state == Zombie);
    assert(!t->wait_entry && !t->wait_queue && !t->wait_interruptible);
    
    remove_waiter(t);
    thread_free_memory(t);
    thread_release_slot(t);
    irq_restore(sie);
}
