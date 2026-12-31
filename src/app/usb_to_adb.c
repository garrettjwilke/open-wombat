/*
 * USB HID boot/report input -> combined ADB keyboard and mouse state.
 *
 * Multiple USB keyboards and mice are supported: each HID interface has its
 * own slot and held-key state; ADB key events are emitted on combined
 * transitions (a key released on one keyboard stays held if another
 * keyboard still holds it). Mouse movement accumulates across mice and the
 * ADB buttons are the OR of all mice's buttons.
 *
 * Right button modes:
 *   APP_RIGHT_CLICK_CTRL_LEFT (default): USB right button synthesizes an ADB
 *     Control modifier + ADB left-button click (classic Mac contextual click).
 *   APP_RIGHT_CLICK_REAL: USB right button is reported as ADB extended-mouse
 *     button 2 (requires the mouse to present handler ID 4).
 */

#include <stdint.h>

#include "app/keymap.h"
#include "app/usb_to_adb.h"
#include "adb/adb_device.h"

typedef struct {
    uint8_t active;
    uint8_t protocol;      /* APP_PROTO_* */
    uint8_t mods;          /* last USB boot keyboard modifier byte */
    uint8_t keys[6];       /* last USB boot keyboard key usages */
    uint8_t buttons;       /* last mouse buttons (bit0..3) */
} hid_state_t;

static hid_state_t devs[APP_MAX_HID];
static uint8_t key_refs[128];       /* ADB keycode hold counts across devices */
static volatile uint8_t activity;
static int mouse_scale = 1;
static uint8_t right_click_mode = APP_RIGHT_CLICK_CTRL_LEFT;
static uint8_t synth_ctrl;          /* synthetic Control held for right click */

static uint8_t combined_mods(void)
{
    uint8_t m = 0;
    for (int i = 0; i < APP_MAX_HID; i++) {
        if (devs[i].active && devs[i].protocol == APP_PROTO_KEYBOARD)
            m |= devs[i].mods;
    }
    return m;
}

static uint8_t combined_mouse_buttons(void)
{
    uint8_t b = 0;
    for (int i = 0; i < APP_MAX_HID; i++) {
        if (devs[i].active && devs[i].protocol == APP_PROTO_MOUSE)
            b |= (uint8_t)(devs[i].buttons & 0x0Fu);
    }
    return b;
}

static void adb_key_press(uint8_t code)
{
    if (code == ADB_KEY_NONE)
        return;
    if (key_refs[code] == 0)
        adb_kbd_push_event(code);
    if (key_refs[code] < 255)
        key_refs[code]++;
}

static void adb_key_release(uint8_t code)
{
    if (code == ADB_KEY_NONE)
        return;
    if (key_refs[code] > 0)
        key_refs[code]--;
    if (key_refs[code] == 0)
        adb_kbd_push_event((uint8_t)(0x80u | code));
}

static void refresh_adb_modifiers(void)
{
    uint8_t active = keymap_modifiers_active(combined_mods());
    if (synth_ctrl)
        active |= (1u << 3);       /* Control */
    adb_kbd_set_modifiers(active);
}

static void update_modifiers(uint8_t old_comb, uint8_t new_comb)
{
    uint8_t changed = (uint8_t)(old_comb ^ new_comb);

    for (int bit = 0; bit < 8; bit++) {
        if (changed & (1u << bit)) {
            uint8_t code = keymap_modifier_keycode(bit);
            if (new_comb & (1u << bit))
                adb_key_press(code);
            else
                adb_key_release(code);
        }
    }
    refresh_adb_modifiers();
}

/* Push the combined mouse state to the ADB engine, applying the current
 * right-click mode and the synthetic Control press/release ordering. */
static void commit_mouse(int dx, int dy)
{
    uint8_t raw = combined_mouse_buttons();
    uint8_t adb_buttons;
    int want_ctrl;

    if (right_click_mode == APP_RIGHT_CLICK_CTRL_LEFT) {
        want_ctrl = (raw & 0x02u) ? 1 : 0;
        adb_buttons = (uint8_t)(raw & 0x0Du);   /* left, middle, fourth */
        if (raw & 0x02u)
            adb_buttons |= 0x01u;               /* right -> left click */
    } else {
        want_ctrl = 0;
        adb_buttons = raw;                      /* left, right, middle, fourth */
    }

    if (want_ctrl && !synth_ctrl) {
        /* Press Ctrl before the synthetic left click. */
        synth_ctrl = 1;
        adb_key_press(ADB_KEY_LEFT_CTRL);
        refresh_adb_modifiers();
        adb_mouse_add(dx, dy, adb_buttons);
    } else if (!want_ctrl && synth_ctrl) {
        /* Release the mouse button before releasing Ctrl. */
        adb_mouse_add(dx, dy, adb_buttons);
        synth_ctrl = 0;
        adb_key_release(ADB_KEY_LEFT_CTRL);
        refresh_adb_modifiers();
    } else {
        adb_mouse_add(dx, dy, adb_buttons);
    }
}

void app_usb_to_adb_init(void)
{
    for (int i = 0; i < APP_MAX_HID; i++) {
        devs[i].active = 0;
        devs[i].protocol = 0;
        devs[i].mods = 0;
        devs[i].buttons = 0;
        for (int k = 0; k < 6; k++)
            devs[i].keys[k] = 0;
    }
    for (int i = 0; i < 128; i++)
        key_refs[i] = 0;
    activity = 0;
    mouse_scale = 1;
    right_click_mode = APP_RIGHT_CLICK_CTRL_LEFT;
    synth_ctrl = 0;
    adb_kbd_set_modifiers(0);
    adb_mouse_add(0, 0, 0);
}

void app_set_mouse_scale(int scale)
{
    if (scale < 1)
        scale = 1;
    if (scale > 16)
        scale = 16;
    mouse_scale = scale;
}

void app_set_right_click_mode(uint8_t mode)
{
    if (mode != APP_RIGHT_CLICK_REAL)
        mode = APP_RIGHT_CLICK_CTRL_LEFT;
    right_click_mode = mode;
    adb_device_set_mouse_default_handler(
        mode == APP_RIGHT_CLICK_REAL ? 4 : 1);

    if (synth_ctrl) {
        synth_ctrl = 0;
        adb_key_release(ADB_KEY_LEFT_CTRL);
        refresh_adb_modifiers();
    }
    commit_mouse(0, 0);
}

uint8_t app_right_click_mode(void)
{
    return right_click_mode;
}

void app_hid_attached(uint8_t id, uint8_t protocol)
{
    if (id >= APP_MAX_HID)
        return;
    devs[id].active = 1;
    devs[id].protocol = protocol;
    devs[id].mods = 0;
    devs[id].buttons = 0;
    for (int k = 0; k < 6; k++)
        devs[id].keys[k] = 0;
}

void app_hid_detached(uint8_t id)
{
    if (id >= APP_MAX_HID || !devs[id].active)
        return;

    uint8_t old_comb = combined_mods();

    if (devs[id].protocol == APP_PROTO_KEYBOARD) {
        for (int k = 0; k < 6; k++) {
            uint8_t key = devs[id].keys[k];
            if (key != 0) {
                uint8_t code = keymap_usb_to_adb(key);
                adb_key_release(code);
            }
            devs[id].keys[k] = 0;
        }
        devs[id].mods = 0;
        devs[id].active = 0;
        uint8_t new_comb = combined_mods();
        update_modifiers(old_comb, new_comb);
    } else {
        devs[id].buttons = 0;
        devs[id].active = 0;
        commit_mouse(0, 0);
    }
}

static int key_in(const uint8_t *keys, uint8_t key)
{
    for (int i = 0; i < 6; i++) {
        if (keys[i] == key)
            return 1;
    }
    return 0;
}

void app_on_keyboard_report(uint8_t id, uint8_t mods, const uint8_t *keys)
{
    if (id >= APP_MAX_HID)
        return;
    if (!devs[id].active || devs[id].protocol != APP_PROTO_KEYBOARD)
        app_hid_attached(id, APP_PROTO_KEYBOARD);

    uint8_t old_comb = combined_mods();

    /* Released keys first, then newly pressed keys. */
    for (int i = 0; i < 6; i++) {
        uint8_t k = devs[id].keys[i];
        if (k != 0 && !key_in(keys, k))
            adb_key_release(keymap_usb_to_adb(k));
    }
    for (int i = 0; i < 6; i++) {
        uint8_t k = keys[i];
        if (k != 0 && !key_in(devs[id].keys, k))
            adb_key_press(keymap_usb_to_adb(k));
    }
    for (int i = 0; i < 6; i++)
        devs[id].keys[i] = keys[i];
    devs[id].mods = mods;

    uint8_t new_comb = combined_mods();
    update_modifiers(old_comb, new_comb);
    activity = 1;
}

void app_on_mouse_report(uint8_t id, uint8_t buttons, int dx, int dy)
{
    if (id >= APP_MAX_HID)
        return;
    if (!devs[id].active || devs[id].protocol != APP_PROTO_MOUSE) {
        devs[id].active = 1;
        devs[id].protocol = APP_PROTO_MOUSE;
        devs[id].buttons = 0;
    }
    devs[id].buttons = buttons & 0x0Fu;

    int32_t sdx = (int32_t)dx * mouse_scale;
    int32_t sdy = (int32_t)dy * mouse_scale;
    if (sdx > 2047)
        sdx = 2047;
    if (sdx < -2048)
        sdx = -2048;
    if (sdy > 2047)
        sdy = 2047;
    if (sdy < -2048)
        sdy = -2048;

    commit_mouse((int)sdx, (int)sdy);
    activity = 1;
}

int app_take_activity(void)
{
    if (!activity)
        return 0;
    activity = 0;
    return 1;
}

int app_kbd_caps_led_on(void)
{
    return adb_kbd_caps_led_on();
}
