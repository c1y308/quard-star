/*
 * FreeRTOS Kernel V10.4.3 LTS Patch 3
 * Copyright (C) 2020 Amazon.com, Inc. or its affiliates.  All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
 * the Software, and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
 * FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
 * COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
 * IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 * https://www.FreeRTOS.org
 * https://github.com/FreeRTOS
 *
 * 1 tab == 4 spaces!
 */

#include "FreeRTOS.h"
#include "task.h"
#include "sbi.h"

static StackType_t xISRStack[configISR_STACK_SIZE_WORDS] __attribute__((aligned(16)));
const StackType_t xISRStackTop = (StackType_t)&xISRStack[configISR_STACK_SIZE_WORDS];
static uint64_t deadline;

void vPortSetupTimerInterrupt(void)
{
    /* Keep the original phase. Past deadlines immediately retrigger a tick. */
    deadline += configCPU_CLOCK_HZ / configTICK_RATE_HZ;
    sbi_set_timer(deadline);
}

BaseType_t xPortStartScheduler(void)
{
    extern void xPortStartFirstTask(void);
    __asm__ volatile("rdtime %0" : "=r"(deadline));
    vPortSetupTimerInterrupt();
    __asm__ volatile("csrs sie, %0" :: "r"(0x22UL) : "memory");
    xPortStartFirstTask();
    return pdFAIL;
}

void prvTaskExitError(void)
{
    panic("task returned");
}

void vPortEndScheduler(void)
{
    panic("scheduler stopped");
}
