#include <timeros/os.h>
#ifdef TIMEROS_SCHED_SELFTEST
#include <selftest.h>
#endif

BoardPlic board_plic;
BoardResource board_resources[BOARD_DEVICE_LIMIT];
Device board_devices[BOARD_DEVICE_LIMIT];
unsigned board_device_count;
static Device *console;

static int prepare_devices(void);
static int plic_probe(PlatformDevice *p, const DtMatch *match);

static const DtMatch plic_matches[] = {
    {"riscv,plic0", 0},
    {0, 0}
};
static const PlatformDriver plic_driver = {"plic", plic_matches, PLATFORM_PLIC, plic_probe};


/* 启动准备：解析设备树，注册驱动并绑定设备资源。 */
int board_prepare(reg_t hart, reg_t dtb)
{
    /* Only dereference a bounded, aligned address in accessible DRAM. */
    /* 加载设备树 */
    if ((dtb & 7) || dtb < 0x80000000UL || dtb > PHYSTOP - DT_BLOB_LIMIT)
        return DEV_EINVAL;
    printk("DT entry hart=%d dtb=%p\n", (int)hart, (void *)dtb);
    int err = dt_load((const void *)dtb, DT_BLOB_LIMIT);
    if (err)
        return err;
    const char *compatible;
    bool supported = false;

    // 检查根节点 的 compatible 属性是否包含 "riscv-quard-star"
    for (unsigned i = 0; !dt_string_at(dt_tree()->root, "compatible", i, &compatible); ++i)
        supported |= !strcmp(compatible, "riscv-quard-star");
    if (!supported)
        return DEV_ENOTSUP;

    // 通过函数指针收集驱动
    err = initcall_run_drivers();

    // 将设备树节点与驱动、资源关联起来
    if (!err)
        err = platform_prepare(hart);
    if (err) {
        const DtNode *node = platform_error_node();
        printk("DT resource error=%d node=%s\n", err, node ? node->name : "<none>");
        return err;
    }

    const PlatformPlic *p = platform_plic();
    board_plic = (BoardPlic){p->base, p->size, p->sources, p->context};
    printk("DT boot hart=%d input=%p bytes=%d arena=%d context=%d sources=%d\n",
           (int)hart, (void *)dtb, (int)dt_tree()->blob_bytes, (int)dt_tree()->arena_bytes,
           p->context, p->sources);
    
    // 形成内核设备对象
    return prepare_devices();
}


/* 由 initcall_run_drivers() 调用，注册 PLIC 平台驱动。 */
static int plic_register(void)
{
    return platform_driver_register(&plic_driver);
}

DRIVER_INITCALL(plic_register);

static int prepare_devices(void)
{
    DtNode *serial[2] = {dt_resolve_path("serial0"), dt_resolve_path("serial1")};
    DtNode *disk = dt_resolve_path("disk0");
    const char *path;
    if (dt_read_string(dt_find_path("/chosen"), "stdout-path", &path))
        return DEV_ENODEV;
    DtNode *console_node = dt_resolve_path(path);
    if (!serial[0] || !serial[1] || serial[0] == serial[1] || !disk || !console_node ||
        (console_node != serial[0] && console_node != serial[1]) ||
        !dt_available(console_node) || !dt_available(disk))
        return DEV_EINVAL;
    bool disk_found = false;
    unsigned uart_count = 0;
    for (unsigned i = 0; i < platform_device_count(); ++i) {
        PlatformDevice *p = platform_device_at(i);
        if (!p->driver) {
            printk("DT unmatched node=%s\n", p->node->name);
            continue;
        }
        if (p->driver->kind == PLATFORM_PLIC)
            continue;
        if (board_device_count == BOARD_DEVICE_LIMIT)
            return DEV_ENOSPC;
        bool uart = p->driver->kind == PLATFORM_UART;
        unsigned instance = uart_count;
        const char *name;
        if (uart) {
            if (p->node != serial[0] && p->node != serial[1])
                return DEV_ENOTSUP;
            if (uart_count++ == 2 || p->size < 8)
                return DEV_EINVAL;
            name = p->node == serial[0] ? "uart0" : "uart1";
        } else {
            if (p->node != disk || disk_found || p->size < 0x108)
                return DEV_ENOTSUP;
            disk_found = true;
            name = "virtio0";
            instance = 0;
        }
        unsigned index = board_device_count++;
        BoardResource *r = &board_resources[index];
        *r = (BoardResource){
            name, uart ? DEVICE_CHAR : DEVICE_BLOCK, p->base, p->size, p->irq, instance,
            uart ? -1 : ROOT_BLOCK_DEVICE, p->node == console_node || !uart
        };
        Device *d = &board_devices[index];
        *d = (Device){
            .resource = r,
            .driver = uart ? &uart_driver : &virtio_block_driver
        };
        p->device = d;
        if (p->node == console_node) {
            console = d;
            d->preserve_config = true;
        }
        if (uart) {
            int clock_error = dt_read_u32(p->node, "clock-frequency", &d->clock);
            int baud_error = dt_read_u32(p->node, "current-speed", &d->baud);
            if (clock_error)
                d->clock = 0;
            if (baud_error)
                d->baud = 0;
        }
        printk("DT bind %s node=%s mmio=%p irq=%d\n", name, p->node->name, (void *)r->base, r->irq);
    }
    return console && disk_found ? 0 : DEV_ENODEV;
}

/* 设备探测：页表和 trap 就绪后，先初始化 PLIC，再初始化设备。 */
void board_probe(void)
{
#ifdef TIMEROS_DEVICE_SELFTEST
    selftest_device_setup();
#endif
    int error = initcall_run_probes();
    if (error) {
        printk("required device initialization error=%d\n", error);
        panic("required device initialization failed");
    }
}

PROBE_INITCALL(platform_probe_all);

static int plic_probe(PlatformDevice *p, const DtMatch *match)
{
    (void)p;
    (void)match;
    irq_init();
    return 0;
}

int board_probe_device(PlatformDevice *p)
{
    Device *dev = p->device;
    if (!dev)
        return DEV_ENODEV;
    int error = device_register(dev);
    if (!error)
        error = device_initialize(dev);
    printk("DT probe %s driver=%s error=%d\n", dev->resource->name, p->driver->name, error);
    if (error)
        printk("device %s initialization failed: %d\n", dev->resource->name, error);
    return error;
}

/* 运行期访问：返回设备树指定的控制台设备。 */
Device *board_console(void)
{
    return console;
}
