#include <stdint.h>
#include <time.h>
#include <sys/types.h>
#include "FreeRTOS.h"
#include "task.h"

/* Monotonic time since boot, derived from the FreeRTOS tick.
 * Used by Micro-XRCE-DDS for timeouts; the clock id is ignored. */
int clock_gettime(clockid_t clk_id, struct timespec *tp)
{
    (void)clk_id;
    static uint32_t last = 0;
    static uint64_t wraps = 0;

    taskENTER_CRITICAL();
    uint32_t now = (uint32_t)xTaskGetTickCount();
    if (now < last) { wraps++; }          /* extend the 32-bit tick to 64 bits */
    last = now;
    uint64_t ticks = (wraps << 32) | now;
    taskEXIT_CRITICAL();

    uint64_t ms = (ticks * 1000ULL) / configTICK_RATE_HZ;
    tp->tv_sec  = (time_t)(ms / 1000ULL);
    tp->tv_nsec = (long)((ms % 1000ULL) * 1000000ULL);
    return 0;
}

