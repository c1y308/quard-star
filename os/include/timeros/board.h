#ifndef TIMEROS_BOARD_H
#define TIMEROS_BOARD_H

#include <timeros/device.h>

#define BOARD_IRQ_SOURCES 127U /* capacity, including reserved zero */

typedef struct {
    reg_t base;
    size_t size;
    unsigned sources, context;
} BoardPlic;

struct platform_device;

extern BoardPlic board_plic;
extern Driver *uart_driver;

/* 启动准备：解析设备树并建立板级设备资源。 */
int board_prepare(reg_t hart, reg_t dtb);
int board_resources_prepare(reg_t hart);
bool board_is_console(const struct dt_node *);
int board_device_ready(struct platform_device *);

/* 设备探测：启动硬件，并由平台驱动回调初始化各设备。 */
void board_probe(void);
int board_probe_device(struct platform_device *p);

/* 运行期访问：获取控制台设备。 */
Device *board_console(void);

#endif
