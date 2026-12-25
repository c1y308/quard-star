#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "quard_star.h"

static QueueHandle_t messages;
static volatile int preempted;

void vApplicationMallocFailedHook(void)
{
    panic("heap exhausted");
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    (void)task;
    uart_puts(name);
    panic("stack overflow");
}

static void producer(void *arg)
{
    int id = (int)(uintptr_t)arg;
    if (id == 2) {
        /* The receiver must wake up and preempt this busy task on a tick. */
        while (!preempted) __asm__ volatile("nop");
        taskYIELD();
    }
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        uart_puts(id == 1 ? "[task1] send 1\n" : "[task2] send 2\n");
        if (xQueueSend(messages, &id, 0) != pdPASS) panic("queue full");
        vTaskDelayUntil(&last, pdMS_TO_TICKS(1000));
    }
}

static void receiver(void *arg)
{
    (void)arg;
    uart_puts("[FreeRTOS] Scheduler started\n");
    vTaskDelay(3);
    preempted = 1;
    uart_puts("[FreeRTOS] Tick preemption OK\n");
    for (;;) {
        int id;
        if (xQueueReceive(messages, &id, portMAX_DELAY) != pdPASS)
            panic("queue receive failed");
        configASSERT(id == 1 || id == 2);
        uart_puts(id == 1 ? "[task3] receive 1\n" : "[task3] receive 2\n");
    }
}

int main(void)
{
    uart_puts("[FreeRTOS] Quard Star\n[FreeRTOS] Hart 7, S-mode\n[FreeRTOS] Tick rate 100 Hz\n");
    messages = xQueueCreate(20, sizeof(int));
    if (!messages) panic("queue creation failed");
    if (xTaskCreate(producer, "task1", 1024, (void *)1, 3, NULL) != pdPASS ||
        xTaskCreate(producer, "task2", 1024, (void *)2, 4, NULL) != pdPASS ||
        xTaskCreate(receiver, "task3", 1024, NULL, 5, NULL) != pdPASS)
        panic("task creation failed");
    vTaskStartScheduler();
    panic("scheduler returned");
}
