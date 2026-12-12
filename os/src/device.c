#include <timeros/os.h>
#ifdef TIMEROS_SCHED_SELFTEST
#include <selftest.h>
#endif

/* Reference: NXOS io/driver.c and io/block.c device/ops separation.
 * Independently implemented: static lifetime, no open/refcount/unload/VFS. */
#define DEVICE_LIMIT 16U
static Device *devices[DEVICE_LIMIT];
static unsigned device_count;

static int check_device(Device *dev, enum device_type type);

/* 启动阶段探测设备，并完成注册和初始化。 */
void device_init(void)
{
    assert(!intr_get() && !scheduler_is_started());
    board_probe();
    w_sie(r_sie() | SIE_SEIE);
}

int device_register(Device *dev)
{
    assert(!intr_get() && !scheduler_is_started());
    if (!dev || !dev->resource || !dev->driver) return DEV_EINVAL;
    const BoardResource *r = dev->resource;
    if (!r->name || !r->name[0] || !r->base || !r->size ||
        r->base + r->size < r->base || r->irq == 0 || r->irq >= board_plic.sources ||
        (r->type != DEVICE_CHAR && r->type != DEVICE_BLOCK) ||
        r->type != dev->driver->type || !dev->driver->init || !dev->driver->start ||
        !dev->driver->irq || (r->type == DEVICE_BLOCK && r->block_number < 0)) return DEV_EINVAL;
    for (unsigned i = 0; i < device_count; ++i) {
        const BoardResource *old = devices[i]->resource;
        if (devices[i] == dev || !strcmp(old->name, r->name) ||
            (r->type == DEVICE_BLOCK && old->type == DEVICE_BLOCK &&
             old->block_number == r->block_number)) return DEV_EEXIST;
    }
    if (device_count == DEVICE_LIMIT) return DEV_ENOSPC;
    dev->state = DEVICE_REGISTERED;
    dev->init_error = 0;
    devices[device_count++] = dev;
    return 0;
}

int device_initialize(Device *dev)
{
    assert(!intr_get() && !scheduler_is_started());
    bool found = false;
    for (unsigned i = 0; i < device_count; ++i) found |= devices[i] == dev;
    if (!found) return DEV_ENODEV;
    if (dev->state != DEVICE_REGISTERED) return DEV_EEXIST;
    dev->state = DEVICE_INITIALIZING;
    int error = dev->driver->init(dev);
#ifdef TIMEROS_SCHED_SELFTEST
    /* Failure injection before binding/enabling; no production hook. */
    if (!error && test_device_fail_name && !strcmp(test_device_fail_name, dev->resource->name)) error = DEV_EIO;
#endif
    if (!error) error = irq_register(dev->resource->irq, dev->driver->irq, dev);
    if (error) {
        dev->init_error = error;
        dev->state = DEVICE_FAILED;
        return error;
    }
    dev->state = DEVICE_READY;
    dev->driver->start(dev);
    assert(irq_enable(dev->resource->irq) == 0);
    return 0;
}

/* 运行期按名称或块设备号查询已注册设备。 */
int device_find(const char *name, Device **out)
{
    if (!out) return DEV_EINVAL;
    *out = 0;
    if (!name || !name[0]) return DEV_EINVAL;
    for (unsigned i = 0; i < device_count; ++i)
        if (!strcmp(devices[i]->resource->name, name)) {
            *out = devices[i];
            return 0;
        }
    return DEV_ENODEV;
}

int block_device_find(int devno, Device **out)
{
    if (!out) return DEV_EINVAL;
    *out = 0;
    if (devno < 0) return DEV_EINVAL;
    for (unsigned i = 0; i < device_count; ++i)
        if (devices[i]->resource->type == DEVICE_BLOCK &&
            devices[i]->resource->block_number == devno) {
            *out = devices[i];
            return 0;
        }
    return DEV_ENODEV;
}

/* 运行期 I/O 通过驱动操作访问设备。 */
long char_device_read(Device *dev, void *buf, size_t len)
{
    int error = check_device(dev, DEVICE_CHAR);
    if (error) return error;
    if (len && !buf) return DEV_EINVAL;
    if (!dev->driver->read) return DEV_ENOTSUP;
    return dev->driver->read(dev, buf, len);
}

long char_device_write(Device *dev, const void *buf, size_t len)
{
    int error = check_device(dev, DEVICE_CHAR);
    if (error) return error;
    if ((len && !buf) || len > 0x7fffffffffffffffUL) return DEV_EINVAL;
    if (!dev->driver->write) return DEV_ENOTSUP;
    return dev->driver->write(dev, buf, len);
}

int block_device_read(Device *dev, u64 sector, void *buf)
{
    int error = check_device(dev, DEVICE_BLOCK);
    if (error) return error;
    if (!buf || sector >= dev->sectors) return DEV_EINVAL;
    if (!dev->driver->read_sector) return DEV_ENOTSUP;
    return dev->driver->read_sector(dev, sector, buf);
}

int block_device_write(Device *dev, u64 sector, const void *buf)
{
    int error = check_device(dev, DEVICE_BLOCK);
    if (error) return error;
    if (!buf || sector >= dev->sectors) return DEV_EINVAL;
    if (!dev->driver->write_sector) return DEV_ENOTSUP;
    return dev->driver->write_sector(dev, sector, buf);
}

static int check_device(Device *dev, enum device_type type)
{
    if (!dev || !dev->resource || !dev->driver) return DEV_EINVAL;
    if (dev->resource->type != type || dev->driver->type != type) return DEV_EINVAL;
    if (dev->state != DEVICE_READY) return DEV_ENOTREADY;
    return 0;
}
