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

/* 依次注册驱动、准备资源并探测设备。 */
int platform_driver_register(const PlatformDriver *driver)
{
    if (!driver || !driver->name || !*driver->name || !driver->matches ||
        !driver->matches[0].compatible || !driver->probe ||
        driver->kind < PLATFORM_PLIC || driver->kind > PLATFORM_BLOCK)
        return DEV_EINVAL;
    if (prepared) return DEV_EEXIST;
    for (const DtMatch *m = driver->matches; m->compatible; ++m) {
        if (!*m->compatible) return DEV_EINVAL;
        for (const DtMatch *n = driver->matches; n < m; ++n)
            if (!strcmp(m->compatible, n->compatible)) return DEV_EEXIST;
        for (unsigned i = 0; i < driver_count; ++i) {
            if (!strcmp(driver->name, drivers[i]->name)) return DEV_EEXIST;
            for (const DtMatch *n = drivers[i]->matches; n->compatible; ++n)
                if (!strcmp(m->compatible, n->compatible)) return DEV_EEXIST;
        }
    }
    if (driver_count == PLATFORM_DRIVER_LIMIT) return DEV_ENOSPC;
    drivers[driver_count++] = driver;
    return 0;
}

int platform_prepare(u64 hart)
{
    if (prepared || !dt_tree()->root) return DEV_EEXIST;
    prepared = true;
    int err = enumerate(dt_tree()->root);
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
        if (!p->driver || p == controller) continue;
        error_node = p->node;
        if (p->interrupt_parent != controller->node || !p->irq || p->irq >= plic.sources) return DEV_EINVAL;
    }
    error_node = 0;
    return 0;
}

static int enumerate(DtNode *parent)
{
    for (DtNode *n = parent->child; n; n = n->sibling) {
        if (!dt_available(n)) continue;
        const DtProperty *compat = dt_property(n, "compatible");
        if (!compat) continue;
        const char *s;
        bool bus = false;
        int err;
        for (unsigned i = 0; (err = dt_string_at(n, "compatible", i, &s)) == 0; ++i)
            if (!strcmp(s, "simple-bus")) bus = true;
        error_node = n;
        if (err != DEV_ENODEV) return err;
        if (device_count == PLATFORM_DEVICE_LIMIT) return DEV_ENOSPC;
        PlatformDevice *p = &devices[device_count++];
        p->node = n;
        p->driver = platform_match(n, &p->match);
        if (p->driver) {
            err = dt_get_reg(n, &p->base, &p->size);
            if (err) return err;
            /* MMIO must fit the low Sv39 identity region and avoid DRAM. */
            if (!p->base || (p->driver->kind != PLATFORM_UART && (p->base & 3)) ||
                p->base + p->size > 0x80000000ULL ||
                p->size > 0x4000000UL) return DEV_EINVAL;
            u64 start = p->base & ~4095ULL, end = (p->base + p->size + 4095) & ~4095ULL;
            for (unsigned i = 0; i < device_count - 1; ++i) {
                PlatformDevice *old = &devices[i];
                if (old->driver && start < ((old->base + old->size + 4095) & ~4095ULL) &&
                    (old->base & ~4095ULL) < end) return DEV_EEXIST;
            }
            if (p->driver->kind != PLATFORM_PLIC) {
                err = dt_get_irq(n, &p->interrupt_parent, &p->irq);
                if (err) return err;
                for (unsigned i = 0; i < device_count - 1; ++i)
                    if (devices[i].driver && devices[i].driver->kind != PLATFORM_PLIC &&
                        devices[i].irq == p->irq) return DEV_EEXIST;
            }
        }
        if (bus && (err = enumerate(n))) return err;
    }
    return 0;
}

const PlatformDriver *platform_match(const DtNode *node, const DtMatch **match)
{
    if (match) *match = 0;
    const char *compatible;
    for (unsigned index = 0; !dt_string_at(node, "compatible", index, &compatible); ++index)
        for (unsigned i = 0; i < driver_count; ++i)
            for (const DtMatch *m = drivers[i]->matches; m->compatible; ++m)
                if (!strcmp(compatible, m->compatible)) {
                    if (match) *match = m;
                    return drivers[i];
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
