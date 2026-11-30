#ifndef UTILS_H
#define UTILS_H

#include "Std_Types.h"

/* Approximate busy-wait delay based on SystemCoreClock. Call
 * SystemCoreClockUpdate() after changing the clock. Leaves SysTick untouched.
 * Interrupts/task switches extend the elapsed delay. This keeps the calling
 * task busy; use vTaskDelay/xTaskDelayUntil when the task should block. */
void DelayMs(uint32 Milliseconds);

#endif
