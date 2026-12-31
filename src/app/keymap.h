#ifndef APP_KEYMAP_H
#define APP_KEYMAP_H

#include <stdint.h>

#define ADB_KEY_NONE 0xFF

/* ADB keycodes for keys that live in the USB boot-report modifier byte. */
#define ADB_KEY_LEFT_CTRL    0x36
#define ADB_KEY_LEFT_COMMAND 0x37
#define ADB_KEY_LEFT_SHIFT   0x38
#define ADB_KEY_CAPS_LOCK    0x39
#define ADB_KEY_LEFT_OPTION  0x3A
#define ADB_KEY_RIGHT_SHIFT  0x7B
#define ADB_KEY_RIGHT_OPTION 0x7C
#define ADB_KEY_RIGHT_CTRL   0x7D
#define ADB_KEY_DOWN         0x3D
#define ADB_KEY_UP           0x3E

/* USB HID keyboard usage (not modifiers) -> ADB keycode, or ADB_KEY_NONE. */
uint8_t keymap_usb_to_adb(uint8_t usage);

/* USB modifier bit (0..7) -> ADB keycode. */
uint8_t keymap_modifier_keycode(int bit);

/* USB boot keyboard modifier byte -> ADB register 2 active bits
 * (bit0 Command, bit1 Option, bit2 Shift, bit3 Control). */
uint8_t keymap_modifiers_active(uint8_t usb_mods);

#endif
