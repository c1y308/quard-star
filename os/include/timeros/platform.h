#ifndef TIMEROS_PLATFORM_H
#define TIMEROS_PLATFORM_H

#include <dts/dt.h>

#define PLATFORM_DEVICE_LIMIT 16U
#define PLATFORM_DRIVER_LIMIT 8U

typedef struct {
    const char *compatible;
    const void *data;
} DtMatch;

enum platform_kind {
    PLATFORM_PLIC,
    PLATFORM_UART,
    PLATFORM_BLOCK
};

typedef struct platform_device PlatformDevice;

// 平台驱动
typedef struct platform_driver {
    const char      *name;      // 驱动名称
    const DtMatch   *matches;   // 匹配机制

    enum platform_kind kind;    // 驱动类型

    int (*probe)(PlatformDevice *, const DtMatch *);    // 驱动初始化回调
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
    bool     probed;    // 是否已经完成匹配
    Device  *device;    // 对应的通用设备对象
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


// 回调函数
typedef int (*InitCall)(void);

#define DRIVER_INITCALL(fn) static InitCall const init_driver_##fn \
    __attribute__((used, section(".initcall.driver"), aligned(8))) = fn
#define PROBE_INITCALL(fn) static InitCall const init_probe_##fn \
    __attribute__((used, section(".initcall.probe"), aligned(8))) = fn
    
int initcall_run_drivers(void);
int initcall_run_probes(void);

#endif
