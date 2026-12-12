#include <timeros/os.h>
#ifdef TIMEROS_SCHED_SELFTEST
#include <selftest.h>
#endif

#define VTMO_REG(r) ((volatile uint32_t *)(disk.base + (r)))

static struct disk
{
    // 这两页内存用于存放 (descriptors, avail,used） 这三个队列
    // 没有像xv6使用kalloc来分配两页连续内存
    // 这两页内存被分成了三个部分即：(descriptors, avail,used）

    char pages[2 * PAGE_SIZE];

    // 总共有 NUM 个descriptor，
    struct virtq_desc *desc;


    struct virtq_avail *avail;

    struct virtq_used *used;

    char free[NUM];
    reg_t base;
    bool pending;
    void *data;

    SleepMutex submit_lock;
    WaitQueue complete_wait;
    int active_head; /* -1 until a request is prepared, cleared after reclaim. */
#ifdef TIMEROS_SCHED_SELFTEST
    unsigned submissions, completions;
#endif
    u16 used_idx; 

    struct {
		void *data;
		char status;
	} info[NUM]; 

    struct virtio_blk_req ops[NUM];
}__attribute__((aligned(PAGE_SIZE))) disk;

static int virtio_disk_init(Device *dev)
{

    assert(!intr_get() && !scheduler_is_started());
    memset(&disk, 0, sizeof(disk));
    mutex_init(&disk.submit_lock);
    wait_queue_init(&disk.complete_wait);
    disk.active_head = -1;
    disk.base = dev->resource->base;
    dev->private = &disk;
    if (dev->resource->instance || dev->resource->size < 0x108) return DEV_EINVAL;
    u32 status = 0;

    // 做一些检查操作，判断MMIO相关寄存器没有问题
    if(*VTMO_REG(VIRTIO_MMIO_MAGIC_VALUE) != 0x74726976 || 
       *VTMO_REG(VIRTIO_MMIO_VERSION) != 1 ||
       *VTMO_REG(VIRTIO_MMIO_DEVICE_ID) != 2 ||
       *VTMO_REG(VIRTIO_MMIO_VENDOR_ID) != 0x554d4551){
        return DEV_ENODEV;
    }

    // 第1步 重置设备
    *VTMO_REG(VIRTIO_MMIO_STATUS) = status;

    // 第2步 设置 Satus 寄存器第0位 os识别到设备
    status |= VIRTIO_CONFIG_S_ACKNOWLEDGE;
	*VTMO_REG(VIRTIO_MMIO_STATUS) = status;

    // 第3步 设置 Satus 寄存器第1位 os知道如何驱动设备
	status |= VIRTIO_CONFIG_S_DRIVER;
	*VTMO_REG(VIRTIO_MMIO_STATUS) = status;

    // 第4步 协商 feature
    u64 features = *VTMO_REG(VIRTIO_MMIO_DEVICE_FEATURES);
    features &= ~(1 << VIRTIO_BLK_F_RO);         
	features &= ~(1 << VIRTIO_BLK_F_SCSI);      
	features &= ~(1 << VIRTIO_BLK_F_CONFIG_WCE);
	features &= ~(1 << VIRTIO_BLK_F_MQ);
	features &= ~(1 << VIRTIO_F_ANY_LAYOUT);
	features &= ~(1 << VIRTIO_RING_F_EVENT_IDX);
	features &= ~(1 << VIRTIO_RING_F_INDIRECT_DESC);
    *VTMO_REG(VIRTIO_MMIO_DRIVER_FEATURES) = features;

    // 第5步 协商完成
    status |= VIRTIO_CONFIG_S_FEATURES_OK;
    *VTMO_REG(VIRTIO_MMIO_STATUS) = status;

    *VTMO_REG(VIRTIO_MMIO_GUEST_PAGE_SIZE) = PAGE_SIZE;

    // 第6步 确保FEATURES_OK
    status = *VTMO_REG(VIRTIO_MMIO_STATUS);
    if(!(status & VIRTIO_CONFIG_S_FEATURES_OK))
        return DEV_EIO;
    
    // 第7步 initialize queue 0.
	*VTMO_REG(VIRTIO_MMIO_QUEUE_SEL) = 0;

    // check maximum queue size.
    u32 max = *VTMO_REG(VIRTIO_MMIO_QUEUE_NUM_MAX);
    if (max == 0)
        return DEV_ENODEV;
    if (max < NUM)
        return DEV_ENOTSUP;
    *VTMO_REG(VIRTIO_MMIO_QUEUE_NUM) = NUM;
    *VTMO_REG(VIRTIO_MMIO_QUEUE_ALIGN) = PAGE_SIZE;

    // desc = pages -- num * virtq_desc
	// avail = pages + 0x40 -- 2 * uint16, then num * uint16
	// used = pages + 4096 -- 2 * uint16, then num * vRingUsedElem

	disk.desc = (struct virtq_desc *)disk.pages;
	disk.avail = (struct virtq_avail *)(disk.pages +
					    NUM * sizeof(struct virtq_desc));
	disk.used = (struct virtq_used *)(disk.pages + PAGE_SIZE);
	*VTMO_REG(VIRTIO_MMIO_QUEUE_PFN) = (u32)((u64)disk.pages / PAGE_SIZE);

	// all NUM descriptors start out unused.
	for (int i = 0; i < NUM; i++)
		disk.free[i] = 1;
    

    /* Capacity is stable during boot (no runtime resize support). */
    dev->sectors = (u64)*VTMO_REG(VIRTIO_MMIO_CONFIG) |
                   ((u64)*VTMO_REG(VIRTIO_MMIO_CONFIG + 4) << 32);
    if (!dev->sectors) return DEV_ENODEV;
    *VTMO_REG(VIRTIO_MMIO_INTERRUPT_ACK) = *VTMO_REG(VIRTIO_MMIO_INTERRUPT_STATUS) & 3;
    return 0;
}

static void virtio_disk_start(Device *dev)
{
    (void)dev;
    *VTMO_REG(VIRTIO_MMIO_STATUS) |= VIRTIO_CONFIG_S_DRIVER_OK;
    printk("virtio_disk_init success !!! \n");
}

// 找到一个空闲的descriptor，将其置为被使用状态，返回其索引
static int alloc_desc()
{
	for (int i = 0; i < NUM; i++) {
		if (disk.free[i]) {
			disk.free[i] = 0;
			return i;
		}
	}
	return -1;
}

// 根据descriptor的索引将其置为空闲状态
static void free_desc(int i)
{
	if (i < 0 || i >= NUM)
		panic("free_desc 1");
	if (disk.free[i])
		panic("free_desc 2");
	disk.desc[i].addr = 0;
	disk.desc[i].len = 0;
	disk.desc[i].flags = 0;
	disk.desc[i].next = 0;
	disk.free[i] = 1;
}

// free a chain of descriptors.
static void free_chain(int i)
{
	while (1) {
		int flag = disk.desc[i].flags;
		int nxt = disk.desc[i].next;
		free_desc(i);
		if (flag & VRING_DESC_F_NEXT)
			i = nxt;
		else
			break;
	}
}

// 分配三个空闲的descriptor
// 磁盘传输通常需要使用三个描述符来完成相关操作
static int alloc3_desc(int *idx)
{
	for (int i = 0; i < 3; i++) {
		idx[i] = alloc_desc();
		if (idx[i] < 0) {
			for (int j = 0; j < i; j++)
				free_desc(idx[j]);
			return -1;
		}
	}
	return 0;
}

/* Reference: NXOS virtio.c notification trace and virtio_blk.c request
 * lifetime. Establish completion state before notifying the device, recheck
 * after wakeup, and reclaim only in the caller. A single sleeping submit lock
 * replaces NXOS's per-descriptor semaphores and parallel queue management. */
static int virtio_disk_rw(Device *dev, u64 sector, void *data, bool write)
{
    assert(!in_hard_interrupt());
    TaskControlBlock *self = current_thread();
    assert(self || !scheduler_is_started()); /* NULL in idle is not boot. */
    assert(!self || self->task_state == Running);
    assert(dev->private == &disk && data);
    if (self) mutex_lock(&disk.submit_lock);
    reg_t saved_sie = irq_save();
    assert(disk.active_head == -1 && !disk.pending);

    int idx[3];
    if (alloc3_desc(idx) < 0) panic("virtio disk: no descriptors");
    struct virtio_blk_req *req = &disk.ops[idx[0]];
    req->type = write ? VIRTIO_BLK_T_OUT : VIRTIO_BLK_T_IN;
    req->reserved = 0;
    req->sector = sector;

    disk.desc[idx[0]].addr = (u64)req;
    disk.desc[idx[0]].len = sizeof(*req);
    disk.desc[idx[0]].flags = VRING_DESC_F_NEXT;
    disk.desc[idx[0]].next = idx[1];
    disk.desc[idx[1]].addr = (u64)data;
    disk.desc[idx[1]].len = DEVICE_SECTOR_SIZE;
    disk.desc[idx[1]].flags = VRING_DESC_F_NEXT |
        (write ? 0 : VRING_DESC_F_WRITE);
    disk.desc[idx[1]].next = idx[2];
    disk.info[idx[0]].status = 0xff;
    disk.desc[idx[2]].addr = (u64)&disk.info[idx[0]].status;
    disk.desc[idx[2]].len = 1;
    disk.desc[idx[2]].flags = VRING_DESC_F_WRITE;
    disk.desc[idx[2]].next = 0;

    disk.active_head = idx[0];
    disk.info[idx[0]].data = data;
    disk.data = data;
    disk.pending = true;
    disk.avail->ring[disk.avail->idx % NUM] = idx[0];
    __sync_synchronize();
    disk.avail->idx += 1;
    __sync_synchronize();
    *VTMO_REG(VIRTIO_MMIO_QUEUE_NOTIFY) = 0;
#ifdef TIMEROS_SCHED_SELFTEST
    ++disk.submissions;
    if (test_disk_submit_action) test_disk_submit_action();
#endif

    while (disk.pending) {
        if (self) {
            sleep_on(&disk.complete_wait);
        } else {
            /* No handler can run between this condition check and WFI.
             * Pending individually enabled IRQs wake WFI even with SIE=0.
             * Briefly enable SIE afterwards to dispatch the pending IRQ. */
#ifdef TIMEROS_SCHED_SELFTEST
            if (test_disk_boot_wait_action) test_disk_boot_wait_action();
#endif
            asm volatile("wfi" ::: "memory");
            intr_on();
            asm volatile("nop" ::: "memory");
            intr_off();
        }
    }
    __sync_synchronize();
    int error = disk.info[idx[0]].status ? DEV_EIO : 0;
    disk.info[idx[0]].data = 0;
    disk.data = 0;
    free_chain(idx[0]);
    disk.active_head = -1;
    irq_restore(saved_sie);
    if (self) mutex_unlock(&disk.submit_lock);
    return error;
}

static int virtio_read(Device *dev, u64 sector, void *data) { return virtio_disk_rw(dev, sector, data, false); }
static int virtio_write(Device *dev, u64 sector, const void *data) { return virtio_disk_rw(dev, sector, (void *)data, true); }

static void virtio_disk_intr(unsigned irq, void *context)
{
    Device *dev = context;
    assert(dev->private == &disk && dev->resource->irq == irq && dev->state == DEVICE_READY);
    assert(in_hard_interrupt() && !intr_get());
    *VTMO_REG(VIRTIO_MMIO_INTERRUPT_ACK) =
        *VTMO_REG(VIRTIO_MMIO_INTERRUPT_STATUS) & 0x3;
    __sync_synchronize();
    while (disk.used_idx != disk.used->idx) {
        __sync_synchronize();
        /* Do not convert an untrusted 32-bit ID to a signed array index. */
        u32 id = disk.used->ring[disk.used_idx % NUM].id;
#ifdef TIMEROS_SCHED_SELFTEST
        if (test_disk_invalid_id) id = (u32)-1;
#endif
        if (id >= NUM || disk.active_head != (int)id || !disk.info[id].data ||
            disk.info[id].data != disk.data || !disk.pending)
            panic("virtio_disk_intr status");
#ifdef TIMEROS_SCHED_SELFTEST
        if (test_disk_status_error) {
            disk.info[id].status = 1;
            test_disk_status_error = false;
        }
#endif
        disk.pending = false;
        disk.used_idx += 1;
#ifdef TIMEROS_SCHED_SELFTEST
        ++disk.completions;
#endif
        wake_one(&disk.complete_wait);
    }
}

const Driver virtio_block_driver = {
    .type = DEVICE_BLOCK, .init = virtio_disk_init, .start = virtio_disk_start,
    .irq = virtio_disk_intr, .read_sector = virtio_read, .write_sector = virtio_write,
};

#ifdef TIMEROS_SCHED_SELFTEST
SelftestDiskState selftest_disk_state(void)
{
    assert(!intr_get());
    SelftestDiskState state = {
        .active_head = disk.active_head,
        .pending = disk.pending,
        .data = disk.data,
        .submissions = disk.submissions,
        .completions = disk.completions,
    };
    for (unsigned i = 0; i < NUM; ++i) state.free_desc += disk.free[i] != 0;
    return state;
}
bool selftest_disk_pending(void) { return *(volatile bool *)&disk.pending; }
void selftest_disk_empty_irq(void) { Device *dev; assert(!block_device_find(ROOT_BLOCK_DEVICE, &dev)); virtio_disk_intr(dev->resource->irq, dev); }
WaitQueue *selftest_disk_queue(void) { return &disk.complete_wait; }
SleepMutex *selftest_disk_mutex(void) { return &disk.submit_lock; }
#endif

static int virtio_probe(PlatformDevice *p, const DtMatch *match) { (void)match; return board_probe_device(p); }
static const DtMatch virtio_matches[]={{"virtio,mmio",0},{0,0}};
static const PlatformDriver virtio_platform_driver={"virtio-blk",virtio_matches,PLATFORM_BLOCK,virtio_probe};
static int virtio_register(void) { return platform_driver_register(&virtio_platform_driver); }
DRIVER_INITCALL(virtio_register);
