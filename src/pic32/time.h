#ifndef PIC32_TIME_H
#define PIC32_TIME_H

#include <stdint.h>

/* CP0 Count as a time base. The stock code treats 20 Count ticks as 1 us
 * (which implies SYSCLK around 40 MHz on this board). This is refined once
 * the real clock is measured on hardware. */
uint32_t time_us(void);
void delay_us(uint32_t us);

#endif
