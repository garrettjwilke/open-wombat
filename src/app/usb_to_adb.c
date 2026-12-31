/*
 * USB HID boot report -> ADB keyboard/mouse state.
 */

#include <stdint.h>

#include "app/keymap.h"
#include "app/usb_to_adb.h"
#include "adb/adb_device.h"

static uint8_t prev_mods;
static uint8_t prev_keys[6];
static volatile uint8_t activity;

void app_usb_to_adb_init(void)
{
    prev_mods = 0;
    for (int i = 0; i < 6; i++)
        prev_keys[i] = 0;
    activity = 0;
}

/* Called when a USB HID device goes away: synthesize release events so the
 * Mac does not keep stuck keys/buttons. */
void app_usb_disconnected(void)
{
    for (int bit = 0; bit < 8; bit++) {
        if (prev_mods & (1u << bit)) {
            uint8_t code = keymap_modifier_keycode(bit);
            if (code != ADB_KEY_NONE)
                adb_kbd_push_event((uint8_t)(0x80u | code));
        }
    }
    for (int i = 0; i < 6; i++) {
        uint8_t k = prev_keys[i];
        if (k != 0) {
            uint8_t code = keymap_usb_to_adb(k);
            if (code != ADB_KEY_NONE)
                adb_kbd_push_event((uint8_t)(0x80u | code));
        }
        prev_keys[i] = 0;
    }
    prev_mods = 0;
    adb_kbd_set_modifiers(0);
    adb_mouse_add(0, 0, 0);   /* release left button if it was held */
    activity = 0;
}

int app_take_activity(void)
{
    if (!activity)
        return 0;
    activity = 0;
    return 1;
}

static int key_in(const uint8_t *keys, uint8_t key)
{
    for (int i = 0; i < 6; i++) {
        if (keys[i] == key)
            return 1;
    }
    return 0;
}

void app_on_keyboard_report(uint8_t mods, const uint8_t *keys)
{
    uint8_t changed = (uint8_t)(prev_mods ^ mods);

    activity = 1;

    /* Modifier key changes become ADB key events too. */
    for (int bit = 0; bit < 8; bit++) {
        if (changed & (1u << bit)) {
            uint8_t code = keymap_modifier_keycode(bit);
            if (code != ADB_KEY_NONE) {
                if (mods & (1u << bit))
                    adb_kbd_push_event(code);
                else
                    adb_kbd_push_event((uint8_t)(0x80u | code));
            }
        }
    }
    prev_mods = mods;
    adb_kbd_set_modifiers(keymap_modifiers_active(mods));

    /* Released keys first, then newly pressed keys. */
    for (int i = 0; i < 6; i++) {
        uint8_t k = prev_keys[i];
        if (k != 0 && !key_in(keys, k)) {
            uint8_t code = keymap_usb_to_adb(k);
            if (code != ADB_KEY_NONE)
                adb_kbd_push_event((uint8_t)(0x80u | code));
        }
    }
    for (int i = 0; i < 6; i++) {
        uint8_t k = keys[i];
        if (k != 0 && !key_in(prev_keys, k)) {
            uint8_t code = keymap_usb_to_adb(k);
            if (code != ADB_KEY_NONE)
                adb_kbd_push_event(code);
        }
    }
    for (int i = 0; i < 6; i++)
        prev_keys[i] = keys[i];
}

void app_on_mouse_report(uint8_t buttons, int8_t dx, int8_t dy)
{
    activity = 1;
    adb_mouse_add(dx, dy, buttons);
}

int app_kbd_caps_led_on(void)
{
    return adb_kbd_caps_led_on();
}
