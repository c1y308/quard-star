#include <timeros/os.h>
#include <timeros/stack.h>

/* ==================== 1. 内存分配 ==================== */

typedef struct {
    u64 current;     // [current, end) 是从未分配过的物理页
    u64 end;
    Stack recycled;  // 已回收的物理页号，后进先出
} StackFrameAllocator;


static StackFrameAllocator allocator;
extern char kernelend[];

// 内核对象按整页分配，16 字节的对象头保证返回地址对齐。
typedef struct { u64 pages, magic; } ObjectHeader;


void frame_allocator_init(void)
{
    assert(!allocator.end);

    allocator.current = PGROUNDUP((u64)kernelend) / PAGE_SIZE;
    allocator.end     = PHYSTOP / PAGE_SIZE;

    assert(allocator.current < allocator.end);
    stack_init(&allocator.recycled);
}


// 当尾部空间不够分配多页时，从回收栈中寻找
static u64 take_contiguous_pages(size_t count)
{
    Stack *stack = &allocator.recycled;
    u64 unused   = allocator.end - allocator.current;
    // top + 1 是栈中元素数量
    if (count > unused + (stack->top + 1))
        return 0;

    // 尝试在回收栈中找到连续页
    for (int i = stack->top; i >= 0; --i) {
        u64 first = stack->data[i];
        if (count > allocator.end - first)
            continue;
        u64 limit = first + count;
        // 区间可以跨过 current，只需确认已分配过的部分全部在栈中。
        u64 needed = (limit < allocator.current ? limit : allocator.current) - first;
        for (int j = 0; j <= stack->top; ++j) {
            if (stack->data[j] >= first && stack->data[j] < limit)
                --needed;
        }
        if (needed)
            continue;

        // 找齐后再移除，保持其余页号的相对顺序。
        int kept = 0;
        for (int j = 0; j <= stack->top; ++j) {
            u64 ppn = stack->data[j];
            if (ppn < first || ppn >= limit)
                stack->data[kept++] = ppn;
        }
        stack->top = kept - 1;
        if (limit > allocator.current)
            allocator.current = limit;
        return first;
    }

    return 0;
}

// 分配多页
PhysPageNum kalloc_pages(size_t count)
{
    assert(allocator.end && !in_hard_interrupt());
    if (!count)
        return (PhysPageNum){0};

    // 进入临界区
    reg_t sie = irq_save();
    u64 first;

    // 申请单页，回收栈非空
    if (count == 1 && !stack_is_empty(&allocator.recycled)) {
        first = stack_pop(&allocator.recycled);
    }
    // 未分配区域足够
    else if (count <= allocator.end - allocator.current) {
        first = allocator.current;
        allocator.current += count;
    } 
    // 未分配区域不足
    else {
        first = take_contiguous_pages(count);
    }
    irq_restore(sie);

    if (first)
        memset((void *)(first * PAGE_SIZE), 0, count * PAGE_SIZE);

    return (PhysPageNum){first};
}

// 分配 1 页
PhysPageNum kalloc(void)     { return kalloc_pages(1); }

// 按字节分配页
void *kzalloc(size_t bytes)
{
    if (!bytes || bytes > PHYSTOP - KERNBASE - PAGE_SIZE)
        return 0;

    // 分配的字节数要加上 Header，计算所需页数
    size_t pages = (bytes + sizeof(ObjectHeader) + PAGE_SIZE - 1) / PAGE_SIZE;
    // 连续分配多页
    PhysPageNum page = kalloc_pages(pages);
    if (!page.value)
        return 0;
    // 分配得到的页起始写入 ObjectHeader
    ObjectHeader *header = (void *)(page.value * PAGE_SIZE);
    header->pages = pages;
    header->magic = 0x4f424a4543544d45ULL;

    return header + 1;
}


// 释放连续多页
void kfree_pages(PhysPageNum page, size_t count)
{
    assert(allocator.end && !in_hard_interrupt());

    // 关闭中断进入临界区
    reg_t sie = irq_save();

    // 检查物理页号上界下界是否合法
    u64 first = page.value;
    assert(first >= PGROUNDUP((u64)kernelend) / PAGE_SIZE && first < allocator.current);
    assert(count && count <= allocator.current - first);

    // 检查整段页是否有重复释放
    Stack *stack = &allocator.recycled;
    for (int i = 0; i <= stack->top; ++i)   // 遍历栈中的元素
        assert(stack->data[i] < first || stack->data[i] >= first + count);

    // 将物理页号压入回收栈
    for (u64 ppn = first; ppn < first + count; ++ppn)
        stack_push(stack, ppn);

    irq_restore(sie);
}

// 释放 1 页
void kfree(PhysPageNum page) { kfree_pages(page, 1); }

// 按字节释放指定地址
void kzfree(void *object)
{
    if (!object) return;
    ObjectHeader *header = (ObjectHeader *)object - 1;
    assert(header->magic == 0x4f424a4543544d45ULL);
    size_t pages  = header->pages;
    header->magic = 0;

    // 释放多页
    kfree_pages((PhysPageNum){(u64)header / PAGE_SIZE}, pages);
}
/* ==================== 2. 页与地址转换 ==================== */

// 物理地址与物理页号
PhysAddr phys_addr_from_size_t(uint64_t v) {
    PhysAddr addr;
    addr.value = v & ((1ULL << PA_WIDTH_SV39) - 1);
    return addr;
}

PhysPageNum phys_page_num_from_size_t(uint64_t v) {
    PhysPageNum page_num;
    page_num.value = v & ((1ULL << PPN_WIDTH_SV39) - 1);
    return page_num;
}

uint64_t size_t_from_phys_addr(PhysAddr v) {
    return v.value;
}

uint64_t size_t_from_phys_page_num(PhysPageNum v) {
    return v.value;
}

/* 从物理页号转换为实际物理地址 */
PhysAddr phys_addr_from_phys_page_num(PhysPageNum ppn)
{
    PhysAddr addr;
    addr.value = ppn.value << PAGE_SIZE_BITS ;
    return addr;
}

/* 物理地址向下取整 */
PhysPageNum floor_phys(PhysAddr phys_addr) {
    PhysPageNum phys_page_num;
    phys_page_num.value = phys_addr.value / PAGE_SIZE;
    return phys_page_num;
}

/* 物理地址向上取整 */
PhysPageNum ceil_phys(PhysAddr phys_addr) {
    PhysPageNum phys_page_num;
    phys_page_num.value = (phys_addr.value + PAGE_SIZE - 1) / PAGE_SIZE;
    return phys_page_num;
}

// 虚拟地址与虚拟页号

VirtAddr virt_addr_from_size_t(uint64_t v) {
    VirtAddr addr;
    addr.value = v & ((1ULL << VA_WIDTH_SV39) - 1);
    return addr;
}

VirtPageNum virt_page_num_from_size_t(uint64_t v) {
    VirtPageNum page_num;
    page_num.value = v & ((1ULL << VPN_WIDTH_SV39) - 1);
    return page_num;
}

uint64_t size_t_from_virt_addr(VirtAddr v) {
    if (v.value >= (1ULL << (VA_WIDTH_SV39 - 1))) {
        return v.value | ~((1ULL << VA_WIDTH_SV39) - 1);
    } else {
        return v.value;
    }
}

uint64_t size_t_from_virt_page_num(VirtPageNum v) {
    return v.value;
}

/* 虚拟地址向下取整 */
VirtPageNum floor_virt(VirtAddr virt_addr) {
    VirtPageNum virt_page_num;
    virt_page_num.value = virt_addr.value / PAGE_SIZE;
    return virt_page_num;
}

/* 把虚拟地址转换为虚拟页号 */
VirtPageNum virt_page_num_from_virt_addr(VirtAddr virt_addr)
{
    VirtPageNum vpn;
    vpn.value =  virt_addr.value / PAGE_SIZE;
    return vpn;
}


// 按字节访问物理页
uint8_t* get_bytes_array(PhysPageNum ppn)
{
    // 先从物理页号转换为物理地址
    PhysAddr addr = phys_addr_from_phys_page_num(ppn);
    return (uint8_t*) addr.value;
}

// 按 PTE 访问物理页
PageTableEntry* get_pte_array(PhysPageNum ppn)
{
    // 先从物理页号转换为物理地址
    PhysAddr addr = phys_addr_from_phys_page_num(ppn);
    return (PageTableEntry*) addr.value;
}


/* ==================== 页表项 ==================== */

// Sv39 的物理页号从第 10 位开始，低位保存标志。
static PageTableEntry pte_new(PhysPageNum ppn, uint8_t flags)
{
    return (PageTableEntry){.bits = (ppn.value << 10) | flags};
}

// 检查有效位 PTE_V。
static bool pte_is_valid(const PageTableEntry *entry)
{
    return (entry->bits & PTE_V) != 0;
}

// 提取页表项中的物理页号。
static PhysPageNum pte_ppn(const PageTableEntry *entry)
{
    return (PhysPageNum){.value = (entry->bits >> 10) & ((1UL << PPN_WIDTH_SV39) - 1)};
}

// Sv39 三级页表的索引、查找与映射

/* 拿到虚拟页号的三级索引，按照从高到低的顺序返回 */
void indexes(VirtPageNum vpn, size_t* result)
{
    size_t idx[3];
    for (int i = 2; i >= 0; i--) {
        idx[i] = vpn.value & 0x1ff;   // 1_1111_1111 = 0x1ff
        vpn.value >>= 9;
    }

    for (int i = 0; i < 3; i++) {
        result[i] = idx[i];
    }
}

// 页表查找（存在空 PTE 则创建）
PageTableEntry* find_pte_create(PageTable* pt,VirtPageNum vpn)
{

    // 拿到虚拟页号的三级索引，保存到idx数组中
    size_t idx[3];
    indexes(vpn, idx);

    // 找到根页表的所在物理页
    PhysPageNum ppn = pt->root_ppn;

    // 从根页表开始遍历，如果当前级页表中没有对应的 pte，就分配一页内存，然后创建 PTE 映射
    for (int i = 0; i < 3; i++)
    {
        //拿到具体的 PTE
        PageTableEntry* pte =  &get_pte_array(ppn)[idx[i]];

            // 找到了最终的 PTE
            if (i == 2) {
                return pte;
            }

            //如果对应索引的 PTE 为空
            if (!pte_is_valid(pte)) {
                // 分配一页物理内存作为下级页表
                PhysPageNum frame =  kalloc();
               // 在当前页新建这个索引的 PTE，将分配的内存地址写入这个 PTE
               *pte =  pte_new(frame,PTE_V);
            }

            //取出下级页表的物理页号
            ppn = pte_ppn(pte);
    }
    return NULL;
}

// 页表查找：查找有效页表项，未找到返回 NULL
PageTableEntry* find_pte(PageTable* pt, VirtPageNum vpn)
{
    // 拿到虚拟页号的三级索引，保存到idx数组中
    size_t idx[3];
    indexes(vpn, idx);

    // 找到根页表
    PhysPageNum ppn = pt->root_ppn;

    //从根节点开始遍历，如果没有索引对应的 PTE，就返回空
    for (int i = 0; i < 3; i++)
    {
        //拿到具体的页表项
        PageTableEntry* pte =  &get_pte_array(ppn)[idx[i]];

        //如果此项页表为空, 返回 NULL
        if (!pte_is_valid(pte)) {
            return NULL;
        }

        // 找到了
        if (i == 2) {
            return pte;
        }

        // 从找到的 PTE 取出下级页表的物理页号
        ppn = pte_ppn(pte);
    }
    return NULL;
}


/* 先检查起点，再用剩余页数判断范围，避免加法溢出。 */
static bool valid_map_range(VirtPageNum vpn, PhysPageNum ppn, size_t npages)
{
    const u64 vpn_limit = MAXVA / PAGE_SIZE;
    const u64 ppn_limit = 1ULL << PPN_WIDTH_SV39;
    return npages && vpn.value < vpn_limit && ppn.value < ppn_limit &&
           npages <= vpn_limit - vpn.value && npages <= ppn_limit - ppn.value;
}

// 逐页映射
void page_table_map(PageTable* pt, VirtPageNum vpn, PhysPageNum ppn, size_t npages, uint8_t flags)
{
    if (!pt->root_ppn.value || !valid_map_range(vpn, ppn, npages))
        panic("page_table_map: invalid range or root");

    // 逐页映射，先依据虚拟页找到对应的 PTE,然后在这个 PTE 中写入 物理页 的地址
    for (size_t i = 0; i < npages; ++i, ++vpn.value, ++ppn.value) {
        PageTableEntry *pte = find_pte_create(pt, vpn);
        assert(!pte_is_valid(pte));
        *pte = pte_new(ppn, PTE_V | flags);
    }
}


/* 可失败的单页映射；失败时回滚本次创建的页表层级。 */
int page_table_try_map(PageTable* pt, VirtPageNum vpn, PhysPageNum ppn, uint8_t flags)
{
    if (!pt->root_ppn.value || !ppn.value || !valid_map_range(vpn, ppn, 1))
        return -1;

    // 获取虚拟地址的三级索引
    size_t idx[3];
    indexes(vpn, idx);

    // 记录回滚记录
    PhysPageNum table_ppn = pt->root_ppn;
    PageTableEntry *created[2] = {0, 0};

    for (int level = 0; level < 2; level++) {
        // 找到当前页表项
        PageTableEntry *pte = &get_pte_array(table_ppn)[idx[level]];

        if (!pte_is_valid(pte)) {
            PhysPageNum child = kalloc();
            if (!child.value)
                goto rollback;
            *pte = pte_new(child, PTE_V);
            created[level] = pte;
        }
        table_ppn = pte_ppn(pte);
    }

    PageTableEntry *leaf = &get_pte_array(table_ppn)[idx[2]];
    if (pte_is_valid(leaf))
        goto rollback;
    *leaf = pte_new(ppn, PTE_V | flags);
    return 0;

rollback:
    // 从下往上撤销本次新建的页表，保留原有映射。
    for (int j = 1; j >= 0; --j) {
        if (!created[j])
            continue;
        PhysPageNum child = pte_ppn(created[j]);
        created[j]->bits = 0;
        kfree(child);
    }
    return -1;
}


// 解除单虚拟页映射
int page_table_unmap(PageTable* pt, VirtPageNum vpn, PhysPageNum* old_ppn)
{
    if (!pt->root_ppn.value || vpn.value >= MAXVA / PAGE_SIZE)
        return -1;

    // 找到虚拟页地址最后的 PTE，把有效位置 0
    PageTableEntry *pte = find_pte(pt, vpn);
    if (!pte)
        return -1;

    PhysPageNum ppn = pte_ppn(pte);
    pte->bits = 0;

    // 当前核切换页表时会刷新 TLB。若正在使用此页表，必须在物理页复用前刷新。
    if (r_satp() == MAKE_SATP(pt->root_ppn.value))
        sfence_vma();

    // 返回这次解除对应的物理页号
    if (old_ppn)
        *old_ppn = ppn;

    return 0;
}

// 解除单虚拟页映射并释放
int page_table_unmap_free(PageTable* pt, VirtPageNum vpn)
{
    PhysPageNum ppn;
    if (page_table_unmap(pt, vpn, &ppn) < 0)
        return -1;

    kfree(ppn);
    return 0;
}

/* 将父进程 [0, end) 中已映射的页复制到子进程。 */
int uvm_copy(PageTable* old, PageTable* new, VirtAddr end)
{
    // 从 0 按 页 遍历到 end
    for (VirtAddr va = {0}; va.value < end.value; va.value += PAGE_SIZE) {

        // 找到父进程当前页对应的 PTE
        VirtPageNum vpn = floor_virt(va);
        PageTableEntry *pte = find_pte(old, vpn);
        if (!pte)
            continue;

        // 给子进程分配新的物理页
        PhysPageNum page = kalloc();
        if (!page.value)
            return -1;

        // 拷贝页数据
        PhysAddr src = phys_addr_from_phys_page_num(pte_ppn(pte));
        PhysAddr dst = phys_addr_from_phys_page_num(page);
        memcpy((void *)dst.value, (const void *)src.value, PAGE_SIZE);

        uint8_t flags = PTE_FLAGS(pte->bits) & ~PTE_V;
        if (page_table_try_map(new, vpn, page, flags) < 0) {
            kfree(page);
            return -1;
        }
    }
    return 0;
}


/* 递归释放整棵页表, 遇到仍映射的叶子页说明用户内存未先 unmap, 视为错误 */
void page_table_free(PageTable* pt)
{
    for (int i = 0; i < 512; i++)
    {
        PageTableEntry* pte =  &get_pte_array(pt->root_ppn)[i];
        if((pte->bits & PTE_V) && (pte->bits & (PTE_R|PTE_W|PTE_X)) == 0)
        {
            PageTable child = {.root_ppn = pte_ppn(pte)};
            page_table_free(&child);
            pte->bits = 0;
        }
        else if(pte->bits & PTE_V)
        {
            panic("page_table_free: leaf");
        }
    }
    kfree(pt->root_ppn);
}

// 内核页表的创建与启用

extern char etext[], erodata[];
extern char trampoline[];

PageTable kvm_create(void)
{
    // 分配一页物理页用作内核根页表
    PageTable pt;
    PhysPageNum root_ppn =  kalloc();
    pt.root_ppn          = root_ppn;

    // os.ld 将 etext 和 erodata 对齐到 4 KiB，内核各段采用恒等映射。
    PhysPageNum kernel_start = floor_phys((PhysAddr){KERNBASE});
    PhysPageNum text_end     = floor_phys((PhysAddr){(u64)etext});
    PhysPageNum rodata_end   = floor_phys((PhysAddr){(u64)erodata});
    PhysPageNum kernel_end   = floor_phys((PhysAddr){PHYSTOP});

    // 恒等映射: .text、.rodata和.data、以及 物理页管理区
    page_table_map(&pt, (VirtPageNum){kernel_start.value}, kernel_start,
                  text_end.value - kernel_start.value, PTE_R | PTE_X);
    page_table_map(&pt, (VirtPageNum){text_end.value}, text_end,
                  rodata_end.value - text_end.value, PTE_R);
    page_table_map(&pt, (VirtPageNum){rodata_end.value}, rodata_end,
                  kernel_end.value - rodata_end.value, PTE_R | PTE_W);

    // Mapping and probing share the immutable platform resource snapshot.
    for (unsigned i = 0; i < platform_device_count(); ++i) {
        PlatformDevice *p = platform_device_at(i);
        for (unsigned j = 0; j < p->resource_count; ++j) {
            const DeviceResource *r = &p->resources[j];
            if (r->type != RESOURCE_MMIO)
                continue;

            PhysPageNum first = floor_phys((PhysAddr){r->mmio.base});
            PhysPageNum end   = ceil_phys((PhysAddr){r->mmio.base + r->mmio.size});
            
            for (PhysPageNum ppn = first; ppn.value < end.value; ++ppn.value) {
                VirtPageNum vpn  = {ppn.value};
                if (!find_pte(&pt, vpn))
                    page_table_map(&pt, vpn, ppn, 1, PTE_R | PTE_W);
            }
        }
    }
    platform_mark_mapped();
    
    // 映射跳板页
    page_table_map(&pt, floor_virt((VirtAddr){TRAMPOLINE}),
                  floor_phys((PhysAddr){(u64)trampoline}), 1, PTE_R | PTE_X);

    return pt;
}

PageTable kernel_pagetable;
u64 kernel_satp;


void kvm_init(void)
{
  kernel_pagetable = kvm_create();
  kernel_satp = MAKE_SATP(kernel_pagetable.root_ppn.value);
}


void kvm_init_hart(void)
{
  // wait for any previous writes to the page table memory to finish.
  sfence_vma();
  w_satp(kernel_satp);
  // flush stale entries from the TLB.
  sfence_vma();

}

