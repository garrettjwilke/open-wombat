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
 *
 * Scroll wheel modes:
 *   APP_SCROLL_ARROWS (default): wheel ticks synthesize Up/Down arrow taps.
 *   APP_SCROLL_WHEEL: wheel deltas are queued for the open-wombat handler
 *     0x77 (extended mouse bytes + signed wheel byte), for hosts whose
 *     driver selects that handler. Without such a driver, wheel input in
 *     this mode produces no scrolling.
 */

#include <stdint.h>

#include "app/keymap.h"
#include "app/prefs_menu.h"
#include "app/usb_to_adb.h"
#include "adb/adb_device.h"
#include "app/gamepad_profiles.h"

typedef struct {
    uint8_t active;
    uint8_t protocol;      /* APP_PROTO_* */
    uint8_t mods;          /* last USB boot keyboard modifier byte */
    uint8_t keys[16];      /* bitmap of held keyboard usages 0..127 */
    uint8_t suppressed[16];/* per-usage: intercepted by hotkey/menu */
    uint8_t buttons;       /* last mouse buttons (bit0..3) */
} hid_state_t;

static hid_state_t devs[APP_MAX_HID];
static uint8_t key_refs[128];       /* ADB keycode hold counts across devices */
static volatile uint8_t activity;
static int mouse_scale = 1;
static uint8_t right_click_mode = APP_RIGHT_CLICK_CTRL_LEFT;
static uint8_t scroll_mode = APP_SCROLL_ARROWS;
static uint8_t host_configured;
static int32_t scroll_pending;      /* signed arrow ticks still to queue */
static uint8_t synth_ctrl;          /* synthetic Control held for right click */
static uint8_t synth_click;         /* synthetic ADB left button held */
static uint8_t waiting_ctrl_release;
static int ctrl_release_seq;
static volatile uint8_t settings_changed;
static uint8_t gamepad_mouse_buttons;
static uint8_t gamepad_mods;
static uint8_t gamepad_keys[16];      /* held synthetic ADB keycodes */
static uint8_t gamepad_last_profile;  /* active profile id last polled */
static uint8_t gamepad_prev_dir;
static int32_t gamepad_acc_x, gamepad_acc_y;

static void sync_adb_config(void)
{
    adb_device_set_mouse_config(right_click_mode, (uint8_t)mouse_scale,
                                scroll_mode, host_configured);
}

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
    uint8_t b = gamepad_mouse_buttons;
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

static int chord_active(uint8_t mods)
{
    int ctrl = mods & (0x01u | 0x10u);
    int shift = mods & (0x02u | 0x20u);
    int alt = mods & (0x04u | 0x40u);
    int gui = mods & (0x08u | 0x80u);
    return ctrl && shift && alt && !gui;
}

/* Ctrl+Alt+Shift + R toggles right-click mode; + M cycles mouse scale
 * 1x -> 2x -> 4x -> 8x -> 1x; + W toggles scroll mode; + P opens the typed
 * preferences menu. Returns 1 if the key was consumed. */
static int handle_hotkey(uint8_t mods, uint8_t usage)
{
    if (!chord_active(mods))
        return 0;
    if (usage == 0x15u) {          /* 'r' */
        uint8_t mode = (right_click_mode == APP_RIGHT_CLICK_CTRL_LEFT) ?
                       APP_RIGHT_CLICK_REAL : APP_RIGHT_CLICK_CTRL_LEFT;
        app_set_right_click_mode(mode);
        settings_changed = 1;
        return 1;
    }
    if (usage == 0x10u) {          /* 'm' */
        int scale = mouse_scale * 2;
        if (scale > 8)
            scale = 1;
        app_set_mouse_scale(scale);
        settings_changed = 1;
        return 1;
    }
    if (usage == 0x1Au) {          /* 'w' */
        uint8_t mode = (scroll_mode == APP_SCROLL_ARROWS) ?
                       APP_SCROLL_WHEEL : APP_SCROLL_ARROWS;
        app_set_scroll_mode(mode);
        settings_changed = 1;
        return 1;
    }
    if (usage == 0x13u) {          /* 'p' */
        scroll_pending = 0;
        prefs_menu_open();
        return 1;
    }
    return 0;
}

static void refresh_adb_modifiers(void)
{
    uint8_t active = keymap_modifiers_active(combined_mods()) | gamepad_mods;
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

/* Current ADB mouse buttons from the combined USB button state, including
 * the synthetic left click produced in Ctrl+left mode. */
static uint8_t adb_mouse_buttons(void)
{
    uint8_t raw = combined_mouse_buttons();
    if (right_click_mode == APP_RIGHT_CLICK_CTRL_LEFT) {
        uint8_t b = (uint8_t)(raw & 0x0Du);   /* left, middle, fourth */
        if (synth_click)
            b |= 0x01u;
        return b;
    }
    return raw;
}

static void push_mouse(int dx, int dy)
{
    adb_mouse_add(dx, dy, adb_mouse_buttons());
}

static void drain_scroll_arrows(void)
{
    while (scroll_pending != 0) {
        uint8_t code = (scroll_pending > 0) ? ADB_KEY_UP : ADB_KEY_DOWN;
        if (!adb_kbd_queue_tap(code))
            break;
        if (scroll_pending > 0)
            scroll_pending--;
        else
            scroll_pending++;
    }
}

/*
 * Order a synthetic Ctrl+click so the Mac sees Control before the click:
 *   1. USB right down -> queue ADB Ctrl key press and set keyboard reg2.
 *   2. Wait until the keyboard event queue has been drained by the host
 *      (Talk reg0 served), then press the ADB left mouse button.
 *   3. USB right up -> release the mouse button immediately, wait until the
 *      host has polled the mouse release (Talk reg0 sequence advances),
 *      then release Ctrl.
 * Call from the main loop so steps 2/3 advance without new USB reports.
 */
void app_usb_poll(void)
{
    if (prefs_menu_active())
        prefs_menu_poll(combined_mods());
    else
        drain_scroll_arrows();

    uint8_t raw = combined_mouse_buttons();
    int right = (right_click_mode == APP_RIGHT_CLICK_CTRL_LEFT) &&
                ((raw & 0x02u) != 0);

    if (right_click_mode != APP_RIGHT_CLICK_CTRL_LEFT) {
        if (synth_ctrl || synth_click || waiting_ctrl_release) {
            synth_click = 0;
            waiting_ctrl_release = 0;
            if (synth_ctrl) {
                synth_ctrl = 0;
                adb_key_release(ADB_KEY_LEFT_CTRL);
                refresh_adb_modifiers();
            }
            push_mouse(0, 0);
        }
        return;
    }

    if (right) {
        if (waiting_ctrl_release) {
            /* Pressed again before the previous release was served; keep
             * Ctrl held and allow a new click. */
            waiting_ctrl_release = 0;
        }
        if (!synth_ctrl) {
            synth_ctrl = 1;
            adb_key_press(ADB_KEY_LEFT_CTRL);
            refresh_adb_modifiers();
        }
        if (!synth_click && adb_kbd_events_pending() == 0) {
            synth_click = 1;
            push_mouse(0, 0);
        }
    } else {
        if (synth_click) {
            synth_click = 0;
            push_mouse(0, 0);           /* mouse button up first */
            if (synth_ctrl) {
                waiting_ctrl_release = 1;
                ctrl_release_seq = adb_mouse_talk_seq();
            }
        }
        if (synth_ctrl) {
            if (!waiting_ctrl_release) {
                /* Right was released before the Ctrl event was delivered
                 * and no click was pressed; release Ctrl now. */
                synth_ctrl = 0;
                adb_key_release(ADB_KEY_LEFT_CTRL);
                refresh_adb_modifiers();
            } else if (adb_mouse_talk_seq() != ctrl_release_seq) {
                waiting_ctrl_release = 0;
                synth_ctrl = 0;
                adb_key_release(ADB_KEY_LEFT_CTRL);
                refresh_adb_modifiers();
            }
        }
    }
}

void app_usb_to_adb_init(void)
{
    for (int i = 0; i < APP_MAX_HID; i++) {
        devs[i].active = 0;
        devs[i].protocol = 0;
        devs[i].mods = 0;
        devs[i].buttons = 0;
        for (int k = 0; k < 16; k++) {
            devs[i].keys[k] = 0;
            devs[i].suppressed[k] = 0;
        }
    }
    for (int i = 0; i < 128; i++)
        key_refs[i] = 0;
    activity = 0;
    settings_changed = 0;
    mouse_scale = 1;
    right_click_mode = APP_RIGHT_CLICK_CTRL_LEFT;
    scroll_mode = APP_SCROLL_ARROWS;
    host_configured = 0;
    gamepad_mouse_buttons = 0;
    gamepad_mods = 0;
    for (int i = 0; i < 16; i++)
        gamepad_keys[i] = 0;
    gamepad_last_profile = 0xFF;
    gamepad_prev_dir = 0;
    gamepad_acc_x = 0;
    gamepad_acc_y = 0;
    scroll_pending = 0;
    synth_ctrl = 0;
    synth_click = 0;
    waiting_ctrl_release = 0;
    ctrl_release_seq = 0;
    prefs_menu_close();
    adb_kbd_set_modifiers(0);
    adb_mouse_add(0, 0, 0);
    sync_adb_config();
}

void app_set_mouse_scale(int scale)
{
    if (scale < 1)
        scale = 1;
    if (scale > 16)
        scale = 16;
    mouse_scale = scale;
    sync_adb_config();
}

int app_get_mouse_scale(void)
{
    return mouse_scale;
}

int app_take_settings_changed(void)
{
    if (!settings_changed)
        return 0;
    settings_changed = 0;
    return 1;
}

void app_request_settings_save(void)
{
    settings_changed = 1;
}

void app_set_right_click_mode(uint8_t mode)
{
    if (mode != APP_RIGHT_CLICK_REAL)
        mode = APP_RIGHT_CLICK_CTRL_LEFT;
    right_click_mode = mode;
    adb_device_set_mouse_default_handler(
        mode == APP_RIGHT_CLICK_REAL ? 4 : 1);
    sync_adb_config();

    synth_click = 0;
    waiting_ctrl_release = 0;
    if (synth_ctrl) {
        synth_ctrl = 0;
        adb_key_release(ADB_KEY_LEFT_CTRL);
        refresh_adb_modifiers();
    }
    push_mouse(0, 0);
    app_usb_poll();
}

uint8_t app_right_click_mode(void)
{
    return right_click_mode;
}

void app_set_scroll_mode(uint8_t mode)
{
    if (mode != APP_SCROLL_WHEEL)
        mode = APP_SCROLL_ARROWS;
    scroll_mode = mode;
    scroll_pending = 0;
    sync_adb_config();
}

uint8_t app_get_scroll_mode(void)
{
    return scroll_mode;
}

void app_set_host_configured(uint8_t on)
{
    host_configured = on ? 1 : 0;
    sync_adb_config();
}

uint8_t app_host_configured(void)
{
    return host_configured;
}

/* ---- game controller mapping ------------------------------------------ */

#define APP_PROFILE_ARROWS 0
#define APP_PROFILE_WASD   1

#define GP_DEAD 40

static int gp_mod_bit(uint8_t code)
{
    switch (code) {
    case 0x37: return 0;   /* Command */
    case 0x3A: return 1;   /* Option */
    case 0x38: return 2;   /* Shift */
    case 0x36: return 3;   /* Control */
    default:   return -1;
    }
}

static void gp_set_keys(const uint8_t desired[16])
{
    int mods_changed = 0;
    for (int b = 0; b < 16; b++) {
        uint8_t diff = (uint8_t)(gamepad_keys[b] ^ desired[b]);
        for (int bit = 0; bit < 8; bit++) {
            uint8_t mask = (uint8_t)(1u << bit);
            if (!(diff & mask))
                continue;
            uint8_t code = (uint8_t)(b * 8 + bit);
            int mb = gp_mod_bit(code);
            if (desired[b] & mask) {
                adb_key_press(code);
                if (mb >= 0) {
                    gamepad_mods |= (uint8_t)(1u << mb);
                    mods_changed = 1;
                }
            } else {
                adb_key_release(code);
                if (mb >= 0) {
                    gamepad_mods &= (uint8_t)~(1u << mb);
                    mods_changed = 1;
                }
            }
        }
    }
    for (int b = 0; b < 16; b++)
        gamepad_keys[b] = desired[b];
    if (mods_changed)
        refresh_adb_modifiers();
}

static void gp_release_all(void)
{
    uint8_t zero[16];
    for (int i = 0; i < 16; i++)
        zero[i] = 0;
    gp_set_keys(zero);
    gamepad_mouse_buttons = 0;
    gamepad_prev_dir = 0;
    gamepad_acc_x = 0;
    gamepad_acc_y = 0;
}

static int gp_stick_delta(int v, int scale, int denom, int32_t *acc)
{
    if (v > -GP_DEAD && v < GP_DEAD)
        return 0;
    int m = v > 0 ? v - GP_DEAD : v + GP_DEAD;
    *acc += m * scale;
    int d = *acc / denom;
    *acc -= d * denom;
    return d;
}

static void gp_set_bit(uint8_t bm[16], uint8_t code)
{
    if (code != ADB_KEY_NONE && code < 128)
        bm[code >> 3] |= (uint8_t)(1u << (code & 7));
}

static int gp_has_any_rstick_key(const uint8_t map[GP_KEY_COUNT])
{
    return map[GP_KEY_RSTICK_UP] != GP_PROFILE_KEY_NONE ||
           map[GP_KEY_RSTICK_DOWN] != GP_PROFILE_KEY_NONE ||
           map[GP_KEY_RSTICK_LEFT] != GP_PROFILE_KEY_NONE ||
           map[GP_KEY_RSTICK_RIGHT] != GP_PROFILE_KEY_NONE;
}

void app_on_gamepad_report(uint8_t id, const hid_gamepad_report_t *gp)
{
    if (id >= APP_MAX_HID || !gp)
        return;
    if (!devs[id].active || devs[id].protocol != APP_PROTO_GAMEPAD) {
        app_hid_attached(id, APP_PROTO_GAMEPAD);
        gp_release_all();
    }

    int active_prof = gp_profiles_active();
    if ((uint8_t)active_prof != gamepad_last_profile) {
        gp_release_all();
        gamepad_last_profile = (uint8_t)active_prof;
    }

    int16_t ax = gp->axis[HID_AXIS_X];
    int16_t ay = gp->axis[HID_AXIS_Y];
    int right_x = gp->axis[HID_AXIS_Z];
    int right_y = gp->axis[HID_AXIS_RZ];
    if (gp->axis[HID_AXIS_Z] == 0 && gp->axis[HID_AXIS_RZ] == 0) {
        right_x = gp->axis[HID_AXIS_RX];
        right_y = gp->axis[HID_AXIS_RY];
    }

    int up = 0, down = 0, left = 0, right = 0;
    if (gp->hat >= 0) {
        switch (gp->hat) {
        case 0: up = 1; break;
        case 1: up = 1; right = 1; break;
        case 2: right = 1; break;
        case 3: down = 1; right = 1; break;
        case 4: down = 1; break;
        case 5: down = 1; left = 1; break;
        case 6: left = 1; break;
        case 7: up = 1; left = 1; break;
        default: break;
        }
    }
    if (ay < -GP_DEAD) up = 1;
    if (ay > GP_DEAD) down = 1;
    if (ax < -GP_DEAD) left = 1;
    if (ax > GP_DEAD) right = 1;

    uint8_t dir = (uint8_t)((up ? 1u : 0u) | (right ? 2u : 0u) |
                            (down ? 4u : 0u) | (left ? 8u : 0u));
    uint32_t b = gp->buttons;
    int select = (b & (1u << 8)) != 0;   /* button 9 */

    /* Select + D-pad keeps the existing built-in profile shortcut. */
    if (select && dir != 0) {
        uint8_t newdir = (uint8_t)(dir & ~gamepad_prev_dir);
        int target = -1;
        if (newdir & 1u)
            target = APP_PROFILE_ARROWS;
        else if (newdir & 2u)
            target = APP_PROFILE_WASD;
        else if (newdir & 4u)
            target = APP_PROFILE_WASD;
        else if (newdir & 8u)
            target = APP_PROFILE_ARROWS;
        if (target >= 0 && gp_profiles_set_active(target) == 0) {
            gamepad_last_profile = (uint8_t)target;
            gp_profiles_mark_dirty();
        }
        gp_release_all();
        gamepad_prev_dir = dir;
        push_mouse(0, 0);
        return;
    }

    uint8_t desired[16];
    for (int i = 0; i < 16; i++)
        desired[i] = 0;
    int dx = 0, dy = 0;
    int mouse_btn = 0;

    int l2 = ((b & (1u << 6)) != 0) || gp->axis[HID_AXIS_RX] > 30;
    int r2 = ((b & (1u << 7)) != 0) || gp->axis[HID_AXIS_RY] > 30;

    {
        uint8_t map[GP_KEY_COUNT];
        if (gp_profile_get_keys(active_prof, map) != 0) {
            for (int i = 0; i < GP_KEY_COUNT; i++)
                map[i] = GP_PROFILE_KEY_NONE;
        }
        if (up) gp_set_bit(desired, map[GP_KEY_UP]);
        if (down) gp_set_bit(desired, map[GP_KEY_DOWN]);
        if (left) gp_set_bit(desired, map[GP_KEY_LEFT]);
        if (right) gp_set_bit(desired, map[GP_KEY_RIGHT]);
        if (b & (1u << 0)) gp_set_bit(desired, map[GP_KEY_WEST]);
        if (b & (1u << 1)) gp_set_bit(desired, map[GP_KEY_SOUTH]);
        if (b & (1u << 2)) gp_set_bit(desired, map[GP_KEY_EAST]);
        if (b & (1u << 3)) gp_set_bit(desired, map[GP_KEY_NORTH]);
        if (b & (1u << 4)) gp_set_bit(desired, map[GP_KEY_L1]);
        if (b & (1u << 5)) gp_set_bit(desired, map[GP_KEY_R1]);
        if (l2) gp_set_bit(desired, map[GP_KEY_L2]);
        if (r2) gp_set_bit(desired, map[GP_KEY_R2]);
        if (b & (1u << 8)) gp_set_bit(desired, map[GP_KEY_SELECT]);
        if (b & (1u << 9)) gp_set_bit(desired, map[GP_KEY_START]);
        if (b & (1u << 10)) gp_set_bit(desired, map[GP_KEY_L3]);
        if (b & (1u << 11)) gp_set_bit(desired, map[GP_KEY_R3]);

        if (gp_has_any_rstick_key(map)) {
            if (right_y < -GP_DEAD)
                gp_set_bit(desired, map[GP_KEY_RSTICK_UP]);
            else if (right_y > GP_DEAD)
                gp_set_bit(desired, map[GP_KEY_RSTICK_DOWN]);
            if (right_x < -GP_DEAD)
                gp_set_bit(desired, map[GP_KEY_RSTICK_LEFT]);
            else if (right_x > GP_DEAD)
                gp_set_bit(desired, map[GP_KEY_RSTICK_RIGHT]);
        } else {
            int scale = mouse_scale;
            dx = gp_stick_delta(right_x, scale, l2 ? 192 : 48,
                                &gamepad_acc_x);
            dy = gp_stick_delta(right_y, scale, l2 ? 192 : 48,
                                &gamepad_acc_y);
        }
    }

    gp_set_keys(desired);
    gamepad_mouse_buttons = (uint8_t)(mouse_btn ? 1u : 0u);
    push_mouse(dx, dy);
    app_usb_poll();
    gamepad_prev_dir = dir;
}

void app_hid_attached(uint8_t id, uint8_t protocol)
{
    if (id >= APP_MAX_HID)
        return;
    devs[id].active = 1;
    devs[id].protocol = protocol;
    devs[id].mods = 0;
    devs[id].buttons = 0;
    if (protocol == APP_PROTO_GAMEPAD) {
        gp_release_all();
        push_mouse(0, 0);
    }
    for (int k = 0; k < 16; k++) {
        devs[id].keys[k] = 0;
        devs[id].suppressed[k] = 0;
    }
}

void app_hid_detached(uint8_t id)
{
    if (id >= APP_MAX_HID || !devs[id].active)
        return;

    uint8_t old_comb = combined_mods();

    if (devs[id].protocol == APP_PROTO_KEYBOARD) {
        for (int b = 0; b < 16; b++) {
            for (int bit = 0; bit < 8; bit++) {
                uint8_t mask = (uint8_t)(1u << bit);
                if ((devs[id].keys[b] & mask) &&
                    !(devs[id].suppressed[b] & mask)) {
                    uint8_t code =
                        keymap_usb_to_adb((uint8_t)(b * 8 + bit));
                    adb_key_release(code);
                }
            }
            devs[id].keys[b] = 0;
            devs[id].suppressed[b] = 0;
        }
        devs[id].mods = 0;
        devs[id].active = 0;
        uint8_t new_comb = combined_mods();
        update_modifiers(old_comb, new_comb);
    } else if (devs[id].protocol == APP_PROTO_GAMEPAD) {
        gp_release_all();
        devs[id].active = 0;
        push_mouse(0, 0);
        app_usb_poll();
    } else {
        devs[id].buttons = 0;
        devs[id].active = 0;
        push_mouse(0, 0);
        app_usb_poll();
    }
}

void app_on_keyboard_report(uint8_t id, uint8_t mods, const uint8_t *keys)
{
    uint8_t bitmap[16];
    for (int i = 0; i < 16; i++)
        bitmap[i] = 0;
    for (int i = 0; i < 6; i++) {
        uint8_t k = keys[i];
        if (k != 0 && k < 128)
            bitmap[k >> 3] |= (uint8_t)(1u << (k & 7));
    }
    app_on_keyboard_bitmap(id, mods, bitmap);
}

void app_on_keyboard_bitmap(uint8_t id, uint8_t mods,
                            const uint8_t keys_bitmap[16])
{
    if (id >= APP_MAX_HID)
        return;
    if (!devs[id].active || devs[id].protocol != APP_PROTO_KEYBOARD)
        app_hid_attached(id, APP_PROTO_KEYBOARD);

    int changed = (devs[id].mods != mods);
    if (!changed) {
        for (int b = 0; b < 16; b++) {
            if (devs[id].keys[b] != keys_bitmap[b]) {
                changed = 1;
                break;
            }
        }
    }

    uint8_t old_comb = combined_mods();
    devs[id].mods = mods;
    uint8_t new_comb = combined_mods();

    uint8_t new_supp[16];
    /* Released keys first (skip keys that were intercepted by a hotkey). */
    for (int b = 0; b < 16; b++) {
        uint8_t released = (uint8_t)(devs[id].keys[b] & ~keys_bitmap[b]);
        new_supp[b] = (uint8_t)(devs[id].suppressed[b] & keys_bitmap[b]);
        for (int bit = 0; bit < 8; bit++) {
            uint8_t mask = (uint8_t)(1u << bit);
            if ((released & mask) && !(devs[id].suppressed[b] & mask)) {
                uint8_t usage = (uint8_t)(b * 8 + bit);
                adb_key_release(keymap_usb_to_adb(usage));
            }
        }
    }

    for (int b = 0; b < 16; b++) {
        uint8_t pressed = (uint8_t)(keys_bitmap[b] & ~devs[id].keys[b]);
        for (int bit = 0; bit < 8; bit++) {
            uint8_t mask = (uint8_t)(1u << bit);
            if (!(pressed & mask))
                continue;
            uint8_t usage = (uint8_t)(b * 8 + bit);
            if (prefs_menu_active()) {
                prefs_menu_key(new_comb, usage);
                new_supp[b] |= mask;
            } else if (handle_hotkey(new_comb, usage)) {
                new_supp[b] |= mask;
            } else {
                adb_key_press(keymap_usb_to_adb(usage));
            }
        }
    }
    for (int b = 0; b < 16; b++) {
        devs[id].keys[b] = keys_bitmap[b];
        devs[id].suppressed[b] = new_supp[b];
    }

    update_modifiers(old_comb, new_comb);
    if (changed)
        activity = 1;
}
void app_on_mouse_report(uint8_t id, uint8_t buttons, int dx, int dy,
                         int wheel)
{
    if (id >= APP_MAX_HID)
        return;
    if (!devs[id].active || devs[id].protocol != APP_PROTO_MOUSE) {
        devs[id].active = 1;
        devs[id].protocol = APP_PROTO_MOUSE;
        devs[id].buttons = 0;
    }
    int changed = ((devs[id].buttons != (buttons & 0x0Fu)) ||
                   dx != 0 || dy != 0 || wheel != 0);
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

    if (wheel != 0 && !prefs_menu_active()) {
        if (scroll_mode == APP_SCROLL_ARROWS) {
            int32_t next = scroll_pending + wheel;
            if (next > 1000)
                next = 1000;
            if (next < -1000)
                next = -1000;
            scroll_pending = next;
        } else {
            adb_mouse_add_wheel(wheel);
        }
    }

    push_mouse((int)sdx, (int)sdy);
    app_usb_poll();
    if (changed)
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
