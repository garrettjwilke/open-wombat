/*
 * Typed preferences menu for open-wombat.
 *
 * Menu text uses only unshifted characters (lowercase letters, digits, space,
 * newline, and a few punctuation marks) so it can be typed with plain ADB
 * key press/release pairs, without synthetic Shift state. Text is queued a
 * character at a time through the same atomic tap helper used by arrow-key
 * scrolling, so it never overflows or splits a press/release pair.
 */

#include <stdint.h>

#include "adb/adb_device.h"
#include "app/keymap.h"
#include "app/prefs_menu.h"
#include "app/settings.h"
#include "app/usb_to_adb.h"
#include "app/version.h"
#include "pic32/time.h"

#define MENU_TEXT_MAX 256
/* Classic Mac OS has a small keyboard event queue and drops events if text is
 * injected at full ADB autopoll speed. Pace one character at a time, waiting
 * for the previous press+release to be delivered and 70 ms before the next
 * (the same conservative spacing the stock Wombat uses for typed output). */
#define MENU_CHAR_DELAY_US 70000u

enum {
    MENU_IDLE = 0,
    MENU_WAIT_MODS,   /* wait for Ctrl+Alt+Shift+P modifiers to be released */
    MENU_TYPING,      /* feed characters into the ADB keyboard queue */
    MENU_READY,       /* text delivered; accept 1/2/3/0/Return/Esc */
};

static uint8_t menu_active;
static uint8_t menu_state;
static settings_t menu_edit;
static settings_t menu_orig;
static char menu_text[MENU_TEXT_MAX];
static uint16_t menu_len;
static uint16_t menu_pos;
static uint32_t next_char_us;

static void put_ch(char c)
{
    if (menu_len + 1 < MENU_TEXT_MAX)
        menu_text[menu_len++] = c;
}

static void put_str(const char *s)
{
    while (*s)
        put_ch(*s++);
}

static void put_int(int v)
{
    char tmp[8];
    int n = 0;

    if (v < 0) {
        put_ch('-');
        v = -v;
    }
    if (v == 0) {
        put_ch('0');
        return;
    }
    while (v > 0 && n < (int)sizeof(tmp)) {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    }
    while (n > 0)
        put_ch(tmp[--n]);
}

static void apply_settings(const settings_t *s)
{
    app_set_right_click_mode(s->right_click_mode);
    app_set_mouse_scale(s->mouse_scale);
    app_set_scroll_mode(s->scroll_mode);
    app_set_host_configured(s->host_configured);
}

static void build_menu_text(void)
{
    menu_len = 0;
    put_str("open-wombat ");
    put_str(OPEN_WOMBAT_VERSION);
    put_str(" preferences\n");
    put_str("1 right button is ");
    put_str(menu_edit.right_click_mode == APP_RIGHT_CLICK_REAL ?
            "real right button" : "ctrl left click");
    put_str("\n2 mouse speed is ");
    put_int(menu_edit.mouse_scale);
    put_str("x\n");
    put_str("3 scroll wheel is ");
    put_str(menu_edit.scroll_mode == APP_SCROLL_WHEEL ?
            "true wheel" : "arrow keys");
    put_str("\n0 restore defaults\n");
    put_str("123 change, return save, esc cancel\n");
}

static uint8_t char_to_adb(char c)
{
    static const uint8_t letters[26] = {
        0x00, 0x0B, 0x08, 0x02, 0x0E, 0x03, 0x05, 0x04, 0x22,
        0x26, 0x28, 0x25, 0x2E, 0x2D, 0x1F, 0x23, 0x0C, 0x0F,
        0x01, 0x11, 0x20, 0x09, 0x0D, 0x07, 0x10, 0x06,
    };
    static const uint8_t digits[10] = {
        0x1D, 0x12, 0x13, 0x14, 0x15,
        0x17, 0x16, 0x1A, 0x1C, 0x19,
    };

    if (c >= 'a' && c <= 'z')
        return letters[c - 'a'];
    if (c >= '0' && c <= '9')
        return digits[c - '0'];
    switch (c) {
    case ' ':  return 0x31;
    case '\n': return 0x24;   /* Return */
    case '.':  return 0x2F;
    case ',':  return 0x2B;
    case '-':  return 0x1B;
    case '=':  return 0x18;
    case '/':  return 0x2C;
    case ';':  return 0x29;
    case '\'': return 0x27;
    case '[':  return 0x21;
    case ']':  return 0x1E;
    case '\\': return 0x2A;
    case '`':  return 0x32;
    default:   return ADB_KEY_NONE;
    }
}

static uint8_t next_scale(uint8_t s)
{
    if (s < 2)
        return 2;
    if (s < 4)
        return 4;
    if (s < 8)
        return 8;
    return 1;
}

static void rebuild(void)
{
    build_menu_text();
    menu_pos = 0;
    next_char_us = time_us();
    menu_state = MENU_TYPING;
}

void prefs_menu_open(void)
{
    menu_orig.right_click_mode = app_right_click_mode();
    menu_orig.mouse_scale = (uint8_t)app_get_mouse_scale();
    menu_orig.scroll_mode = app_get_scroll_mode();
    menu_orig.host_configured = app_host_configured();
    menu_edit = menu_orig;
    build_menu_text();
    menu_pos = 0;
    menu_active = 1;
    menu_state = MENU_WAIT_MODS;
}

void prefs_menu_close(void)
{
    menu_active = 0;
    menu_state = MENU_IDLE;
    menu_pos = 0;
}

int prefs_menu_active(void)
{
    return menu_active;
}

void prefs_menu_poll(uint8_t mods)
{
    if (!menu_active)
        return;
    if (menu_state == MENU_WAIT_MODS) {
        if (mods != 0 || adb_kbd_events_pending() != 0)
            return;
        menu_state = MENU_TYPING;
        menu_pos = 0;
        next_char_us = time_us();
    }
    if (menu_state == MENU_TYPING) {
        if (adb_kbd_events_pending() != 0)
            return;
        uint32_t now = time_us();
        if ((int32_t)(now - next_char_us) < 0)
            return;
        if (menu_pos < menu_len) {
            uint8_t code = char_to_adb(menu_text[menu_pos]);
            menu_pos++;
            if (code != ADB_KEY_NONE) {
                (void)adb_kbd_queue_tap(code);
                next_char_us = now + MENU_CHAR_DELAY_US;
            }
        } else {
            menu_state = MENU_READY;
        }
    }
}

void prefs_menu_key(uint8_t mods, uint8_t usage)
{
    if (!menu_active || menu_state != MENU_READY || mods != 0)
        return;

    switch (usage) {
    case 0x1E:  /* 1 */
        menu_edit.right_click_mode =
            (menu_edit.right_click_mode == APP_RIGHT_CLICK_CTRL_LEFT) ?
            APP_RIGHT_CLICK_REAL : APP_RIGHT_CLICK_CTRL_LEFT;
        apply_settings(&menu_edit);
        rebuild();
        break;
    case 0x1F:  /* 2 */
        menu_edit.mouse_scale = next_scale(menu_edit.mouse_scale);
        apply_settings(&menu_edit);
        rebuild();
        break;
    case 0x20:  /* 3 */
        menu_edit.scroll_mode =
            (menu_edit.scroll_mode == APP_SCROLL_ARROWS) ?
            APP_SCROLL_WHEEL : APP_SCROLL_ARROWS;
        apply_settings(&menu_edit);
        rebuild();
        break;
    case 0x27:  /* 0 */
        menu_edit.right_click_mode = SETTINGS_DEFAULT_RIGHT_CLICK_MODE;
        menu_edit.mouse_scale = SETTINGS_DEFAULT_MOUSE_SCALE;
        menu_edit.scroll_mode = SETTINGS_DEFAULT_SCROLL_MODE;
        menu_edit.host_configured = SETTINGS_DEFAULT_HOST_CONFIGURED;
        apply_settings(&menu_edit);
        rebuild();
        break;
    case 0x59:  /* keypad 1 */
        menu_edit.right_click_mode =
            (menu_edit.right_click_mode == APP_RIGHT_CLICK_CTRL_LEFT) ?
            APP_RIGHT_CLICK_REAL : APP_RIGHT_CLICK_CTRL_LEFT;
        apply_settings(&menu_edit);
        rebuild();
        break;
    case 0x5A:  /* keypad 2 */
        menu_edit.mouse_scale = next_scale(menu_edit.mouse_scale);
        apply_settings(&menu_edit);
        rebuild();
        break;
    case 0x5B:  /* keypad 3 */
        menu_edit.scroll_mode =
            (menu_edit.scroll_mode == APP_SCROLL_ARROWS) ?
            APP_SCROLL_WHEEL : APP_SCROLL_ARROWS;
        apply_settings(&menu_edit);
        rebuild();
        break;
    case 0x62:  /* keypad 0 */
        menu_edit.right_click_mode = SETTINGS_DEFAULT_RIGHT_CLICK_MODE;
        menu_edit.mouse_scale = SETTINGS_DEFAULT_MOUSE_SCALE;
        menu_edit.scroll_mode = SETTINGS_DEFAULT_SCROLL_MODE;
        menu_edit.host_configured = SETTINGS_DEFAULT_HOST_CONFIGURED;
        apply_settings(&menu_edit);
        rebuild();
        break;
    case 0x28:  /* Return */
    case 0x58:  /* keypad Enter */
        apply_settings(&menu_edit);
        app_request_settings_save();
        prefs_menu_close();
        break;
    case 0x29:  /* Escape */
        apply_settings(&menu_orig);
        prefs_menu_close();
        break;
    default:
        break;
    }
}
