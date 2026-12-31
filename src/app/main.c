/*
 * open-wombat M1: USB keyboard/mouse -> ADB keyboard/mouse.
 *
 * Board LEDs: A (RA0) is on while the USB host is ready and a HID device was
 * found; B (RB7) is reserved for activity. The emulator stubs the ADB HAL and
 * delay functions; on hardware the bit-bang HAL lands in M2.
 */

#include <stdint.h>

#include "pic32/gpio.h"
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

    int led_on = 0;

    for (;;) {
        usb_host_task();
        adb_device_poll();

        int want = usb_host_ready();
        if (want != led_on) {
            led_on = want;
            gpio_write(GPIOA, LED_A, led_on ? 0 : 1);
        }
    }
}
