#include <timeros/os.h>
#include <timeros/task.h>
static ProcessControlBlock processes[MAX_TASKS];
static TaskControlBlock tasks[MAX_THREADS];
static struct list_head ready_lists[MAX_PRIORITIES];
/* Points at the last selected node, or the list sentinel before first use. */
static struct list_head *ready_cursor[MAX_PRIORITIES];
static u32 ready_bitmap;
static bool need_resched;
static int current_slot = -1;
static int nextpid;
static TaskContext boot_context;
static TaskContext idle_context;
static char idle_stack[PAGE_SIZE] __attribute__((aligned(PAGE_SIZE)));
static bool scheduler_started;
#if TIMEROS_IRQ_DEBUG
static IrqState boot_irq_state, idle_irq_state;

IrqState *irq_task_context(void)
{
    TaskControlBlock *t = current_thread();
    return t ? &t->irq_state :
        (scheduler_started ? &idle_irq_state : &boot_irq_state);
}
#endif
#ifdef TIMEROS_SCHED_SELFTEST
#include <selftest.h>
#endif

static void idle_main(void);
extern PageTable kernel_pagetable;
extern u64 kernel_satp;
extern char trampoline[];

static u32 priority_mask(unsigned priority)
{
    assert(priority < MAX_PRIORITIES);
    return (u32)1U << priority;
}

static void ready_enqueue(TaskControlBlock *t)
{
    assert(!intr_get() && t && t->priority < MAX_PRIORITIES);
    assert((t->task_state == Ready || t->task_state == Running) &&
           !list_linked(&t->ready_node));
    struct list_head *head = &ready_lists[t->priority];
    bool was_empty = list_empty(head);
    list_add_tail(&t->ready_node, head);
    ready_bitmap |= priority_mask(t->priority);
    if (was_empty) ready_cursor[t->priority] = head;

    TaskControlBlock *current = current_thread();
    if (!current || t->priority > current->priority) need_resched = true;
}

static void ready_dequeue(TaskControlBlock *t)
{
    assert(!intr_get() && t && t->priority < MAX_PRIORITIES);
    assert(list_linked(&t->ready_node));
    unsigned priority = t->priority;
    struct list_head *head = &ready_lists[priority];
    assert(t->ready_node.next->prev == &t->ready_node &&
           t->ready_node.prev->next == &t->ready_node);
    if (ready_cursor[priority] == &t->ready_node)
        ready_cursor[priority] = t->ready_node.prev;
    list_del_init(&t->ready_node);
    if (list_empty(head)) {
        ready_bitmap &= ~priority_mask(priority);
        ready_cursor[priority] = head;
    }
}

static int highest_ready_priority(void)
{
    if (!ready_bitmap) return -1;
    for (int priority = MAX_PRIORITIES - 1; priority >= 0; --priority)
        if (ready_bitmap & priority_mask((unsigned)priority)) return priority;
    return -1;
}

static TaskControlBlock *next_ready_task(unsigned priority)
{
    struct list_head *head = &ready_lists[priority];
    assert(!list_empty(head));
    struct list_head *cursor = ready_cursor[priority];
    assert(cursor == head || list_linked(cursor));
    struct list_head *node = cursor->next;
    if (node == head) node = head->next;
    TaskControlBlock *t = list_entry(node, TaskControlBlock, ready_node);
    ready_cursor[priority] = node;
    return t;
}

static TaskContext tcx_init(u64 kstack_top)
{
    TaskContext cx;
    memset(&cx, 0, sizeof(cx));
    cx.ra = (reg_t)trap_return;
    cx.sp = kstack_top;
    return cx;
}

void procinit(void)
{
    memset(processes, 0, sizeof(processes));
    memset(tasks, 0, sizeof(tasks));
    for (unsigned i = 0; i < MAX_THREADS; ++i) list_init(&tasks[i].ready_node);
    ready_bitmap = 0;
    need_resched = false;
    for (unsigned priority = 0; priority < MAX_PRIORITIES; ++priority) {
        list_init(&ready_lists[priority]);
        ready_cursor[priority] = &ready_lists[priority];
    }
    current_slot = -1;
    nextpid = 0;
    scheduler_started = false;
    memset(&boot_context, 0, sizeof(boot_context));
    memset(&idle_context, 0, sizeof(idle_context));
    idle_context.ra = (reg_t)idle_main;
    idle_context.sp = (reg_t)(idle_stack + sizeof(idle_stack));
}

static int new_pagetable(PageTable *pt)
{
    pt->root_ppn = kalloc();
    if (!pt->root_ppn.value) return -1;
    if (PageTable_try_map(pt, TRAMPOLINE, (u64)trampoline, PTE_R | PTE_X) < 0) {
        kfree(pt->root_ppn);
        pt->root_ppn.value = 0;
        return -1;
    }
    return 0;
}

ProcessControlBlock *allocproc(void)
{
    for (int i = 0; i < MAX_TASKS; i++) {
        ProcessControlBlock *p = &processes[i];
        if (p->used) continue;
        memset(p, 0, sizeof(*p));
        if (new_pagetable(&p->pagetable) < 0) return 0;
    p->pid = nextpid++;
    p->used = true;
    wait_queue_init(&p->child_exit_wait);
    fs_fd_init(p);
    return p;
    }
    return 0;
}

static int alloc_tid(ProcessControlBlock *p)
{
    for (int i = 0; i < MAX_THREADS; i++)
        if (!p->tid_used[i]) { p->tid_used[i] = true; return i; }
    return -1;
}

static int user_executable(ProcessControlBlock *p, u64 va)
{
    if (!va || (va & 1) || va >= TRAMPOLINE - MAX_THREADS * PAGE_SIZE)
        return 0;
    PageTableEntry *pte = find_pte(&p->pagetable, floor_virts(virt_addr_from_size_t(va)));
    return pte && (pte->bits & (PTE_U | PTE_X)) == (PTE_U | PTE_X);
}

static TaskControlBlock *make_thread(ProcessControlBlock *p, u64 entry, u64 arg,
                                     u64 return_stub, unsigned priority)
{
    if (priority >= MAX_PRIORITIES) return 0;
    // 分配 TID 和 TCB
    int tid = alloc_tid(p);
    if (tid < 0) return 0;
    TaskControlBlock *t = 0;
    for (int i = 0; i < MAX_THREADS; i++)
        if (tasks[i].task_state == UnInit) { t = &tasks[i]; break; }
    if (!t) { p->tid_used[tid] = false; return 0; }
    assert(!t->wait_entry && !t->wait_queue);
    mutex_assert_unheld(t);
    irq_assert_thread_clean(t);
    memset(t, 0, sizeof(*t));
    t->tid = tid;
    t->priority = priority;
    list_init(&t->ready_node);
    t->process = p;

    t->trap_cx_va = THREAD_TRAPFRAME(tid);
    if (p->ustack_base > THREAD_TRAPFRAME(MAX_THREADS - 1) -
                          (2 * MAX_THREADS + 2) * PAGE_SIZE) {
        memset(t, 0, sizeof(*t));
        list_init(&t->ready_node);
        p->tid_used[tid] = false;
        return 0;
    }
    u64 stack_bottom = p->ustack_base + ((u64)tid * 2 + 1) * PAGE_SIZE;
    t->ustack = stack_bottom + PAGE_SIZE;
    if (t->ustack <= stack_bottom || t->ustack >= t->trap_cx_va - PAGE_SIZE ||
        find_pte(&p->pagetable, floor_virts(virt_addr_from_size_t(stack_bottom))) ||
        find_pte(&p->pagetable, floor_virts(virt_addr_from_size_t(t->trap_cx_va))))
        goto fail;
    PhysPageNum page = kalloc();
    if (!page.value) goto fail;
    t->trap_cx_paddr = phys_addr_from_phys_page_num(page).value;
    page = kalloc();
    if (!page.value) goto fail;
    u64 user_stack_pa = phys_addr_from_phys_page_num(page).value;
    page = kalloc();
    if (!page.value) { kfree(floor_phys(phys_addr_from_size_t(user_stack_pa))); goto fail; }
    t->kstack_paddr = phys_addr_from_phys_page_num(page).value;
    u64 kstack_bottom = KSTACK((int)(t - tasks));
    t->kstack = kstack_bottom + PAGE_SIZE;
    if (PageTable_try_map(&p->pagetable, t->trap_cx_va, t->trap_cx_paddr, PTE_R | PTE_W) < 0) {
        kfree(floor_phys(phys_addr_from_size_t(user_stack_pa)));
        goto fail;
    }
    if (PageTable_try_map(&p->pagetable, stack_bottom, user_stack_pa, PTE_R | PTE_W | PTE_U) < 0) {
        kfree(floor_phys(phys_addr_from_size_t(user_stack_pa)));
        goto fail;
    }
    if (PageTable_try_map(&kernel_pagetable, kstack_bottom, t->kstack_paddr, PTE_R | PTE_W) < 0)
        goto fail;
    sfence_vma();
    for (int i = 0; i < MAX_THREADS; i++) {
        TaskControlBlock *other = &tasks[i];
        if (other == t || other->process != p || other->task_state == UnInit) continue;
        assert(other->trap_cx_va != t->trap_cx_va);
        assert(other->trap_cx_paddr != t->trap_cx_paddr);
        assert(other->ustack != t->ustack);
        assert(other->kstack != t->kstack);
    }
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
    t->task_context = tcx_init(t->kstack);
    t->task_state = Ready;
    ready_enqueue(t);
    p->live_threads++;
    return t;
fail:
    if (t->kstack_paddr) kfree(floor_phys(phys_addr_from_size_t(t->kstack_paddr)));
    if (t->trap_cx_paddr) {
        uvmunmap(&p->pagetable, floor_virts(virt_addr_from_size_t(t->trap_cx_va)), 1, 0);
        kfree(floor_phys(phys_addr_from_size_t(t->trap_cx_paddr)));
    }
    uvmunmap(&p->pagetable, floor_virts(virt_addr_from_size_t(stack_bottom)), 1, 1);
    memset(t, 0, sizeof(*t));
    list_init(&t->ready_node);
    p->tid_used[tid] = false;
    return 0;
}

void app_init(void)
{
    ProcessControlBlock *p = &processes[0];
    if (!p->used || !make_thread(p, p->entry, 0, 0, DEFAULT_PRIORITY))
        panic("app_init: no thread");
}

TaskControlBlock *current_thread(void)
{
    return current_slot >= 0 ? &tasks[current_slot] : 0;
}

int scheduler_is_started(void) { return scheduler_started; }

ProcessControlBlock *current_proc(void)
{
    TaskControlBlock *t = current_thread();
    return t ? t->process : 0;
}

u64 get_current_trap_cx(void) { return current_thread()->trap_cx_paddr; }
u64 current_thread_user_token(void) { return MAKE_SATP(current_proc()->pagetable.root_ppn.value); }
int allocpid(void) { return nextpid++; }

void schedule(void)
{
    reg_t sie = irq_save_raw(); /* Lives on THIS caller's stack across __switch. */
    assert(!in_hard_interrupt());
    need_resched = false;
    TaskControlBlock *old = current_thread();
    if (!old) irq_assert_current_clean();
    TaskContext *oldcx = old ? &old->task_context :
        (scheduler_started ? &idle_context : &boot_context);
    if (old && old->task_state == Running) old->task_state = Ready;
    int priority = highest_ready_priority();
    scheduler_started = true;
    if (priority >= 0) {
        TaskControlBlock *next = next_ready_task((unsigned)priority);
        assert(next->task_state == Ready || next->task_state == Running);
        next->task_state = Running;
        int next_slot = (int)(next - tasks);
        if (next_slot == current_slot) {
            irq_restore_raw(sie);
            return;
        }
        current_slot = next_slot;
        __switch(oldcx, &next->task_context);
    } else if (oldcx != &idle_context) {
        current_slot = -1;
        __switch(oldcx, &idle_context);
    }
    irq_restore_raw(sie);
}

void schedule_if_requested(void)
{
    assert(!intr_get() && !in_hard_interrupt());
    if (need_resched) schedule();
}

void task_block_current(void)
{
    TaskControlBlock *t = current_thread();
    assert(!intr_get() && t && t->task_state == Running);
    ready_dequeue(t);
    t->task_state = Blocked;
}

void task_wake(TaskControlBlock *t)
{
    assert(!intr_get() && t && t->task_state == Blocked);
    t->task_state = Ready;
    ready_enqueue(t);
}

static void idle_main(void)
{
    assert(!intr_get() && !current_thread());
    set_kernel_trap_entry();
    for (;;) {
        assert(!intr_get());
        irq_assert_current_clean();
        if (ready_bitmap) {
            schedule();
            continue;
        }
#ifdef TIMEROS_SCHED_SELFTEST
        selftest_before_wfi();
#endif
        irq_assert_current_clean();
        /* Pending individually-enabled interrupts wake WFI even with SIE=0.
         * Keep the empty check and WFI indivisible to the S-mode handler. */
        asm volatile("wfi" ::: "memory");
        intr_on();
        asm volatile("nop" ::: "memory");
        intr_off();
    }
}

void run_first_task(void)
{
    irq_assert_current_clean();
    schedule();
    panic("run_first_task returned");
}

#ifdef TIMEROS_SCHED_SELFTEST
/* No process-less TCBs or exceptions in production reap/free paths. */
static struct {
    int (*entry)(u64);
    u64 arg;
} test_starts[MAX_THREADS];

static void test_thread_start(void)
{
    assert(!intr_get() && current_proc());
    set_kernel_trap_entry();
    int slot = current_slot;
    int (*entry)(u64) = test_starts[slot].entry;
    u64 arg = test_starts[slot].arg;
    test_starts[slot].entry = 0;
    task_exit_if_requested();
    thread_exit(entry(arg));
}

TaskControlBlock *selftest_thread(ProcessControlBlock *p, int (*entry)(u64), u64 arg)
{
    return selftest_thread_priority(p, entry, arg, DEFAULT_PRIORITY);
}

TaskControlBlock *selftest_thread_priority(ProcessControlBlock *p,
                                           int (*entry)(u64), u64 arg,
                                           unsigned priority)
{
    assert(!intr_get() && p && entry);
    if (priority >= MAX_PRIORITIES) return 0;
    TaskControlBlock *t = make_thread(p, 0, 0, 0, priority);
    if (!t) return 0;
    int slot = (int)(t - tasks);
    test_starts[slot].entry = entry;
    test_starts[slot].arg = arg;
    t->task_context.ra = (reg_t)test_thread_start;
    return t; /* SIE=0 throughout construction; ready task not yet visible. */
}

int selftest_scheduler_consistent(void)
{
    unsigned seen = 0;
    for (unsigned priority = 0; priority < MAX_PRIORITIES; ++priority) {
        struct list_head *head = &ready_lists[priority];
        if (list_empty(head)) {
            if (ready_bitmap & priority_mask(priority)) return 0;
            if (ready_cursor[priority] != head) return 0;
            continue;
        }
        if (!(ready_bitmap & priority_mask(priority))) return 0;
        if (ready_cursor[priority] != head) {
            bool cursor_found = false;
            for (struct list_head *node = head->next; node != head; node = node->next)
                if (node == ready_cursor[priority]) cursor_found = true;
            if (!cursor_found) return 0;
        }
        for (struct list_head *node = head->next; node != head; node = node->next) {
            TaskControlBlock *t = list_entry(node, TaskControlBlock, ready_node);
            if (t < tasks || t >= tasks + MAX_THREADS || t->priority != priority ||
                (t->task_state != Ready && t->task_state != Running)) return 0;
            if (++seen > MAX_THREADS) return 0;
        }
    }
    for (unsigned i = 0; i < MAX_THREADS; ++i) {
        TaskControlBlock *t = &tasks[i];
        bool should_be_ready = t->task_state == Ready || t->task_state == Running;
        if (should_be_ready != (bool)list_linked(&t->ready_node)) return 0;
    }
    return 1;
}
#endif

static void reap_thread(TaskControlBlock *t)
{
    ProcessControlBlock *p = t->process;
    if (!p || t == current_thread()) panic("reap running thread");
    reg_t sie = irq_save();
    mutex_assert_unheld(t);
    irq_assert_thread_clean(t);
    assert(t->task_state == Zombie);
    assert(!t->wait_entry && !t->wait_queue && !t->wait_interruptible);
    wait_queue_remove(t);
    u64 stack_bottom = t->ustack - PAGE_SIZE;
    uvmunmap(&p->pagetable, floor_virts(virt_addr_from_size_t(stack_bottom)), 1, 1);
    uvmunmap(&p->pagetable, floor_virts(virt_addr_from_size_t(t->trap_cx_va)), 1, 1);
    uvmunmap(&kernel_pagetable, floor_virts(virt_addr_from_size_t(t->kstack - PAGE_SIZE)), 1, 1);
    sfence_vma();
    p->tid_used[t->tid] = false;
    memset(t, 0, sizeof(*t));
    list_init(&t->ready_node);
    irq_restore(sie);
}

void children_proc_clear(ProcessControlBlock *p)
{
    assert(!intr_get());
    bool adopted = false;
    for (int i = 0; i < MAX_TASKS; i++)
        if (processes[i].used && processes[i].parent == p) {
            processes[i].parent = &processes[0];
            adopted = true;
        }
    /* Reparenting an already-zombie child is also a change in init's wait
     * predicate. Notify even when no new child exit IRQ/event will follow. */
    if (adopted) {
        wake_all(&processes[0].child_exit_wait);
#ifdef TIMEROS_SCHED_SELFTEST
        if (test_reparent_action) test_reparent_action();
#endif
    }
}

void freeproc(ProcessControlBlock *p)
{
    if (!p || !p->used || p == current_proc()) panic("freeproc: active");
    reg_t sie = irq_save();
    for (int i = 0; i < MAX_THREADS; i++)
        if (tasks[i].process == p) mutex_assert_unheld(&tasks[i]);
    assert(p->zombie && p->cleanup_done && p->live_threads == 0);
    for (int i = 0; i < MAX_THREADS; i++)
        if (tasks[i].process == p) {
            irq_assert_thread_clean(&tasks[i]);
            assert(tasks[i].task_state == Zombie);
            assert(!tasks[i].wait_entry && !tasks[i].wait_queue && !tasks[i].wait_interruptible);
        }
    assert(list_empty(&p->child_exit_wait.head));
    for (int i = 0; i < MAX_FD; ++i) assert(!p->fds[i]);
    for (int i = 0; i < MAX_THREADS; i++)
        if (tasks[i].process == p) reap_thread(&tasks[i]);
    proc_freepagetable(&p->pagetable, p->base_size);
    memset(p, 0, sizeof(*p));
    irq_restore(sie);
}

static void discard_unstarted(ProcessControlBlock *p)
{
    fs_assert_locked();
    assert(p && p != current_proc() && !p->live_threads);
    for (int i = 0; i < MAX_THREADS; ++i) assert(tasks[i].process != p);
    fs_fd_close_all_locked(p);
    proc_freepagetable(&p->pagetable, p->base_size);
    memset(p, 0, sizeof(*p));
}

static int sole_main_thread(ProcessControlBlock *p)
{
    if (current_thread()->tid != 0 || p->live_threads != 1) return 0;
    for (int i = 0; i < MAX_THREADS; i++)
        if (tasks[i].process == p && &tasks[i] != current_thread()) return 0;
    return 1;
}

int __sys_fork(void)
{
    ProcessControlBlock *parent = current_proc();
    TaskControlBlock *old = current_thread();
    if (parent->exiting || !sole_main_thread(parent)) return -1;
    if (fs_lock_interruptible() < 0) return -1;
    ProcessControlBlock *child = allocproc();
    if (!child) { fs_unlock(); return -1; }
    child->base_size = parent->base_size;
    child->ustack_base = parent->ustack_base;
    child->entry = parent->entry;
    if (uvmcopy(&parent->pagetable, &child->pagetable, child->base_size) < 0) {
        discard_unstarted(child);
        fs_unlock();
        return -1;
    }
    TaskControlBlock *newt = make_thread(child, child->entry, 0, 0, old->priority);
    if (!newt) { discard_unstarted(child); fs_unlock(); return -1; }
    PageTableEntry *src = find_pte(&parent->pagetable,
        floor_virts(virt_addr_from_size_t(old->ustack - PAGE_SIZE)));
    PageTableEntry *dst = find_pte(&child->pagetable,
        floor_virts(virt_addr_from_size_t(newt->ustack - PAGE_SIZE)));
    memcpy((void *)PTE2PA(dst->bits), (void *)PTE2PA(src->bits), PAGE_SIZE);
    memcpy((void *)newt->trap_cx_paddr, (void *)old->trap_cx_paddr, sizeof(TrapContext));
    ((TrapContext *)newt->trap_cx_paddr)->a0 = 0;
    ((TrapContext *)newt->trap_cx_paddr)->kernel_sp = newt->kstack;
    child->parent = parent;
    fs_fd_clone_locked(child, parent);
    fs_unlock();
    return child->pid;
}

int exec(const char *name)
{
    ProcessControlBlock *p = current_proc();
    TaskControlBlock *t = current_thread();
    if (p->exiting || !sole_main_thread(p) || fs_lock_interruptible() < 0) return -1;
    LoadedImage image = {0};
    efs_u32 inode;
    int loaded = -1;
    if (efs_lookup(fs_instance(), name, &inode) == 0 &&
        new_pagetable(&image.pagetable) == 0)
        loaded = load_elf(inode, &image);
    fs_unlock(); /* No full image rollback, stack work or commit under FS. */
    if (loaded < 0) goto fail_image;
#ifdef TIMEROS_SCHED_SELFTEST
    if (test_exec_stack_action) test_exec_stack_action();
#endif

    u64 new_stack = image.ustack_base + PAGE_SIZE;
    PhysPageNum stack_page = {.value = 0};
    bool stack_mapped = false, trap_mapped = false;
    stack_page = kalloc();
    if (!stack_page.value || new_stack + PAGE_SIZE >= t->trap_cx_va) goto fail_stack;
    if (PageTable_try_map(&image.pagetable, new_stack,
            phys_addr_from_phys_page_num(stack_page).value, PTE_R | PTE_W | PTE_U) < 0)
        goto fail_stack;
    stack_mapped = true;
    if (PageTable_try_map(&image.pagetable, t->trap_cx_va,
            t->trap_cx_paddr, PTE_R | PTE_W) < 0) goto fail_stack;
    trap_mapped = true;
#ifdef TIMEROS_SCHED_SELFTEST
    if (test_exec_precommit_action && test_exec_precommit_action()) goto fail_stack;
#endif
    if (t->exit_requested) goto fail_stack;
    PageTable old_pt = p->pagetable;
    u64 old_size = p->base_size, old_stack = t->ustack - PAGE_SIZE;
    p->pagetable = image.pagetable;
    p->base_size = image.base_size;
    p->ustack_base = image.ustack_base;
    p->entry = image.entry;
    t->ustack = new_stack + PAGE_SIZE;
    TrapContext *cx = (TrapContext *)t->trap_cx_paddr;
    memset(cx, 0, sizeof(*cx));
    cx->sstatus = (r_sstatus() & ~SSTATUS_SPP) | SSTATUS_SPIE;
    cx->sepc = p->entry;
    cx->sp = t->ustack;
    cx->kernel_satp = kernel_satp;
    cx->kernel_sp = t->kstack;
    cx->trap_handler = (u64)trap_handler;
    uvmunmap(&old_pt, floor_virts(virt_addr_from_size_t(old_stack)), 1, 1);
    uvmunmap(&old_pt, floor_virts(virt_addr_from_size_t(t->trap_cx_va)), 1, 0);
    proc_freepagetable(&old_pt, old_size);
    return 0;

fail_stack:
    if (trap_mapped)
        uvmunmap(&image.pagetable, floor_virts(virt_addr_from_size_t(t->trap_cx_va)), 1, 0);
    if (stack_mapped)
        uvmunmap(&image.pagetable, floor_virts(virt_addr_from_size_t(new_stack)), 1, 1);
    else if (stack_page.value) kfree(stack_page);
fail_image:
    if (image.pagetable.root_ppn.value) proc_freepagetable(&image.pagetable, image.base_size);
    return -1;
}

int thread_create(u64 entry, u64 arg, u64 return_stub)
{
    ProcessControlBlock *p = current_proc();
    if (p->exiting || current_thread()->exit_requested) return -1;
    if (!user_executable(p, entry) || !user_executable(p, return_stub)) return -1;
    TaskControlBlock *t = make_thread(p, entry, arg, return_stub,
                                      current_thread()->priority);
    return t ? t->tid : -1;
}

/* Reference: NXOS process/thread exit notification. Termination is a
 * request here, not forced stack disposal or automatic mutex unlocking. */
static void request_process_exit(ProcessControlBlock *p, int code)
{
    assert(!intr_get() && !in_hard_interrupt() && p && p->used && p->pid != 0);
    if (p->zombie) return;
    if (!p->exiting) { p->exiting = true; p->exit_code = code; }
    for (int i = 0; i < MAX_THREADS; ++i)
        if (tasks[i].process == p && tasks[i].task_state != Zombie) {
            tasks[i].exit_requested = true;
            wait_queue_interrupt(&tasks[i]);
        }
}

#ifdef TIMEROS_SCHED_SELFTEST
void selftest_request_exit(ProcessControlBlock *p, int code) { request_process_exit(p, code); }
#endif

void task_exit_if_requested(void)
{
    assert(!intr_get() && !in_hard_interrupt());
    TaskControlBlock *t = current_thread();
    assert(t && t->task_state == Running);
    if (t->exit_requested) {
        mutex_assert_unheld(t);
        irq_assert_thread_clean(t);
        thread_exit(t->process->exit_code);
    }
}

void thread_exit(int code)
{
    intr_off();
    TaskControlBlock *t = current_thread();
    ProcessControlBlock *p = t->process;
    mutex_assert_unheld(t);
    irq_assert_thread_clean(t);
    assert(t->task_state == Running && !t->wait_entry && !t->wait_interruptible);
    if (p->pid == 0 && p->live_threads == 1) panic("init exiting");
    if (p->exiting) code = p->exit_code;
    if (p->live_threads == 1) {
        /* Keep this thread Running/live while final close sleeps on FS.
         * Parents cannot observe Zombie or free this active kernel stack. */
        fs_fd_close_all(p);
        mutex_assert_unheld(t);
        irq_assert_thread_clean(t);
        p->cleanup_done = true;
        children_proc_clear(p);
    }
    if (p->exiting) code = p->exit_code; /* Request may arrive during final close. */
    t->exit_code = code;
    ready_dequeue(t);
    t->task_state = Zombie;
    --p->live_threads;
    if (!p->live_threads) {
        assert(p->cleanup_done);
        if (!p->exiting) p->exit_code = code;
        p->zombie = true;
        if (p->parent) wake_all(&p->parent->child_exit_wait);
    }
    schedule();
    panic("thread_exit returned");
}

void exit_current_and_run_next(u64 exit_code)
{
    intr_off();
    TaskControlBlock *self = current_thread();
    mutex_assert_unheld(self);
    irq_assert_thread_clean(self);
    request_process_exit(self->process, (int)exit_code);
    thread_exit(self->process->exit_code);
}

/* Nonblocking sibling status query; an unfinished thread still returns -2. */
int waittid(u64 tid)
{
    ProcessControlBlock *p = current_proc();
    if (tid >= MAX_THREADS || tid == (u64)current_thread()->tid || !p->tid_used[tid])
        return -1;
    for (int i = 0; i < MAX_THREADS; i++) {
        TaskControlBlock *t = &tasks[i];
        if (t->process != p || (u64)t->tid != tid) continue;
        if (t->task_state != Zombie) return -2;
        int code = t->exit_code;
        reap_thread(t);
        return code;
    }
    return -1;
}

/* Process wait is a join point (shell fork/exec), so it blocks.
 * Thread waittid remains a nonblocking status query returning -2. */
int wait(void)
{
    assert(!in_hard_interrupt() && current_thread() && !current_thread()->held_count);
    ProcessControlBlock *p = current_proc();
    reg_t sie = irq_save();
    int result = -1;
    for (;;) {
        if (current_thread()->exit_requested) break;
        bool havekids = false;
        for (int i = 0; i < MAX_TASKS; i++) {
            ProcessControlBlock *child = &processes[i];
            if (!child->used || child->parent != p) continue;
            havekids = true;
            if (child->zombie) {
                result = child->pid;
                freeproc(child);
                goto out_wait;
            }
        }
        if (!havekids) break;
#ifdef TIMEROS_SCHED_SELFTEST
        if (test_wait_before_sleep_action) test_wait_before_sleep_action();
#endif
        if (sleep_on_interruptible(&p->child_exit_wait) < 0) break;
    }
out_wait:
    irq_restore(sie);
    return result; /* Cancellation unwinds to the caller's safe boundary. */
}
