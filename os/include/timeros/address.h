#ifndef TOS_ADDRESS_H
#define TOS_ADDRESS_H

#include <timeros/types.h>

#define PAGE_SIZE 0x1000      // 4kb  一页的大小
#define PAGE_SIZE_BITS   0xc  // 12   页内偏移地址长度(页号*PAGE_SIZE_BITS+页内偏移=虚拟地址)

#define PA_WIDTH_SV39 56      //物理地址长度
#define VA_WIDTH_SV39 39      //虚拟地址长度
#define PPN_WIDTH_SV39 (PA_WIDTH_SV39 - PAGE_SIZE_BITS)  // 物理页号 44位 [55:12]
#define VPN_WIDTH_SV39 (VA_WIDTH_SV39 - PAGE_SIZE_BITS)  // 虚拟页号 27位 [38:12]

//内核开始地址
#define KERNBASE 0x80200000L
//物理地址结束地址
#define PHYSTOP (KERNBASE + 128*1024*1024)
// Sv39的最大地址空间 512G
#define MAXVA (1L << (9 + 9 + 9 + 12 - 1))

//跳板页开始位置
#define TRAMPOLINE (MAXVA - PAGE_SIZE)

//计算应用内核栈的地址，每个应用的内核栈下都有一个无效的守卫页
#define KSTACK(p) (TRAMPOLINE - ((p)+1)* 2*PAGE_SIZE)

// Sv39 分页机制
#define SATP_SV39 (8ULL << 60)
#define MAKE_SATP(pagetable) (SATP_SV39 | (((u64)pagetable)))
#define MAKE_PAGETABLE(satp) ( satp & (SATP_SV39 - 1) )
// 每个线程的 TrapContext 虚拟地址
#define THREAD_TRAPFRAME(tid) (TRAMPOLINE - ((u64)(tid) + 1) * PAGE_SIZE)


#define PGROUNDUP(sz)  (((sz)+PAGE_SIZE-1) & ~(PAGE_SIZE-1))
#define PGROUNDDOWN(a) (((a)) & ~(PAGE_SIZE-1))

/* 由页表项取出物理地址与标志位 */
#define PTE2PA(pte) (((pte) >> 10) << 12)
#define PTE_FLAGS(pte) ((pte) & 0x3FF)
/* 物理地址 */
typedef struct {
    uint64_t value; 
} PhysAddr;

/* 虚拟地址 */
typedef struct {
    uint64_t value;
} VirtAddr;

/* 物理页号 */
typedef struct  {
    uint64_t value;
} PhysPageNum;

/* 虚拟页号 */
typedef struct {
    uint64_t value;
} VirtPageNum;


/* 定义页表项 */
typedef struct  
{
    uint64_t bits;
}PageTableEntry;

// 定义位掩码常量
#define PTE_V (1 << 0)   //有效位
#define PTE_R (1 << 1)   //可读属性
#define PTE_W (1 << 2)   //可写属性
#define PTE_X (1 << 3)   //可执行属性
#define PTE_U (1 << 4)   //用户访问模式
#define PTE_G (1 << 5)   //全局映射
#define PTE_A (1 << 6)   //访问标志位
#define PTE_D (1 << 7)   //脏位

/* 定义页表 */
typedef struct {
    PhysPageNum root_ppn; //根节点
}PageTable;



void frame_allocator_init(void);
void kvm_init(void);
void kvm_init_hart(void);
PhysPageNum kalloc(void);
void kfree(PhysPageNum ppn);
PhysPageNum kalloc_pages(size_t count);
void kfree_pages(PhysPageNum page, size_t count);
void *kzalloc(size_t bytes);
void kzfree(void *object);
/* 连续映射 npages 页，供内核初始化使用。 */
void page_table_map(PageTable* pt, VirtPageNum vpn, PhysPageNum ppn, size_t npages, uint8_t flags);
/* 尝试映射单页，失败返回 -1 并回滚新建的页表。 */
int page_table_try_map(PageTable* pt, VirtPageNum vpn, PhysPageNum ppn, uint8_t flags);
/* 解除单页映射，保留物理页。成功返回 0，可选输出原页号；未映射返回 -1。 */
int page_table_unmap(PageTable* pt, VirtPageNum vpn, PhysPageNum* old_ppn);
/* 解除单页映射并释放独占物理页。成功返回 0，未映射返回 -1。 */
int page_table_unmap_free(PageTable* pt, VirtPageNum vpn);
void page_table_free(PageTable* pt);

VirtAddr virt_addr_from_size_t(uint64_t v);
PhysAddr phys_addr_from_size_t(uint64_t v);
PhysAddr phys_addr_from_phys_page_num(PhysPageNum ppn);
PhysPageNum floor_phys(PhysAddr addr);
VirtPageNum virt_page_num_from_virt_addr(VirtAddr virt_addr);
VirtPageNum virt_page_num_from_size_t(uint64_t v);
VirtPageNum floor_virt(VirtAddr virt_addr);
/* 根据虚拟页号查找页表项, 不存在时返回 NULL (定义见 address.c) */
PageTableEntry* find_pte(PageTable* pt, VirtPageNum vpn);

/* 用户映射范围为 [0, end)，end 为页对齐的虚拟地址。 */
int uvm_copy(PageTable* old, PageTable* new, VirtAddr end);
#endif
