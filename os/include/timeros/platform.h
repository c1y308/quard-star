#ifndef TIMEROS_PLATFORM_H
#define TIMEROS_PLATFORM_H

#include <dts/dt.h>

typedef struct {
    const char *compatible;
    const void *data;
} DtMatch;

/* Only PLIC affects ordering; all other kinds use generic device handling. */
enum platform_kind {
    PLATFORM_PLIC,
    PLATFORM_UART,
};

typedef struct platform_device PlatformDevice;

// 平台驱动
typedef struct platform_driver {
    const char      *name;      // 驱动名称
    const DtMatch   *matches;   // 匹配机制

    enum platform_kind kind;    // 驱动类型

    int (*probe)(PlatformDevice *, const DtMatch *);    // 驱动初始化回调
    int (*validate)(const PlatformDevice *); /* Pure: no MMIO access. */
    const char *alias_prefix, *device_prefix;
    enum device_type type;
    Driver *owner; /* Registration pins the runtime driver. */
} PlatformDriver;

// 平台设备实例
struct platform_device {
    DtNode *node;               // 对应的设备树节点
    DtNode *interrupt_parent;   // 解释中断信息的上级节点

    const PlatformDriver *driver;   // 绑定到该设备的驱动
    const DtMatch        *match;    // 指向 driver 中指向的 DtMatch

    u64 base, size;     // 设备寄存器等内存资源的起始地址和长度

    unsigned irq;       // 设备中断号
    int      error;     // 
    bool     probed;    // 是否已经尝试 probe
    Device  *device;    // 对应的通用设备对象
    DeviceResource *resources;
    unsigned resource_count;
    struct platform_device *next;
    char name[DEVICE_NAME_LIMIT];
    unsigned instance;
    bool required, mapped, binding;
};

typedef struct {
    u64 base, size;
    unsigned sources, context;
} PlatformPlic;

// 注册驱动到驱动表
int platform_driver_register(const PlatformDriver *);

// 递归扫描设备树收集 device node
int platform_prepare(u64 hart);
// 依据 Node 匹配 驱动的 DtMatch
const PlatformDriver *platform_match(const DtNode *, const DtMatch **);
int platform_probe_all(void);
int platform_unbind(PlatformDevice *);
int platform_bind(PlatformDevice *);
int platform_driver_unregister(const PlatformDriver *);
int platform_name_devices(void);
void platform_mark_mapped(void);
const DeviceResource *platform_resource(const PlatformDevice *, enum resource_type, unsigned);

/* 查询平台设备及资源。 */
unsigned platform_device_count(void);
PlatformDevice *platform_device_at(unsigned);
const PlatformPlic *platform_plic(void);
const DtNode *platform_error_node(void);


// 回调函数
typedef int (*InitCall)(void);

#define DRIVER_INITCALL(fn) static InitCall const init_driver_##fn \
    __attribute__((used, section(".initcall.driver"), aligned(8))) = fn
#define PROBE_INITCALL(fn) static InitCall const init_probe_##fn \
    __attribute__((used, section(".initcall.probe"), aligned(8))) = fn
    
int initcall_run_drivers(void);
int initcall_run_probes(void);

#endif
