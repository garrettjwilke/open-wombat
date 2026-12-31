#include "pic32/time.h"
#include "adb/adb_device.h"

static inline uint32_t cp0_count(void)
{
    uint32_t v;
    __asm__ volatile("mfc0 %0, $9" : "=r"(v));
    return v;
}

uint32_t time_us(void)
{
    return cp0_count() / 20u;
}

void delay_us(uint32_t us)
{
    uint32_t start = cp0_count();
    uint32_t ticks = us * 20u;

    /* Keep the ADB device responsive during USB port/power delays. The ADB
     * HAL does its own bit timing and never calls delay_us(). */
    while ((uint32_t)(cp0_count() - start) < ticks) {
        adb_device_poll();
    }
}
