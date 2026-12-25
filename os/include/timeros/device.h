#ifndef TIMEROS_DEVICE_H
#define TIMEROS_DEVICE_H
#include <timeros/types.h>
#include <timeros/list.h>

/* Kernel-only errors. User ABIs retain their existing -1 convention. */
enum {  DEV_EINVAL=-1,
        DEV_EEXIST=-2,
        DEV_ENODEV=-3,
        DEV_ENOTREADY=-4,
        DEV_ENOTSUP=-5,
        DEV_ECANCELLED=-6,
        DEV_EIO=-7,
        DEV_ENOSPC=-8,
        DEV_EBUSY=-9,
        DEV_ENOMEM=-10
    };

enum device_type { DEVICE_CHAR };

enum device_state { DEVICE_REGISTERED,
                    DEVICE_INITIALIZING,
                    DEVICE_READY,
                    DEVICE_FAILED,
                    DEVICE_REMOVING,
                    DEVICE_REMOVED
                };

enum resource_type { RESOURCE_MMIO,
                     RESOURCE_IRQ
                };

struct dt_node;
struct poll_table;

typedef struct {
    enum resource_type type;
    const char *name;
    union {
        struct { u64 base, size; } mmio;
        struct { struct dt_node *controller; unsigned number; } irq;
    };
} DeviceResource;


typedef struct device Device;
typedef struct driver Driver;

/* Compatibility identity snapshot. Resource arrays are authoritative for new
 * drivers; base/size/irq mirror the first entries for existing kernel clients. */
typedef struct board_resource {
    const char *name;
    enum device_type type;
    reg_t  base;
    size_t size;
    unsigned irq, instance;
    bool required;
} BoardResource;

// 操作函数（函数指针）
typedef struct driver_ops {
    int  (*init)(Device *);          /* IRQs remain disabled. */
    void (*start)(Device *);         /* Called after all handlers are bound. */
    void (*irq)(unsigned, void *);
    long (*read)(Device *, void *, size_t, unsigned);
    long (*write)(Device *, const void *, size_t, unsigned);
    unsigned (*poll)(Device *, struct poll_table *);
    int  (*open)(Device *, u32);
    int  (*close)(Device *);
    int  (*stop)(Device *);          /* Stop hardware before releasing memory. */
    void (*release)(Device *);       /* Free and clear private; NULL means borrowed. */
    int  (*control)(Device *, u32, void *);
} DriverOps;


struct driver {
    const char *name;
    enum device_type type;
    const DriverOps *ops;
    struct list_head list, devices;
    unsigned references, platform_references;
    bool registered, allocated, changing;
};


struct device {
    const BoardResource *resource;
    Driver *driver;
    void   *private;
    enum device_state state;
    int init_error;
    u32 clock, baud;
    bool preserve_config;
    DeviceResource compat_resources[2];
    DeviceResource *resources;
    unsigned resource_count, irq_bound;
    BoardResource identity;
    struct list_head list, driver_list;
    unsigned references, opens, active_io;
    bool registered, allocated, resources_owned, changing, attached;
    void *platform;
};

#define DEVICE_NAME_LIMIT 256U

enum { DEV_CTRL_UART_CONFIG=0x100, DEV_CTRL_UART_RX_STATS };
typedef struct { u32 clock, baud; bool preserve_config; } DeviceUartConfig;
typedef struct { unsigned buffered; u64 dropped; } DeviceUartRxStats;

Driver *driver_create(const char *name, enum device_type, const DriverOps *);
int driver_register(Driver *);
int driver_unregister(Driver *);
int driver_destroy(Driver *);
Device *device_create(const char *name, Driver *, const DeviceResource *, unsigned);
int device_attach(Driver *, Device *);
int device_register(Device *);
int device_initialize(Device *);
/* unregister retains the object for destroy; busy leaves it unchanged. */
int device_unregister(Device *);
int device_destroy(Device *);
int device_get(Device *);
int device_put(Device *);
/* Successful find/open returns an owned reference. Pair with put/close. */
int device_find(const char *, Device **);
int device_open(const char *, u32 flags, Device **);
int device_close(Device *);
const DeviceResource *device_resource(const Device *, enum resource_type, unsigned);
const DeviceResource *device_resource_named(const Device *, enum resource_type, const char *);
void device_init(void);
long char_device_read_flags(Device *, void *, size_t, unsigned);
long char_device_write_flags(Device *, const void *, size_t, unsigned);
unsigned char_device_poll(Device *, struct poll_table *);
long char_device_read(Device *, void *, size_t);
long char_device_write(Device *, const void *, size_t);
int device_control(Device *, u32, void *);
#endif
