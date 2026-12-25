#include <timeros/os.h>
#include "task_internal.h"

extern char trampoline[];

static ProcessControlBlock processes[MAX_TASKS];
static int nextpid;

void proc_init(void)
{
    memset(processes, 0, sizeof(processes));
    nextpid = 0;
}

ProcessControlBlock *proc_at(unsigned slot)
{
    return &processes[slot];
}

ProcessControlBlock *proc_current(void)
{
    TaskControlBlock *t = current_thread();
    return t ? t->process : 0;
}

// 新地址空间先映射共享的跳板页，供用户态和内核态切换。
static int proc_pagetable_init(PageTable *pt)
{
    pt->root_ppn = kalloc();
    if (!pt->root_ppn.value)
        return -1;

    if (page_table_try_map(pt, floor_virt((VirtAddr){TRAMPOLINE}),
                          floor_phys((PhysAddr){(u64)trampoline}), PTE_R | PTE_X) < 0) {
        kfree(pt->root_ppn);
        pt->root_ppn.value = 0;
        return -1;
    }

    return 0;
}

/* 调用前已清理线程私有映射。共享跳板页只解除映射，保留物理页。 */
static void proc_pagetable_free(PageTable *pt, VirtAddr end)
{
    page_table_unmap(pt, floor_virt(virt_addr_from_size_t(TRAMPOLINE)), NULL);

    VirtPageNum end_vpn = floor_virt(end);
    // ELF 各段之间可能存在未映射的页，跳过这些空洞。
    for (VirtPageNum vpn = {0}; vpn.value < end_vpn.value; ++vpn.value)
        page_table_unmap_free(pt, vpn);

    page_table_free(pt);
}

// 分配一个进程
ProcessControlBlock *proc_alloc(void)
{
    for (int i = 0; i < MAX_TASKS; i++) {
        ProcessControlBlock *p = &processes[i];
        if (p->used)
            continue;
        memset(p, 0, sizeof(*p));

        if (proc_pagetable_init(&p->pagetable) < 0)
            return 0;
        p->pid = nextpid++;
        p->used = true;
        init_wait_queue(&p->child_exit_wait);
        fs_fd_init(p);
        return p;
    }
    return 0;
}

// 父进程 wait 时回收僵尸进程。
void proc_free(ProcessControlBlock *p)
{
    if (!p || !p->used || p == proc_current())
        panic("proc_free: active");

    reg_t sie = irq_save();

    // 先确认所有线程都已释放锁，避免回收到一半才发现错误。
    for (unsigned i = 0; i < MAX_THREADS; ++i) {
        TaskControlBlock *t = task_at(i);
        if (t->process == p)
            mutex_assert_unheld(t);
    }
    assert(p->zombie && p->cleanup_done && p->live_threads == 0);

    for (unsigned i = 0; i < MAX_THREADS; ++i) {
        TaskControlBlock *t = task_at(i);
        if (t->process == p)
            thread_reap(t);
    }

    proc_pagetable_free(&p->pagetable, p->base_size);
    memset(p, 0, sizeof(*p));

    irq_restore(sie);
}


// 父进程退出时，孤儿进程由 init 接管。
void proc_reparent_children(ProcessControlBlock *p)
{
    assert(!intr_get());
    ProcessControlBlock *init = &processes[0];
    bool adopted = false;
    for (int i = 0; i < MAX_TASKS; i++) {
        ProcessControlBlock *child = &processes[i];
        if (child->used && child->parent == p) {
            child->parent = init;
            adopted = true;
        }
    }
    if (!adopted)
        return;

    // 已经退出的子进程不会再次唤醒 init。
    wake_all(&init->child_exit_wait);
}


// fork 和 exec 只允许主线程单独执行，未回收的僵尸线程也占用 TID。
static bool proc_can_fork_or_exec(ProcessControlBlock *p)
{
    // 当前进程只允许存在 0 号主线程
    if (p->exiting || current_thread()->tid != 0 || p->live_threads != 1)
        return false;

    for (int tid = 1; tid < MAX_THREADS; ++tid)
        if (p->tid_used[tid])
            return false;

    return true;
}


int proc_fork(void)
{
    // 获取当前进程 PCB 和线程 TCB
    ProcessControlBlock *parent = proc_current();
    TaskControlBlock *old       = current_thread();
    if (!proc_can_fork_or_exec(parent))
        return -1;

    // 给子进程分配 PCB
    ProcessControlBlock *child = proc_alloc();
    if (!child)
        return -1;

    // 继承父进程 PCB 的程序映射
    child->base_size   = parent->base_size;
    child->ustack_base = parent->ustack_base;
    child->entry       = parent->entry;
    if (uvm_copy(&parent->pagetable, &child->pagetable, child->base_size) < 0)
        goto fail;

    // 继承主线程的用户栈
    TaskControlBlock *newt = thread_create_in_proc(child, child->entry, 0, 0, old->priority);
    if (!newt)
        goto fail;
    PageTableEntry *src = find_pte(&parent->pagetable,
                                   floor_virt(virt_addr_from_size_t(old->ustack - PAGE_SIZE)));
    PageTableEntry *dst = find_pte(
        &child->pagetable, floor_virt(virt_addr_from_size_t(newt->ustack - PAGE_SIZE)));
    memcpy((void *)PTE2PA(dst->bits), (void *)PTE2PA(src->bits), PAGE_SIZE);

    // 子进程从同一个 ecall 返回，返回值为 0，并使用自己的内核栈。
    TrapContext *cx = (TrapContext *)newt->trap_cx_paddr;
    memcpy(cx, (void *)old->trap_cx_paddr, sizeof(*cx));
    cx->a0 = 0;
    cx->kernel_sp = newt->kstack;

    child->parent = parent;
    fs_fd_clone(child, parent);
    return child->pid;

fail:
    assert(child != proc_current() && !child->live_threads);
    fs_fd_close_all(child);
    proc_pagetable_free(&child->pagetable, child->base_size);
    memset(child, 0, sizeof(*child));
    return -1;
}

// 替换当前进程的执行程序
int proc_execve(const char *name)
{
    ProcessControlBlock *p = proc_current();
    TaskControlBlock *t = current_thread();
    if (!proc_can_fork_or_exec(p))
        return -1;

    // 先构建新地址空间，失败时保留原程序。
    LoadedImage image = {0};
    const EmbeddedApp *app = app_lookup(name);
    if (!app || proc_pagetable_init(&image.pagetable) < 0)
        return -1;
    if (load_elf(app, &image) < 0)
        goto fail_image;

    u64 new_stack = image.ustack_base + PAGE_SIZE;
    if (new_stack + PAGE_SIZE >= t->trap_cx_va)
        goto fail_image;
    PhysPageNum stack_page = kalloc();
    if (!stack_page.value)
        goto fail_image;
    if (page_table_try_map(&image.pagetable, floor_virt((VirtAddr){new_stack}), stack_page,
                          PTE_R | PTE_W | PTE_U) < 0) {
        kfree(stack_page);
        goto fail_image;
    }

    // 新旧页表共用 Trap 上下文，解除映射时保留物理页。
    if (page_table_try_map(&image.pagetable, floor_virt((VirtAddr){t->trap_cx_va}),
                          floor_phys((PhysAddr){t->trap_cx_paddr}), PTE_R | PTE_W) < 0)
        goto fail_stack;
    if (t->exit_requested)
        goto fail_trap;

    // 提交新程序，再释放旧地址空间。
    PageTable old_pt = p->pagetable;
    VirtAddr old_end = p->base_size;
    u64 old_stack    = t->ustack - PAGE_SIZE;
    p->pagetable     = image.pagetable;
    p->base_size     = image.base_size;
    p->ustack_base   = image.ustack_base;
    p->entry         = image.entry;

    t->ustack = new_stack + PAGE_SIZE;
    trap_context_init(t, p->entry, 0, 0);
    page_table_unmap_free(&old_pt, floor_virt(virt_addr_from_size_t(old_stack)));
    page_table_unmap(&old_pt, floor_virt(virt_addr_from_size_t(t->trap_cx_va)), NULL);
    proc_pagetable_free(&old_pt, old_end);

    return 0;

fail_trap:
    page_table_unmap(&image.pagetable, floor_virt(virt_addr_from_size_t(t->trap_cx_va)), NULL);
fail_stack:
    page_table_unmap_free(&image.pagetable, floor_virt(virt_addr_from_size_t(new_stack)));
fail_image:
    proc_pagetable_free(&image.pagetable, image.base_size);
    return -1;
}

