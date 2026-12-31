#ifndef APP_USB_TO_ADB_H
#define APP_USB_TO_ADB_H

#include <stdint.h>

#define APP_MAX_HID 8
#define APP_PROTO_KEYBOARD 1
#define APP_PROTO_MOUSE 2

void app_usb_to_adb_init(void);

/* Called by the USB host layer when a HID interface slot appears/disappears. */
void app_hid_attached(uint8_t id, uint8_t protocol);
void app_hid_detached(uint8_t id);

void app_on_keyboard_report(uint8_t id, uint8_t mods, const uint8_t *keys);
void app_on_mouse_report(uint8_t id, uint8_t buttons, int dx, int dy);

/* Mouse movement multiplier (default 1). */
void app_set_mouse_scale(int scale);

int app_kbd_caps_led_on(void);

/* Set by any USB keyboard/mouse report; the main loop drains it for LED B. */
int app_take_activity(void);

#endif
