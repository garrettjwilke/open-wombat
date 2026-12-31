/*
 * open-wombat M1: USB keyboard/mouse -> ADB keyboard/mouse.
 *
 * Board LEDs: A (RA0) is on while the USB host is ready and a HID device was
 * found; B (RB7) is reserved for activity. The emulator stubs the ADB HAL and
 * delay functions; on hardware the bit-bang HAL lands in M2.
 */

#include <stdint.h>

#include "pic32/gpio.h"
#include "pic32/time.h"
#include "adb/adb_device.h"
#include "app/usb_to_adb.h"
#include "usb/usb_host.h"

#define LED_A          (1u << 0)   /* RA0, D2 */
#define LED_B          (1u << 7)   /* RB7, D3 */
#define STOCK_B9       (1u << 9)   /* RB9 driven low by stock startup */
#define BUTTON_A       (1u << 4)   /* RA4 pull-up */
#define BUTTON_B       (1u << 4)   /* RB4 pull-up */

static void board_init(void)
{
    gpio_digital(GPIOA, 0xFFFFu);
    gpio_digital(GPIOB, 0xFFFFu);

    GPIOB->cnpdclr = 1u << 15;

    gpio_output(GPIOA, LED_A);
    gpio_output(GPIOB, LED_B | STOCK_B9);
    /* Both LEDs start in the stock idle state (high = off for active-low). */
    gpio_write(GPIOA, LED_A, 1);
    gpio_write(GPIOB, LED_B, 1);

    gpio_pullup(GPIOA, BUTTON_A);
    gpio_pullup(GPIOB, BUTTON_B);
}

int main(void)
{
    board_init();
    app_usb_to_adb_init();
    adb_device_init();
    usb_host_init();

    int led_a_on = 0;
    int led_b_on = 0;
    uint32_t led_b_until = 0;
    uint32_t now = time_us();

    for (;;) {
        usb_host_task();
        adb_device_poll();

        int want_a = usb_host_ready();
        if (want_a != led_a_on) {
            led_a_on = want_a;
            gpio_write(GPIOA, LED_A, led_a_on ? 0 : 1);
        }

        if (app_take_activity())
            led_b_until = now + 80000u;     /* ~80 ms activity flash */

        if (led_b_on && (int32_t)(now - led_b_until) >= 0) {
            led_b_on = 0;
            gpio_write(GPIOB, LED_B, 1);
        } else if (!led_b_on && (int32_t)(led_b_until - now) > 0) {
            led_b_on = 1;
            gpio_write(GPIOB, LED_B, 0);
        }

        now = time_us();
    }
}
