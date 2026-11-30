#include "Utils.h"
#include "stm32f1xx.h"

void DelayMs(uint32 Milliseconds)
{
    /* Estimate four core cycles per iteration for the Cortex-M3 loop below.
     * Actual timing depends on instruction fetches and interrupt activity. */
    uint32 iterationsPerMs = SystemCoreClock / 4000U;
    if (iterationsPerMs == 0U) {
        iterationsPerMs = 1U;
    }

    for (uint32 elapsed = 0U; elapsed < Milliseconds; ++elapsed) {
        uint32 remaining = iterationsPerMs;
        /* Keep the counting loop intact at every compiler optimization level. */
        __asm volatile (
            "1: subs %0, %0, #1\n"
            "   bne 1b\n"
            : "+r" (remaining)
            :
            : "cc"
        );
    }
}
