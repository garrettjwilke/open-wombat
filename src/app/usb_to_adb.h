#ifndef APP_USB_TO_ADB_H
#define APP_USB_TO_ADB_H

#include <stdint.h>

#include "usb/hid_report.h"

#define APP_MAX_HID 8
#define APP_PROTO_KEYBOARD 1
#define APP_PROTO_MOUSE 2
#define APP_PROTO_GAMEPAD 3

#define APP_RIGHT_CLICK_CTRL_LEFT 0   /* USB right button -> Ctrl + left click */
#define APP_RIGHT_CLICK_REAL      1   /* USB right button -> ADB button 2 */

#define APP_SCROLL_ARROWS 0           /* wheel -> synthetic Up/Down arrow keys */
#define APP_SCROLL_WHEEL  1           /* wheel -> handler 0x77 byte 3 */

void app_usb_to_adb_init(void);

/* Called by the USB host layer when a HID interface slot appears/disappears. */
void app_hid_attached(uint8_t id, uint8_t protocol);
void app_hid_detached(uint8_t id);

void app_usb_poll(void);
void app_on_keyboard_report(uint8_t id, uint8_t mods, const uint8_t *keys);
void app_on_keyboard_bitmap(uint8_t id, uint8_t mods,
                            const uint8_t keys_bitmap[16]);
void app_on_mouse_report(uint8_t id, uint8_t buttons, int dx, int dy,
                         int wheel);
void app_on_gamepad_report(uint8_t id, const hid_gamepad_report_t *gp);

/* Mouse movement multiplier (default 1). */
void app_set_mouse_scale(int scale);
int app_get_mouse_scale(void);

/* Set by hotkeys (R/M/W) or a preferences-menu save; main saves to flash. */
int app_take_settings_changed(void);
void app_request_settings_save(void);

/* Right-button behaviour; default APP_RIGHT_CLICK_CTRL_LEFT. */
void app_set_right_click_mode(uint8_t mode);
uint8_t app_right_click_mode(void);

/* Scroll-wheel behaviour; default APP_SCROLL_ARROWS. */
void app_set_scroll_mode(uint8_t mode);
uint8_t app_get_scroll_mode(void);

/* Marks that a smart host (e.g. crisp OS) configured the wheel extension.
 * Saved in flash so the host does not override a later explicit choice. */
void app_set_host_configured(uint8_t on);
uint8_t app_host_configured(void);

int app_kbd_caps_led_on(void);

/* Set by any USB keyboard/mouse report; the main loop drains it for LED B. */
int app_take_activity(void);

#endif
