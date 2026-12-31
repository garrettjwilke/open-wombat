#ifndef APP_USB_TO_ADB_H
#define APP_USB_TO_ADB_H

#include <stdint.h>

void app_usb_to_adb_init(void);
void app_usb_disconnected(void);
void app_on_keyboard_report(uint8_t mods, const uint8_t *keys);
void app_on_mouse_report(uint8_t buttons, int8_t dx, int8_t dy);

int app_kbd_caps_led_on(void);

/* Set by any USB keyboard/mouse report; the main loop drains it for LED B. */
int app_take_activity(void);

#endif
