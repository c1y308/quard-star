#include <timeros/os.h>

/* NXOS-style driver/device ownership; callbacks run outside registry exclusion.
 * A registered device owns one reference. Finds, opens and I/O own extra refs. */
static struct list_head drivers = {&drivers, &drivers};
static struct list_head devices = {&devices, &devices};


void device_init(void)
{
    assert(!intr_get() && !scheduler_is_started());
    board_probe();
    w_sie(r_sie() | SIE_SEIE);
}


static size_t text_size(const char *s)
{
    size_t n = 0;
    if (!s) {
        return 0;
    }
    while (s[n] && n < DEVICE_NAME_LIMIT) {
        ++n;
    }
    return n && n < DEVICE_NAME_LIMIT ? n + 1 : 0;
}


Driver *driver_create(const char *name, enum device_type type, const DriverOps *ops)
{
    size_t n = text_size(name);
    if (!n || !ops || (type != DEVICE_CHAR)) {
        return 0;
    }
    Driver *d = kzalloc(sizeof(*d) + n);
    if (!d) {
        return 0;
    }
    d->name = (char *)(d + 1);
    memcpy((void *)d->name, name, n);
    d->type = type;
    d->ops = ops;
    d->allocated = true;
    list_init(&d->devices);
    list_init(&d->list);
    return d;
}


int driver_register(Driver *d)
{
    if (!d || !text_size(d->name) || !d->ops || (d->type != DEVICE_CHAR)) {
        return DEV_EINVAL;
    }

    reg_t sie = irq_save();
    if (d->registered || d->changing) {
        irq_restore(sie);
        return DEV_EEXIST;
    }
    for (struct list_head *e = drivers.next; e != &drivers; e = e->next) {
        if (!strcmp(list_entry(e, Driver, list)->name, d->name)) {
            irq_restore(sie);
            return DEV_EEXIST;
        }
    }
    list_init(&d->devices);
    list_init(&d->list);
    list_add_tail(&d->list, &drivers);
    d->registered = true;
    irq_restore(sie);
    return 0;
}


Device *device_create(const char *name, Driver *driver, const DeviceResource *resources,
                      unsigned count)
{
    size_t n = text_size(name), names = 0;
    if (!n || !driver || (count && !resources) || count > DT_BLOB_LIMIT / 4) {
        return 0;
    }

    for (unsigned i = 0; i < count; ++i) {
        if (resources[i].name) {
            size_t len = text_size(resources[i].name);
            if (!len) {
                return 0;
            }
            names += len;
        }
    }

    Device *d = kzalloc(sizeof(*d) + n);
    if (!d) {
        return 0;
    }
    d->allocated = true;
    d->identity.name = (char *)(d + 1);
    memcpy((void *)d->identity.name, name, n);
    d->resource = &d->identity;
    d->identity.type = driver->type;

    if (count) {
        d->resources = kzalloc(count * sizeof(*resources) + names);
        if (!d->resources) {
            kzfree(d);
            return 0;
        }
        memcpy(d->resources, resources, count * sizeof(*resources));
        char *dest = (char *)(d->resources + count);
        for (unsigned i = 0; i < count; ++i) {
            if (resources[i].name) {
                size_t len = text_size(resources[i].name);
                memcpy(dest, resources[i].name, len);
                d->resources[i].name = dest;
                dest += len;
            }
        }
        d->resource_count = count;
        d->resources_owned = true;
    }

    if (device_attach(driver, d)) {
        kzfree(d->resources);
        kzfree(d);
        return 0;
    }

    const DeviceResource *r = device_resource(d, RESOURCE_MMIO, 0);
    if (r) {
        d->identity.base = r->mmio.base;
        d->identity.size = r->mmio.size;
    }

    r = device_resource(d, RESOURCE_IRQ, 0);
    if (r) {
        d->identity.irq = r->irq.number;
    }
    return d;
}


int device_attach(Driver *driver, Device *d)
{
    if (!driver || !d || d->driver || d->registered) {
        return DEV_EINVAL;
    }

    reg_t sie = irq_save();
    if (!driver->registered || driver->changing) {
        irq_restore(sie);
        return DEV_ENOTREADY;
    }
    d->driver = driver;
    d->attached = true;
    ++driver->references;
    list_init(&d->list);
    list_init(&d->driver_list);
    irq_restore(sie);
    return 0;
}


const DeviceResource *device_resource(const Device *d, enum resource_type type, unsigned index)
{
    if (d) {
        for (unsigned i = 0; i < d->resource_count; ++i) {
            if (d->resources[i].type == type && !index--) {
                return &d->resources[i];
            }
        }
    }
    return 0;
}


const DeviceResource *device_resource_named(const Device *d, enum resource_type type,
                                            const char *name)
{
    if (d && name) {
        for (unsigned i = 0; i < d->resource_count; ++i) {
            const DeviceResource *r = &d->resources[i];
            if (r->type == type && r->name && !strcmp(r->name, name)) {
                return r;
            }
        }
    }
    return 0;
}


int device_register(Device *d)
{
    if (!d || !d->resource || !d->driver || (d->resource_count && !d->resources) ||
        !text_size(d->resource->name)) {
        return DEV_EINVAL;
    }

    Driver *driver = d->driver;
    const DriverOps *ops = driver->ops;
    if (!ops || !ops->init || d->resource->type != driver->type) {
        return DEV_EINVAL;
    }
    if (d->resource->base &&
        (!d->resource->size || d->resource->base + d->resource->size < d->resource->base)) {
        return DEV_EINVAL;
    }

    for (unsigned i = 0; i < d->resource_count; ++i) {
        const DeviceResource *r = &d->resources[i];
        if (r->type == RESOURCE_MMIO) {
            if (!r->mmio.base || !r->mmio.size || r->mmio.base + r->mmio.size < r->mmio.base) {
                return DEV_EINVAL;
            }
        } else if (r->type != RESOURCE_IRQ) {
            return DEV_EINVAL;
        }

        for (unsigned j = 0; j < i; ++j) {
            const DeviceResource *old = &d->resources[j];
            if (old->type != r->type) {
                continue;
            }
            if (r->name && old->name && !strcmp(r->name, old->name)) {
                return DEV_EEXIST;
            }
            if (r->type == RESOURCE_IRQ && r->irq.number == old->irq.number) {
                return DEV_EEXIST;
            }
            if (r->type == RESOURCE_MMIO && r->mmio.base < old->mmio.base + old->mmio.size &&
                old->mmio.base < r->mmio.base + r->mmio.size) {
                return DEV_EEXIST;
            }
        }
    }

    /* Legacy test fixtures may supply a static identity; new drivers always
     * pass an owned resource array via device_create. */
    if (!driver->registered) {
        int e = driver_register(driver);
        if (e) {
            return e;
        }
    }

    reg_t sie = irq_save();
    if (driver->changing || d->registered) {
        irq_restore(sie);
        return DEV_EEXIST;
    }
    for (struct list_head *e = devices.next; e != &devices; e = e->next) {
        Device *old = list_entry(e, Device, list);
        if (old == d || !strcmp(old->resource->name, d->resource->name)) {
            irq_restore(sie);
            return DEV_EEXIST;
        }
    }

    if (!d->resource_count && d->resource->base) {
        if (!d->resource->size || d->resource->base + d->resource->size < d->resource->base ||
            !d->resource->irq || d->resource->irq >= board_plic.sources || !ops->irq ||
            !ops->start) {
            irq_restore(sie);
            return DEV_EINVAL;
        }
        d->resources = d->compat_resources;
        d->resource_count = 2;
        d->compat_resources[0] = (DeviceResource){
            .type = RESOURCE_MMIO, .mmio = {d->resource->base, d->resource->size}};
        d->compat_resources[1] =
            (DeviceResource){.type = RESOURCE_IRQ, .irq = {0, d->resource->irq}};
    }

    for (unsigned i = 0; i < d->resource_count; ++i) {
        if (d->resources[i].type == RESOURCE_IRQ &&
            (!ops->irq || !ops->start || !d->resources[i].irq.number ||
             d->resources[i].irq.number >= board_plic.sources)) {
            irq_restore(sie);
            return DEV_EINVAL;
        }
    }

    if (!d->attached) {
        ++driver->references;
        d->attached = true;
    }
    list_init(&d->list);
    list_init(&d->driver_list);
    list_add_tail(&d->list, &devices);
    list_add_tail(&d->driver_list, &driver->devices);
    d->registered = true;
    d->references = 1;
    d->state = DEVICE_REGISTERED;
    d->init_error = 0;
    irq_restore(sie);
    return 0;
}


static void unbind_irqs(Device *d)
{
    for (unsigned i = 0; i < d->irq_bound; ++i) {
        const DeviceResource *r = device_resource(d, RESOURCE_IRQ, i);
        (void)irq_disable(r->irq.number);
        (void)irq_unregister(r->irq.number, d);
    }
    d->irq_bound = 0;
}


int device_initialize(Device *d)
{
    if (!d || !d->registered) {
        return DEV_ENODEV;
    }

    bool found = false;
    for (struct list_head *e = devices.next; e != &devices; e = e->next) {
        found |= list_entry(e, Device, list) == d;
    }
    if (!found) {
        return DEV_ENODEV;
    }

    reg_t sie = irq_save();
    if (d->state != DEVICE_REGISTERED) {
        irq_restore(sie);
        return DEV_EEXIST;
    }
    d->state = DEVICE_INITIALIZING;
    d->changing = true;
    irq_restore(sie);

    const DriverOps *ops = d->driver->ops;
    int error = ops->init(d);

    const DeviceResource *r;
    for (unsigned i = 0; !error && (r = device_resource(d, RESOURCE_IRQ, i)); ++i) {
        error = irq_register(r->irq.number, ops->irq, d);
        if (!error) {
            ++d->irq_bound;
        }
    }

    if (error) {
        unbind_irqs(d);
        int stopped = ops->stop ? ops->stop(d) : 0;
        if (!stopped && ops->release) {
            ops->release(d);
        }
        d->init_error = error;
        d->state = DEVICE_FAILED;
        d->changing = false;
        return error;
    }

    sie = irq_save();
    d->state = DEVICE_READY;
    if (ops->start) {
        ops->start(d);
    }
    for (unsigned i = 0; (r = device_resource(d, RESOURCE_IRQ, i)); ++i) {
        assert(!irq_enable(r->irq.number));
    }
    d->changing = false;
    irq_restore(sie);
    return 0;
}


int device_open(const char *name, u32 flags, Device **out)
{
    if (!out) {
        return DEV_EINVAL;
    }
    *out = 0;

    Device *d;
    int error = device_find(name, &d);
    if (error) {
        return error;
    }

    reg_t sie = irq_save();
    if (d->state != DEVICE_READY || d->changing) {
        irq_restore(sie);
        device_put(d);
        return DEV_ENOTREADY;
    }
    d->changing = true;
    bool first = !d->opens;
    irq_restore(sie);

    if (first && d->driver->ops->open) {
        error = d->driver->ops->open(d, flags);
    }

    sie = irq_save();
    if (!error) {
        ++d->opens;
    }
    d->changing = false;
    irq_restore(sie);

    if (error) {
        device_put(d);
    } else {
        *out = d;
    }
    return error;
}


int device_find(const char *name, Device **out)
{
    if (!out) {
        return DEV_EINVAL;
    }
    *out = 0;
    if (!name || !*name) {
        return DEV_EINVAL;
    }

    reg_t sie = irq_save();
    for (struct list_head *e = devices.next; e != &devices; e = e->next) {
        Device *d = list_entry(e, Device, list);
        if (!strcmp(name, d->resource->name)) {
            int error = device_get(d);
            if (!error) {
                *out = d;
            }
            irq_restore(sie);
            return error;
        }
    }
    irq_restore(sie);
    return DEV_ENODEV;
}


int device_get(Device *d)
{
    if (!d) {
        return DEV_EINVAL;
    }

    reg_t sie = irq_save();
    if (!d->registered || d->state == DEVICE_REMOVING || d->changing || d->driver->changing) {
        irq_restore(sie);
        return DEV_ENOTREADY;
    }
    ++d->references;
    irq_restore(sie);
    return 0;
}


int device_put(Device *d)
{
    if (!d) {
        return DEV_EINVAL;
    }

    reg_t sie = irq_save();
    if (!d->registered || d->references <= 1 + d->opens + d->active_io) {
        irq_restore(sie);
        return DEV_EINVAL;
    }
    --d->references;
    irq_restore(sie);
    return 0;
}


static int io_begin(Device *d, int type)
{
    assert(!in_hard_interrupt());
    if (!d) {
        return DEV_EINVAL;
    }

    reg_t sie = irq_save();
    int error = 0;
    if (!d->registered || d->state != DEVICE_READY || d->changing) {
        error = DEV_ENOTREADY;
    } else if (type >= 0 && d->driver->type != (enum device_type)type) {
        error = DEV_EINVAL;
    } else {
        ++d->active_io;
        ++d->references;
    }
    irq_restore(sie);
    return error;
}


static void io_end(Device *d)
{
    reg_t sie = irq_save();
    assert(d->active_io);
    --d->active_io;
    --d->references;
    irq_restore(sie);
}


long char_device_read(Device *d, void *buf, size_t len)
{
    return char_device_read_flags(d, buf, len, 0);
}


long char_device_read_flags(Device *d, void *buf, size_t len, unsigned flags)
{
    int e = io_begin(d, DEVICE_CHAR);
    if (e) {
        return e;
    }

    long r =
        len && !buf
            ? DEV_EINVAL
            : !d->driver->ops->read ? DEV_ENOTSUP
            : d->driver->ops->read(d, buf, len, flags);
    io_end(d);
    return r;
}


long char_device_write(Device *d, const void *buf, size_t len)
{
    return char_device_write_flags(d, buf, len, 0);
}


long char_device_write_flags(Device *d, const void *buf, size_t len, unsigned flags)
{
    int e = io_begin(d, DEVICE_CHAR);
    if (e) {
        return e;
    }

    long r =
        (len && !buf) || len > 0x7fffffffffffffffUL
            ? DEV_EINVAL
            : !d->driver->ops->write ? DEV_ENOTSUP
            : d->driver->ops->write(d, buf, len, flags);
    io_end(d);
    return r;
}


unsigned char_device_poll(Device *d, PollTable *table)
{
    if (io_begin(d, DEVICE_CHAR)) {
        return POLLERR;
    }

    unsigned result = d->driver->ops->poll ? d->driver->ops->poll(d, table) : POLLERR;
    io_end(d);
    return result;
}


int device_control(Device *d, u32 cmd, void *arg)
{
    int e = io_begin(d, -1);
    if (e) {
        return e;
    }

    int r = !d->driver->ops->control ? DEV_ENOTSUP : d->driver->ops->control(d, cmd, arg);
    io_end(d);
    return r;
}


int device_close(Device *d)
{
    if (!d) {
        return DEV_EINVAL;
    }

    reg_t sie = irq_save();
    if (!d->registered || !d->opens) {
        irq_restore(sie);
        return DEV_EINVAL;
    }
    if (d->changing || (d->opens == 1 && d->active_io)) {
        irq_restore(sie);
        return DEV_EBUSY;
    }
    d->changing = true;
    bool last = d->opens == 1;
    irq_restore(sie);

    int error = last && d->driver->ops->close ? d->driver->ops->close(d) : 0;

    sie = irq_save();
    if (!error) {
        --d->opens;
        --d->references;
    }
    d->changing = false;
    irq_restore(sie);
    return error;
}


static bool busy(Device *d)
{
    return d->references != 1 || d->opens || d->active_io || d->changing;
}


int driver_unregister(Driver *driver)
{
    if (!driver || !driver->registered) {
        return DEV_ENODEV;
    }

    reg_t sie = irq_save();
    if (driver->changing || driver->platform_references) {
        irq_restore(sie);
        return DEV_EBUSY;
    }
    for (struct list_head *e = driver->devices.next; e != &driver->devices; e = e->next) {
        if (busy(list_entry(e, Device, driver_list))) {
            irq_restore(sie);
            return DEV_EBUSY;
        }
    }
    driver->changing = true;
    irq_restore(sie);

    while (!list_empty(&driver->devices)) {
        Device *d = list_entry(driver->devices.next, Device, driver_list);
        int error = device_unregister(d);
        if (error) {
            driver->changing = false;
            return error;
        }
        if (d->allocated) {
            error = device_destroy(d);
            if (error) {
                driver->changing = false;
                return error;
            }
        }
    }

    sie = irq_save();
    list_del_init(&driver->list);
    driver->registered = false;
    driver->changing = false;
    irq_restore(sie);
    return 0;
}


int device_unregister(Device *d)
{
    if (!d || !d->registered) {
        return DEV_ENODEV;
    }

    reg_t sie = irq_save();
    if (busy(d)) {
        irq_restore(sie);
        return DEV_EBUSY;
    }
    d->changing = true;
    d->state = DEVICE_REMOVING;
    for (unsigned i = 0; i < d->irq_bound; ++i) {
        irq_disable(device_resource(d, RESOURCE_IRQ, i)->irq.number);
    }
    irq_restore(sie);

    const DriverOps *ops = d->driver->ops;
    int error = ops->stop ? ops->stop(d) : 0;
    if (error) {
        d->state = DEVICE_FAILED;
        d->changing = false;
        return error;
    }

    unbind_irqs(d);
    if (ops->release) {
        ops->release(d);
    } else {
        d->private = 0; /* No release callback: private storage is borrowed. */
    }

    sie = irq_save();
    list_del_init(&d->list);
    list_del_init(&d->driver_list);
    d->registered = false;
    d->references = 0;
    d->state = DEVICE_REMOVED;
    d->changing = false;
    if (d->platform) {
        PlatformDevice *p = d->platform;
        p->device = 0;
        p->probed = false;
        d->platform = 0;
    }
    irq_restore(sie);
    return 0;
}


int device_destroy(Device *d)
{
    if (!d) {
        return DEV_EINVAL;
    }

    reg_t sie = irq_save();
    if (d->registered || d->references || d->active_io || d->changing || d->private) {
        irq_restore(sie);
        return DEV_EBUSY;
    }

    if (d->driver && d->attached) {
        assert(d->driver->references);
        --d->driver->references;
        d->attached = false;
    }
    d->driver = 0;
    bool allocated = d->allocated, owned = d->resources_owned;
    DeviceResource *res = d->resources;
    irq_restore(sie);
    if (owned) {
        kzfree(res);
    }
    if (allocated) {
        kzfree(d);
    }
    return 0;
}


int driver_destroy(Driver *d)
{
    if (!d) {
        return DEV_EINVAL;
    }

    reg_t sie = irq_save();
    if (d->registered || d->references || d->changing) {
        irq_restore(sie);
        return DEV_EBUSY;
    }
    bool allocated = d->allocated;
    irq_restore(sie);
    if (allocated) {
        kzfree(d);
    }
    return 0;
}
