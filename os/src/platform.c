/* NXOS driver/idTable/probe model, adapted independently to bounded FDT
 * nodes. No driver-name fallback, runtime registration, or deferred probing. */
#include <timeros/platform.h>

int strcmp(const char *, const char *);
void *memset(void *, int, size_t);

static const PlatformDriver *drivers[PLATFORM_DRIVER_LIMIT];
static unsigned driver_count, device_count;
static PlatformDevice devices[PLATFORM_DEVICE_LIMIT];
static PlatformPlic plic;
static const DtNode *error_node;
static bool prepared;

static int enumerate(DtNode *parent);
static int plic_config(PlatformDevice *p, u64 hart);

/* 注册驱动到驱动表 */
int platform_driver_register(const PlatformDriver *driver)
{
    // 检查 name、matches、probe 字段
    if (!driver || !driver->name || !driver->matches || !driver->matches[0].compatible || !driver->probe)
        return DEV_EINVAL;
    //  只允许静态注册驱动
    if (prepared)
        return DEV_EEXIST;

    // 遍历当前驱动匹配表
    for (const DtMatch *m = driver->matches; m->compatible; ++m) {
        // 检查有无重复匹配项
        for (const DtMatch *n = driver->matches; n < m; ++n){
            if (!strcmp(m->compatible, n->compatible))
                return DEV_EEXIST;
        }
        // 遍历驱动表，检查是否存在驱动冲突
        for (unsigned i = 0; i < driver_count; ++i) {
            if (!strcmp(driver->name, drivers[i]->name))
                return DEV_EEXIST;
            for (const DtMatch *n = drivers[i]->matches; n->compatible; ++n){
                if (!strcmp(m->compatible, n->compatible))
                    return DEV_EEXIST;
            }
        }
    }
    if (driver_count == PLATFORM_DRIVER_LIMIT) return DEV_ENOSPC;
    drivers[driver_count++] = driver;
    return 0;
}

// 递归扫描设备树收集 device
int platform_prepare(u64 hart)
{
    if (prepared || !dt_tree()->root) return DEV_EEXIST;
    prepared = true;

    // 调用 enumerate() 扫描
    int err  = enumerate(dt_tree()->root);
    if (err) return err;

    PlatformDevice *controller = 0;
    for (unsigned i = 0; i < device_count; ++i)
        if (devices[i].driver && devices[i].driver->kind == PLATFORM_PLIC) {
            error_node = devices[i].node;
            if (controller) return DEV_EEXIST;
            controller = &devices[i];
        }
    if (!controller) return DEV_ENODEV;
    error_node = controller->node;

    if ((err = plic_config(controller, hart))) return err;

    for (unsigned i = 0; i < device_count; ++i) {
        PlatformDevice *p = &devices[i];
        if (!p->driver || p == controller)
            continue;
        error_node = p->node;
        if (p->interrupt_parent != controller->node || !p->irq || p->irq >= plic.sources)
            return DEV_EINVAL;
    }

    error_node = 0;
    return 0;
}

// 扫描设备树的设备节点（从根节点开始扫描）
static int enumerate(DtNode *parent)
{
    // 传入的是父节点，处理传入父节点的所有子节点（DFS）
    for (DtNode *n = parent->child; n; n = n->sibling) {
        if (!dt_available(n)) continue;

        // 获取当前节点的 "compatible" property 
        const DtProperty *compat = dt_property(n, "compatible");
        if (!compat) continue;

        const char *s;
        bool bus = false;
        int err;
        // 遍历当前 node 的 compatible，检查 node 是否为总线
        for (unsigned i = 0; (err = dt_string_at(n, "compatible", i, &s)) == 0; ++i){
            if (!strcmp(s, "simple-bus"))
                bus = true;
        }

        error_node = n;
        if (err != DEV_ENODEV) return err;
        if (device_count == PLATFORM_DEVICE_LIMIT) return DEV_ENOSPC;

        // 创建设备对象并匹配驱动
        PlatformDevice *p = &devices[device_count++];
        p->node = n;
        p->driver = platform_match(n, &p->match);

        // 匹配驱动成功
        if (p->driver) {
            // 读取设备的 reg 属性
            err = dt_get_reg(n, &p->base, &p->size);
            if (err) return err;
            // 检查地址范围
            if (!p->base || (p->driver->kind != PLATFORM_UART && (p->base & 3)) ||
                p->base + p->size > 0x80000000ULL ||
                p->size > 0x4000000UL) return DEV_EINVAL;
            // 检查 MMIO 区域是否重叠
            u64 start = p->base & ~4095ULL, end = (p->base + p->size + 4095) & ~4095ULL;
            for (unsigned i = 0; i < device_count - 1; ++i) {
                PlatformDevice *old = &devices[i];
                if (old->driver && start < ((old->base + old->size + 4095) & ~4095ULL) && (old->base & ~4095ULL) < end)
                     return DEV_EEXIST;
            }

            // 非 PLIC 设备读取中断资源
            if (p->driver->kind != PLATFORM_PLIC) {
                err = dt_get_irq(n, &p->interrupt_parent, &p->irq);
                if (err) return err;
                for (unsigned i = 0; i < device_count - 1; ++i)
                    if (devices[i].driver && devices[i].driver->kind != PLATFORM_PLIC && devices[i].irq == p->irq)
                        return DEV_EEXIST;
            }
        }

        // 递归(DFS)
        if (bus && (err = enumerate(n))) return err;
    }
    return 0;
}

// 依据设备树中的 node 匹配驱动
const PlatformDriver *platform_match(const DtNode *node, const DtMatch **match)
{
    if (match)
        *match = 0;
    const char *compatible;

    // 遍历 compatiable property 中的每个字符串
    for (unsigned index = 0; !dt_string_at(node, "compatible", index, &compatible); ++index){
        // 遍历驱动表，依据 compatiable 进行匹配
        for (unsigned i = 0; i < driver_count; ++i){
            // 遍历驱动的 compatiable 中的每个字符串
            for (const DtMatch *m = drivers[i]->matches; m->compatible; ++m){
                if (!strcmp(compatible, m->compatible)) {
                    if (match)
                        *match = m;
                    return drivers[i];
                }
            }
        }
    }
    return 0;
}


static int plic_config(PlatformDevice *p, u64 hart)
{
    u32 count, cells;
    if (!dt_read_bool(p->node, "interrupt-controller") ||
        dt_read_u32(p->node, "#interrupt-cells", &cells) || cells != 1 ||
        dt_read_u32(p->node, "riscv,ndev", &count) || !count || count > 126) return DEV_EINVAL;
    const DtProperty *extended = dt_property(p->node, "interrupts-extended");
    if (!extended || !extended->length || extended->length % 8) return DEV_EINVAL;
    bool found = false;
    unsigned context = 0;
    for (unsigned i = 0; i < extended->length / 4; i += 2) {
        u32 phandle, irq, id;
        dt_read_u32_array(p->node, "interrupts-extended", i, &phandle);
        dt_read_u32_array(p->node, "interrupts-extended", i + 1, &irq);
        DtNode *intc = dt_find_phandle(phandle);
        if (!intc || !dt_available(intc) || !dt_read_bool(intc, "interrupt-controller") ||
            dt_read_u32(intc, "#interrupt-cells", &cells) || cells != 1 || !intc->parent ||
            dt_read_u32(intc->parent, "reg", &id)) return DEV_EINVAL;
        if (id == hart && irq == 9) {
            if (found) return DEV_EEXIST;
            context = i / 2;
            found = true;
        }
    }
    if (!found || 0x200000UL + context * 0x1000UL + 8 > p->size ||
        0x2000UL + context * 0x80UL + ((count + 32) / 32) * 4 > p->size) return DEV_EINVAL;
    plic = (PlatformPlic){p->base, p->size, count + 1, context};
    return 0;
}


int platform_probe_all(void)
{
    if (!prepared) return DEV_ENOTREADY;
    for (unsigned phase = 0; phase < 2; ++phase)
        for (unsigned i = 0; i < device_count; ++i) {
            PlatformDevice *p = &devices[i];
            if (!p->driver || p->probed || (p->driver->kind == PLATFORM_PLIC) != (phase == 0)) continue;
            p->probed = true;
            p->error = p->driver->probe(p, p->match);
            if (p->error && (phase == 0 || !p->device || p->device->resource->required)) return p->error;
        }
    return 0;
}


/* 查询准备阶段收集的设备和 PLIC 资源。 */
unsigned platform_device_count(void)
{
    return device_count;
}


PlatformDevice *platform_device_at(unsigned i)
{
    return i < device_count ? &devices[i] : 0;
}


const PlatformPlic *platform_plic(void)
{
    return &plic;
}


const DtNode *platform_error_node(void)
{
    return error_node;
}
