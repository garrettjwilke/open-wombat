/*
 * open-wombat M2: USB keyboard/mouse -> ADB keyboard/mouse.
 *
 * LEDs (active low):
 *   A (RA0) steady on once the USB host layer is ready (stock-like);
 *   B (RB7) pulses for ~80 ms on keyboard/mouse activity.
 *
 * Bring-up diagnostics while the host is not ready yet:
 *   both off      : startup did not reach main (or GPIO not driven)
 *   A steady on   : stuck inside usb_host_init()/usb_otg_init()
 *   A slow blink  : init done, waiting for USB attach (U1IR.ATTACHIF)
 *   A fast blink, B on : attach seen, port reset / enumeration retrying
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
    gpio_write(GPIOA, LED_A, 1);        /* both off (high = off) */
    gpio_write(GPIOB, LED_B, 1);

    gpio_pullup(GPIOA, BUTTON_A);
    gpio_pullup(GPIOB, BUTTON_B);
}

int main(void)
{
    board_init();

    /* Init-started marker: stays on if usb_host_init() hangs. */
    gpio_write(GPIOA, LED_A, 0);

    app_usb_to_adb_init();
    adb_device_init();
    usb_host_init();

    int stage = usb_host_stage();
    int led_a_on = 1;
    int led_b_on = 0;
    int blink_on = 1;
    uint32_t blink_at = time_us();
    uint32_t led_b_until = 0;
    uint32_t now = blink_at;

    for (;;) {
        usb_host_task();
        adb_device_poll();
        now = time_us();
        stage = usb_host_stage();

        int want_a, want_b = 0;

        if (stage == 2) {
            want_a = 1;
            if (app_take_activity())
                led_b_until = now + 80000u;
            if (led_b_on && (int32_t)(now - led_b_until) >= 0) {
                want_b = 0;
            } else if (!led_b_on && (int32_t)(led_b_until - now) > 0) {
                want_b = 1;
            } else {
                want_b = led_b_on;
            }
        } else {
            /* Blink A: slow while waiting for attach, fast while retrying. */
            uint32_t half = (stage == 1) ? 50000u : 250000u;
            if ((int32_t)(now - blink_at) >= 0) {
                blink_on = !blink_on;
                blink_at = now + half;
            }
            want_a = blink_on;
            if (stage == 1)
                want_b = 1;
            led_b_until = 0;
        }

        if (want_a != led_a_on) {
            led_a_on = want_a;
            gpio_write(GPIOA, LED_A, led_a_on ? 0 : 1);
        }
        if (want_b != led_b_on) {
            led_b_on = want_b;
            gpio_write(GPIOB, LED_B, led_b_on ? 0 : 1);
        }
    }
}
