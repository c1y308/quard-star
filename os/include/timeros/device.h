#ifndef TIMEROS_DEVICE_H
#define TIMEROS_DEVICE_H

#include <timeros/types.h>

/* Kernel-only errors. User ABIs keep their existing -1 convention. */
enum {  DEV_EINVAL = -1,
        DEV_EEXIST = -2, 
        DEV_ENODEV = -3,
        DEV_ENOTREADY  = -4,
        DEV_ENOTSUP    = -5,
        DEV_ECANCELLED = -6,
        DEV_EIO        = -7,
        DEV_ENOSPC     = -8
    };

enum device_type { DEVICE_CHAR,
                   DEVICE_BLOCK
                 };

enum device_state { DEVICE_REGISTERED,
                    DEVICE_INITIALIZING,
                    DEVICE_READY,
                    DEVICE_FAILED
                  };

typedef struct device Device;
typedef struct driver Driver;
typedef struct board_resource {
    const char *name;
    enum device_type type;
    reg_t base;
    size_t size;
    unsigned irq, instance;
    int block_number; /* -1 for character devices. */
    bool required;
} BoardResource;

struct driver {
    enum device_type type;
    int (*init)(Device *dev); /* Leaves device/PLIC IRQs disabled. */
    void (*start)(Device *dev); /* Infallible, after handler registration. */
    void (*irq)(unsigned irq, void *context);
    long (*read)(Device *dev, void *buf, size_t len);
    long (*write)(Device *dev, const void *buf, size_t len);
    int (*read_sector)(Device *dev, u64 sector, void *buf);
    int (*write_sector)(Device *dev, u64 sector, const void *buf);
};

struct device {
    const BoardResource *resource;
    const Driver *driver;
    void *private;
    enum device_state state;
    int init_error;
    u64 sectors; /* 512-byte sectors, for block devices. */
    u32 clock, baud;
    bool preserve_config; /* console retains firmware UART setup */
};

#define DEVICE_SECTOR_SIZE 512U

/* 启动设备探测，再注册和初始化各个设备。 */
void device_init(void);

/* Startup only, SIE=0; resource/driver/instance storage must be static.
 * Failed registration leaves the registry and input object's state unchanged.
 * Successful registration retains pointers; no unregister or reinitialization. */
int device_register(Device *dev);
int device_initialize(Device *dev);
int device_find(const char *name, Device **out);
int block_device_find(int devno, Device **out);
/* UART operations: running thread only, preserve SIE. Read returns at most
 * one byte and is cancellable; write polls, transfers raw bytes, never yields.
 * A nonzero read may sleep only with no resources held. */
long char_device_read(Device *dev, void *buf, size_t len);
long char_device_write(Device *dev, const void *buf, size_t len);
/* Exactly one 512-byte sector; buffer must survive until return. Boot or
 * running-thread context only. In-flight disk requests cannot be cancelled.
 * Returns 0 or a negative error after releasing all request resources. */
int block_device_read(Device *dev, u64 sector, void *buf);
int block_device_write(Device *dev, u64 sector, const void *buf);
#endif
