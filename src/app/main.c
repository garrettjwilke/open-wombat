/*
 * open-wombat M2: USB keyboard/mouse -> ADB keyboard/mouse.
 *
 * LEDs (active low, mapping confirmed on hardware):
 *   LED A (D2, RB7): steady on once the USB host layer is ready;
 *   LED B (D3, RA0): pulses for ~80 ms on keyboard/mouse activity.
 *
 * Bring-up diagnostics while the host is not ready:
 *   both off             : startup did not run / GPIO not driven
 *   A steady, never blinks: stuck in usb_host_init()
 *   A slow blink         : init done, waiting for USB attach
 *   A fast blink, B on   : attach seen, reset/enumeration retrying
 *   A steady, B slow blink: USB host ready but no HID mouse interface found
 *   A steady, B off idle : HID mouse found; B pulses on keyboard/mouse activity
 */

#include <stdint.h>

#include "pic32/gpio.h"
#include "pic32/time.h"
#include "adb/adb_device.h"
#include "app/usb_to_adb.h"
#include "usb/usb_host.h"

#define LED_A_MASK     (1u << 7)   /* RB7 -> D2 (A) */
#define LED_B_MASK     (1u << 0)   /* RA0 -> D3 (B) */
#define STOCK_B9       (1u << 9)   /* RB9 driven low by stock startup */
#define BUTTON_A       (1u << 4)   /* RA4 pull-up */
#define BUTTON_B       (1u << 4)   /* RB4 pull-up */

static void set_leds(int a_on, int b_on)
{
    gpio_write(GPIOB, LED_A_MASK, a_on ? 0 : 1);
    gpio_write(GPIOA, LED_B_MASK, b_on ? 0 : 1);
}

static void board_init(void)
{
    gpio_digital(GPIOA, 0xFFFFu);
    gpio_digital(GPIOB, 0xFFFFu);

    GPIOB->cnpdclr = 1u << 15;

    gpio_output(GPIOA, LED_B_MASK);
    gpio_output(GPIOB, LED_A_MASK | STOCK_B9);
    set_leds(0, 0);

    gpio_pullup(GPIOA, BUTTON_A);
    gpio_pullup(GPIOB, BUTTON_B);
}

int main(void)
{
    board_init();

    /* Init-started marker: A steady on; if usb_host_init() hangs it stays. */
    set_leds(1, 0);

    app_usb_to_adb_init();
    adb_device_init();
    usb_host_init();

    int led_a_on = 1, led_b_on = 0;
    int blink_a = 1, blink_b = 0;
    uint32_t now = time_us();
    uint32_t blink_a_at = now, blink_b_at = now;
    uint32_t led_b_until = 0;

    for (;;) {
        usb_host_task();
        adb_device_poll();
        now = time_us();

        int stage = usb_host_stage();
        int want_a, want_b = 0;

        if (stage == 2) {
            want_a = 1;
            if (usb_host_mouse_count() == 0) {
                /* Diagnostic: B slow-blinks (0.5 s on/off) whenever no HID
                 * mouse interface is present (also covers no HID at all). */
                if ((int32_t)(now - blink_b_at) >= 0) {
                    blink_b = !blink_b;
                    blink_b_at = now + 500000u;
                }
                want_b = blink_b;
                led_b_until = 0;
            } else {
                if (app_take_activity())
                    led_b_until = now + 80000u;
                if (led_b_on && (int32_t)(now - led_b_until) >= 0) {
                    want_b = 0;
                } else if (!led_b_on && (int32_t)(led_b_until - now) > 0) {
                    want_b = 1;
                } else {
                    want_b = led_b_on;
                }
            }
        } else {
            uint32_t half = (stage == 1) ? 50000u : 250000u;
            if ((int32_t)(now - blink_a_at) >= 0) {
                blink_a = !blink_a;
                blink_a_at = now + half;
            }
            want_a = blink_a;
            want_b = (stage == 1) ? 1 : 0;
            led_b_until = 0;
        }

        if (want_a != led_a_on || want_b != led_b_on) {
            led_a_on = want_a;
            led_b_on = want_b;
            set_leds(led_a_on, led_b_on);
        }
    }
}
