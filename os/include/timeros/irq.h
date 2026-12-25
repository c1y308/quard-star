#ifndef TOS_IRQ_H__
#define TOS_IRQ_H__

#include <timeros/device.h>

typedef void (*irq_handler_t)(unsigned irq, void *context);
void irq_init(void);
int irq_register(unsigned irq, irq_handler_t handler, void *context);
int irq_enable(unsigned irq);
int irq_disable(unsigned irq);
int irq_unregister(unsigned irq, void *context);
void irq_handler(void);
/* UART0 compatibility helpers; stdin uses the character device API. */
int uart0_getchar(void);
u64 uart0_rx_dropped(void);
u64 uart_rx_dropped(Device *dev);

#endif
