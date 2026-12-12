#ifndef TIMEROS_PLATFORM_H
#define TIMEROS_PLATFORM_H

#include <dts/dt.h>

#define PLATFORM_DEVICE_LIMIT 16U
#define PLATFORM_DRIVER_LIMIT 8U

typedef struct {
    const char *compatible;
    const void *data;
} DtMatch;

enum platform_kind { PLATFORM_PLIC, PLATFORM_UART, PLATFORM_BLOCK };
typedef struct platform_device PlatformDevice;
typedef struct platform_driver {
    const char *name;
    const DtMatch *matches;
    enum platform_kind kind;
    int (*probe)(PlatformDevice *, const DtMatch *);
} PlatformDriver;
struct platform_device {
    DtNode *node, *interrupt_parent;
    const PlatformDriver *driver;
    const DtMatch *match;
    u64 base, size;
    unsigned irq;
    int error;
    bool probed;
    Device *device;
};
typedef struct {
    u64 base, size;
    unsigned sources, context;
} PlatformPlic;

/* 先注册驱动，再解析平台资源并按 PLIC、其他设备的顺序探测。 */
int platform_driver_register(const PlatformDriver *);
int platform_prepare(u64 hart);
const PlatformDriver *platform_match(const DtNode *, const DtMatch **);
int platform_probe_all(void);

/* 查询平台设备及资源。 */
unsigned platform_device_count(void);
PlatformDevice *platform_device_at(unsigned);
const PlatformPlic *platform_plic(void);
const DtNode *platform_error_node(void);

/* Kernel boot only. KEEP sections collect function pointers, not constructors. */
typedef int (*InitCall)(void);
#define DRIVER_INITCALL(fn) static InitCall const init_driver_##fn \
    __attribute__((used, section(".initcall.driver"), aligned(8))) = fn
#define PROBE_INITCALL(fn) static InitCall const init_probe_##fn \
    __attribute__((used, section(".initcall.probe"), aligned(8))) = fn
int initcall_run_drivers(void);
int initcall_run_probes(void);

#endif
