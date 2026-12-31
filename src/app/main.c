/*
 * open-wombat M0: board pin setup and A/B LED blink.
 *
 * Pin usage recovered from the stock 3.27 startup (FUN_9d020818) and the
 * factory-test pattern routine (FUN_9d022770):
 *   RA0 = LED A (D2), RB7 = LED B (D3), RB9 output low at boot,
 *   RA4 and RB4 pulled-up inputs. ANSELA/B are cleared to digital.
 */

#include <stdint.h>

#include "pic32/gpio.h"

#define LED_A       (1u << 0)   /* RA0, D2 */
#define LED_B       (1u << 7)   /* RB7, D3 */
#define STOCK_B9    (1u << 9)   /* RB9 driven low by stock startup */
#define BUTTON_A    (1u << 4)   /* RA4 pull-up */
#define BUTTON_B    (1u << 4)   /* RB4 pull-up */

/* Initialized .data: exercises the startup copy from flash to RAM. */
static volatile uint32_t delay_ticks = 1200000u;

static void delay(volatile uint32_t n)
{
    while (n) {
        n--;
        __asm__ volatile("nop");
    }
}

static void board_init(void)
{
    gpio_digital(GPIOA, 0xFFFFu);
    gpio_digital(GPIOB, 0xFFFFu);

    GPIOB->cnpdclr = 1u << 15;      /* stock clears CNPDB15 */

    gpio_output(GPIOA, LED_A);
    gpio_output(GPIOB, LED_B | STOCK_B9);
    gpio_write(GPIOA, LED_A, 1);
    gpio_write(GPIOB, LED_B, 1);

    gpio_pullup(GPIOA, BUTTON_A);
    gpio_pullup(GPIOB, BUTTON_B);
}

int main(void)
{
    board_init();

    for (;;) {
        /* Alternate the two LEDs; works whether they are active high or low. */
        gpio_write(GPIOA, LED_A, 0);
        gpio_write(GPIOB, LED_B, 1);
        delay(delay_ticks);

        gpio_write(GPIOA, LED_A, 1);
        gpio_write(GPIOB, LED_B, 0);
        delay(delay_ticks);
    }
}
