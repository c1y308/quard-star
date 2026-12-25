/* NXOS driver/idTable/probe model, with owned FDT resources and explicit
 * rebind. Registries grow from the page allocator; DT remains immutable. */
#include <timeros/platform.h>

int strcmp(const char *, const char *);
void *memcpy(void *, const void *, size_t);
void *memset(void *, int, size_t);
void *kzalloc(size_t);
void kzfree(void *);

/* Host tests supply the same exclusion interface, without RISC-V instructions. */
reg_t irq_save(void);
void irq_restore(reg_t);

typedef struct registration {
    const PlatformDriver *driver;
    struct registration *next;
} Registration;

static Registration   *drivers;
static PlatformDevice *devices;
static unsigned device_count;
static PlatformPlic plic;
static const DtNode *error_node;
static bool prepared, preparing;

static int enumerate(DtNode *);
static int plic_config(PlatformDevice *, u64);

/* 注册驱动：允许运行期注册，但不自动访问新硬件。 */
int platform_driver_register(const PlatformDriver *driver)
{
    // 检查 name、matches、probe 字段
    if (!driver || !driver->name || !*driver->name || !driver->matches ||
        !driver->matches[0].compatible || !driver->probe) {
        return DEV_EINVAL;
    }

    Registration *entry = kzalloc(sizeof(*entry));
    if (!entry) {
        return DEV_ENOMEM;
    }

    reg_t sie = irq_save();

    // 遍历当前驱动匹配表，检查有无重复匹配项和驱动冲突
    for (const DtMatch *m = driver->matches; m->compatible; ++m) {
        for (const DtMatch *n = driver->matches; n < m; ++n) {
            if (!strcmp(m->compatible, n->compatible)) {
                irq_restore(sie);
                kzfree(entry);
                return DEV_EEXIST;
            }
        }
        for (Registration *r = drivers; r; r = r->next) {
            if (!strcmp(driver->name, r->driver->name)) {
                irq_restore(sie);
                kzfree(entry);
                return DEV_EEXIST;
            }
            for (const DtMatch *n = r->driver->matches; n->compatible; ++n) {
                if (!strcmp(m->compatible, n->compatible)) {
                    irq_restore(sie);
                    kzfree(entry);
                    return DEV_EEXIST;
                }
            }
        }
    }

    if (driver->owner && (!driver->owner->registered || driver->owner->changing)) {
        irq_restore(sie);
        kzfree(entry);
        return DEV_ENOTREADY;
    }
    if (driver->owner) {
        ++driver->owner->references;
        ++driver->owner->platform_references;
    }

    entry->driver = driver;
    entry->next   = drivers;
    drivers       = entry;
    irq_restore(sie);
    return 0;
}

int platform_driver_unregister(const PlatformDriver *driver)
{
    if (!driver) {
        return DEV_EINVAL;
    }

    reg_t sie = irq_save();
    for (PlatformDevice *p = devices; p; p = p->next) {
        if (p->driver == driver &&
            (p->device || p->binding || (prepared && driver->kind == PLATFORM_PLIC))) {
            irq_restore(sie);
            return DEV_EBUSY;
        }
    }

    Registration **link = &drivers;
    while (*link && (*link)->driver != driver) {
        link = &(*link)->next;
    }
    if (!*link) {
        irq_restore(sie);
        return DEV_ENODEV;
    }

    Registration *r = *link;
    *link = r->next;
    if (driver->owner) {
        --driver->owner->references;
        --driver->owner->platform_references;
    }

    for (PlatformDevice *p = devices; p; p = p->next) {
        if (p->driver == driver) {
            p->driver = 0;
            p->match = 0;
            p->probed = false;
        }
    }

    irq_restore(sie);
    kzfree(r);
    return 0;
}

// 按设备树中 compatible 节点的字符串内容查找驱动，并通过 match 返回匹配项。
const PlatformDriver *platform_match(const DtNode *node, const DtMatch **match)
{
    if (match) {
        *match = 0;
    }

    const char *compatible;
    for (unsigned index = 0; !dt_string_at(node, "compatible", index, &compatible); ++index) {
        for (Registration *r = drivers; r; r = r->next) {
            for (const DtMatch *m = r->driver->matches; m->compatible; ++m) {
                if (!strcmp(compatible, m->compatible)) {
                    if (match) {
                        *match = m;
                    }
                    return r->driver;
                }
            }
        }
    }
    return 0;
}


const DeviceResource *platform_resource(const PlatformDevice *p, enum resource_type type,
                                        unsigned index)
{
    if (p) {
        for (unsigned i = 0; i < p->resource_count; ++i) {
            if (p->resources[i].type == type && !index--) {
                return &p->resources[i];
            }
        }
    }
    return 0;
}

static int names(PlatformDevice *p, enum resource_type type, const char *key, unsigned count)
{
    const DtProperty *prop = dt_property(p->node, key);
    if (!prop) {
        return 0;
    }
    const char *name;
    for (unsigned i = 0; i < count; ++i) {
        if (dt_string_at(p->node, key, i, &name) || !*name) {
            return DEV_EINVAL;
        }
        DeviceResource *r = (DeviceResource *)platform_resource(p, type, i);
        r->name = name;
        for (unsigned j = 0; j < i; ++j) {
            if (!strcmp(platform_resource(p, type, j)->name, name)) {
                return DEV_EEXIST;
            }
        }
    }
    return dt_string_at(p->node, key, count, &name) == DEV_ENODEV ? 0 : DEV_EINVAL;
}

static int resources(PlatformDevice *p)
{
    const DtProperty *reg = dt_property(p->node, "reg");
    unsigned mmio = 0, irqs = 0;
    u64 base, size;
    int error;

    if (reg) {
        while (!(error = dt_get_reg_at(p->node, mmio, &base, &size))) {
            ++mmio;
        }
        if (error != DEV_ENODEV) {
            return error;
        }
    }

    const DtProperty *ints = dt_property(p->node, "interrupts");
    const DtProperty *ext  = dt_property(p->node, "interrupts-extended");
    DtNode *parent = 0;
    if (p->driver->kind != PLATFORM_PLIC) {
        if (ints && ext) {
            return DEV_EINVAL;
        }
        if (ext) {
            if (!ext->length || ext->length % 8) {
                return DEV_EINVAL;
            }
            irqs = ext->length / 8;
        }
        if (ints) {
            if (!ints->length || ints->length % 4) {
                return DEV_EINVAL;
            }

            const DtNode *n = p->node;
            u32 id;
            while (n && !dt_property(n, "interrupt-parent")) {
                n = n->parent;
            }
            if (!n || dt_read_u32(n, "interrupt-parent", &id) ||
                !(parent = dt_find_phandle(id))) {
                return DEV_EINVAL;
            }
            irqs = ints->length / 4;
        }
    }

    p->resource_count = mmio + irqs;
    if (p->resource_count &&
        !(p->resources = kzalloc(p->resource_count * sizeof(*p->resources)))) {
        return DEV_ENOMEM;
    }

    for (unsigned i = 0; i < mmio; ++i) {
        dt_get_reg_at(p->node, i, &base, &size);
        if (!base || base + size > 0x80000000ULL || size > 0x4000000ULL) {
            return DEV_EINVAL;
        }
        p->resources[i] = (DeviceResource){.type = RESOURCE_MMIO, .mmio = {base, size}};
    }

    for (unsigned i = 0; i < irqs; ++i) {
        u32 irq, cells;
        if (ext) {
            u32 id;
            dt_read_u32_array(p->node, "interrupts-extended", 2 * i, &id);
            parent = dt_find_phandle(id);
            dt_read_u32_array(p->node, "interrupts-extended", 2 * i + 1, &irq);
        } else {
            dt_read_u32_array(p->node, "interrupts", i, &irq);
        }

        if (!parent || !dt_available(parent) || !dt_read_bool(parent, "interrupt-controller") ||
            dt_read_u32(parent, "#interrupt-cells", &cells) || cells != 1 || !irq) {
            return DEV_EINVAL;
        }
        p->resources[mmio + i] = (DeviceResource){.type = RESOURCE_IRQ, .irq = {parent, irq}};
    }

    if ((error = names(p, RESOURCE_MMIO, "reg-names", mmio)) ||
        (error = names(p, RESOURCE_IRQ, "interrupt-names", irqs))) {
        return error;
    }

    const DeviceResource *r = platform_resource(p, RESOURCE_MMIO, 0);
    if (r) {
        p->base = r->mmio.base;
        p->size = r->mmio.size;
    }

    r = platform_resource(p, RESOURCE_IRQ, 0);
    if (r) {
        p->irq = r->irq.number;
        p->interrupt_parent = r->irq.controller;
    }

    return p->driver->validate ? p->driver->validate(p) : 0;
}

// 扫描设备树的设备节点（从根节点开始扫描）
static int enumerate(DtNode *parent)
{
    // 传入的是父节点，处理传入父节点的所有子节点（DFS）
    for (DtNode *n = parent->child; n; n = n->sibling) {
        if (!dt_available(n) || !dt_property(n, "compatible")) {
            continue;
        }

        const char *s;
        bool bus = false;
        int err;
        // 遍历当前 node 的 compatible，检查 node 是否为总线
        for (unsigned i = 0; (err = dt_string_at(n, "compatible", i, &s)) == 0; ++i) {
            if (!strcmp(s, "simple-bus")) {
                bus = true;
            }
        }
        error_node = n;
        if (err != DEV_ENODEV) {
            return err;
        }

        // 创建设备对象并匹配驱动
        PlatformDevice *p = kzalloc(sizeof(*p));
        if (!p) {
            return DEV_ENOMEM;
        }
        p->node = n;
        p->driver = platform_match(n, &p->match);

        PlatformDevice **tail = &devices;
        while (*tail) {
            tail = &(*tail)->next;
        }
        *tail = p;
        ++device_count;

        if (p->driver && (err = resources(p))) {
            return err;
        }

        // 递归(DFS)
        if (bus && (err = enumerate(n))) {
            return err;
        }
    }
    return 0;
}

static bool overlap(u64 a, u64 as, u64 b, u64 bs)
{
    return a < b + bs && b < a + as;
}

static int validate_all(PlatformDevice *controller)
{
    for (PlatformDevice *p = devices; p; p = p->next) {
        for (unsigned i = 0; i < p->resource_count; ++i) {
            error_node = p->node;
            const DeviceResource *r = &p->resources[i];
            if (r->type == RESOURCE_IRQ &&
                (r->irq.controller != controller->node || r->irq.number >= plic.sources)) {
                return DEV_EINVAL;
            }

            for (PlatformDevice *q = devices; q; q = q->next) {
                for (unsigned j = 0; j < q->resource_count; ++j) {
                    const DeviceResource *s = &q->resources[j];
                    if (r == s || r->type != s->type) {
                        continue;
                    }

                    if (r->type == RESOURCE_IRQ) {
                        if (r->irq.controller == s->irq.controller &&
                            r->irq.number == s->irq.number) {
                            return DEV_EEXIST;
                        }
                    } else if (p == q) {
                        if (overlap(r->mmio.base, r->mmio.size, s->mmio.base, s->mmio.size)) {
                            return DEV_EEXIST;
                        }
                    } else {
                        u64 a = r->mmio.base & ~4095ULL, b = s->mmio.base & ~4095ULL;
                        if (overlap(a, ((r->mmio.base + r->mmio.size + 4095) & ~4095ULL) - a,
                                    b, ((s->mmio.base + s->mmio.size + 4095) & ~4095ULL) - b)) {
                            return DEV_EEXIST;
                        }
                    }
                }
            }
        }
    }
    return 0;
}

// 递归扫描设备树收集 device，并在全部检查成功后才发布 prepared。
int platform_prepare(u64 hart)
{
    if (prepared || preparing || !dt_tree()->root) {
        return DEV_EEXIST;
    }

    preparing = true;
    int err = enumerate(dt_tree()->root);

    PlatformDevice *controller = 0;
    if (!err) {
        for (PlatformDevice *p = devices; p; p = p->next) {
            if (p->driver && p->driver->kind == PLATFORM_PLIC) {
                error_node = p->node;
                if (controller) {
                    err = DEV_EEXIST;
                    break;
                }
                controller = p;
            }
        }
    }
    if (!err && !controller) {
        err = DEV_ENODEV;
    }

    if (!err) {
        error_node = controller->node;
        err = plic_config(controller, hart);
    }
    if (!err) {
        err = validate_all(controller);
    }

    if (err) {
        while (devices) {
            PlatformDevice *next = devices->next;
            kzfree(devices->resources);
            kzfree(devices);
            devices = next;
        }
        device_count = 0;
        memset(&plic, 0, sizeof(plic));
    } else {
        prepared = true;
        error_node = 0;
    }

    preparing = false;
    return err;
}

static int plic_config(PlatformDevice *p, u64 hart)
{
    u32 count, cells;
    if (!dt_read_bool(p->node, "interrupt-controller") ||
        dt_read_u32(p->node, "#interrupt-cells", &cells) || cells != 1 ||
        dt_read_u32(p->node, "riscv,ndev", &count) || !count || count > 126) {
        return DEV_EINVAL;
    }

    const DtProperty *extended = dt_property(p->node, "interrupts-extended");
    if (!extended || !extended->length || extended->length % 8) {
        return DEV_EINVAL;
    }

    bool found = false;
    unsigned context = 0;

    for (unsigned i = 0; i < extended->length / 4; i += 2) {
        u32 phandle, irq, id;
        dt_read_u32_array(p->node, "interrupts-extended", i, &phandle);
        dt_read_u32_array(p->node, "interrupts-extended", i + 1, &irq);
        DtNode *intc = dt_find_phandle(phandle);
        if (!intc || !dt_available(intc) || !dt_read_bool(intc, "interrupt-controller") ||
            dt_read_u32(intc, "#interrupt-cells", &cells) || cells != 1 || !intc->parent ||
            dt_read_u32(intc->parent, "reg", &id)) {
            return DEV_EINVAL;
        }
        if (id == hart && irq == 9) {
            if (found) {
                return DEV_EEXIST;
            }
            context = i / 2;
            found = true;
        }
    }

    if (!found || 0x200000UL + context * 0x1000UL + 8 > p->size ||
        0x2000UL + context * 0x80UL + ((count + 32) / 32) * 4 > p->size) {
        return DEV_EINVAL;
    }
    plic = (PlatformPlic){p->base, p->size, count + 1, context};
    return 0;
}

static int run_probe(PlatformDevice *p)
{
    p->binding = true;
    p->probed = true;
    p->error = p->driver->probe(p, p->match);
    p->binding = false;
    return p->error;
}

int platform_probe_all(void)
{
    if (!prepared) {
        return DEV_ENOTREADY;
    }

    // 分两轮遍历设备，第一轮只处理 PLATFORM_PLIC
    for (unsigned phase = 0; phase < 2; ++phase) {
        for (PlatformDevice *p = devices; p; p = p->next) {
            if (!p->driver || (p->driver->kind == PLATFORM_PLIC) != (phase == 0)) {
                continue;
            }

            // 已探测设备保留原结果；不重新访问硬件，也不吞掉必需设备错误。
            if (!p->probed) {
                run_probe(p);
            }
            if (p->error && (phase == 0 || p->required)) {
                return p->error;
            }
        }
    }
    return 0;
}

int platform_unbind(PlatformDevice *p)
{
    if (!p || !prepared) {
        return DEV_ENOTREADY;
    }
    if (p->binding || (p->driver && p->driver->kind == PLATFORM_PLIC)) {
        return DEV_EBUSY;
    }

    if (p->device) {
        Device *d = p->device;
        int e = d->registered ? device_unregister(d) : 0;
        if (e) {
            return e;
        }
        e = device_destroy(d);
        if (e) {
            return e;
        }
    }

    p->probed = false;
    p->error = 0;
    return 0;
}

int platform_bind(PlatformDevice *p)
{
    if (!p || !prepared || !p->mapped) {
        return DEV_ENOTREADY;
    }
    if (p->probed || p->device) {
        return DEV_EEXIST;
    }

    const DtMatch *match;
    const PlatformDriver *driver = platform_match(p->node, &match);
    if (!driver || driver->kind == PLATFORM_PLIC) {
        return DEV_ENOTSUP;
    }

    p->driver = driver;
    p->match = match;
    int error = driver->validate ? driver->validate(p) : 0;
    if (error) {
        return error;
    }
    return run_probe(p);
}

void platform_mark_mapped(void)
{
    for (PlatformDevice *p = devices; p; p = p->next) {
        p->mapped = p->driver != 0;
    }
}

unsigned platform_device_count(void)
{
    return device_count;
}

PlatformDevice *platform_device_at(unsigned index)
{
    PlatformDevice *p = devices;
    while (p && index--) {
        p = p->next;
    }
    return p;
}

const PlatformPlic *platform_plic(void)
{
    return &plic;
}

const DtNode *platform_error_node(void)
{
    return error_node;
}

/* Generic naming: reserve aliases first, then assign remaining instances in
 * canonical DT path order. Hardware kinds never choose a runtime driver. */
static int path(const DtNode *node, char *out, unsigned cap)
{
    if (!node->parent) {
        if (cap < 2) {
            return DEV_ENOSPC;
        }
        out[0] = 0;
        return 0;
    }

    int e = path(node->parent, out, cap);
    if (e) {
        return e;
    }

    unsigned n = 0;
    while (out[n]) {
        ++n;
    }
    if (n + 1 >= cap) {
        return DEV_ENOSPC;
    }
    out[n++] = '/';

    const char *s = node->name;
    while (*s) {
        if (n + 1 >= cap) {
            return DEV_ENOSPC;
        }
        out[n++] = *s++;
    }
    out[n] = 0;
    return 0;
}


static int alias_number(const PlatformDevice *p, unsigned *number)
{
    const char *prefix = p->driver->alias_prefix;
    if (!prefix) {
        return DEV_ENODEV;
    }

    DtNode *aliases = dt_find_path("/aliases");
    bool found = false;
    unsigned result = 0;
    for (const DtProperty *r = aliases ? aliases->properties : 0; r; r = r->next) {
        const char *a = r->name, *b = prefix;
        while (*b && *a == *b) {
            ++a;
            ++b;
        }
        if (*b || !*a) {
            continue;
        }

        unsigned n = 0;
        bool valid = true;
        for (; *a; ++a) {
            if (*a < '0' || *a > '9' || n > 214748363U) {
                valid = false;
                break;
            }
            n = n * 10 + (*a - '0');
        }

        if (!valid || n > 2147483645U || dt_resolve_path(r->name) != p->node) {
            continue;
        }
        if (found) {
            return DEV_EEXIST;
        }
        found = true;
        result = n;
    }

    if (!found) {
        return DEV_ENODEV;
    }
    *number = result;
    return 0;
}


static bool number_used(const PlatformDevice *p, unsigned number)
{
    for (PlatformDevice *q = devices; q; q = q->next) {
        if (q == p || !q->name[0] || !q->driver || !q->driver->device_prefix) {
            continue;
        }
        if (!strcmp(q->driver->device_prefix, p->driver->device_prefix) &&
            q->instance == number) {
            return true;
        }
    }
    return false;
}


static int set_name(PlatformDevice *p, unsigned number)
{
    if (number_used(p, number)) {
        return DEV_EEXIST;
    }

    const char *prefix = p->driver->device_prefix;
    unsigned len = 0;
    while (*prefix) {
        if (len + 12 >= sizeof(p->name)) {
            return DEV_ENOSPC;
        }
        p->name[len++] = *prefix++;
    }

    char digits[11];
    unsigned n = 0, x = number;
    do {
        digits[n++] = '0' + x % 10;
        x /= 10;
    } while (x);
    while (n) {
        p->name[len++] = digits[--n];
    }
    p->name[len] = 0;
    p->instance = number;
    return 0;
}


int platform_name_devices(void)
{
    if (!prepared) {
        return DEV_ENOTREADY;
    }

    for (PlatformDevice *p = devices; p; p = p->next) {
        if (p->driver && p->driver->device_prefix) {
            unsigned n;
            int e = alias_number(p, &n);
            if (!e) {
                if ((e = set_name(p, n))) {
                    return e;
                }
            } else if (e != DEV_ENODEV) {
                return e;
            }
        }
    }

    for (;;) {
        PlatformDevice *best = 0;
        char best_path[DEVICE_NAME_LIMIT];
        for (PlatformDevice *p = devices; p; p = p->next) {
            if (p->driver && p->driver->device_prefix && !p->name[0]) {
                char current[DEVICE_NAME_LIMIT];
                int e = path(p->node, current, sizeof(current));
                if (e) {
                    return e;
                }
                if (!best || strcmp(current, best_path) < 0) {
                    best = p;
                    memcpy(best_path, current, sizeof(current));
                }
            }
        }

        if (!best) {
            break;
        }

        unsigned n = 0;
        while (number_used(best, n)) {
            ++n;
        }
        int e = set_name(best, n);
        if (e) {
            return e;
        }
    }
    return 0;
}
