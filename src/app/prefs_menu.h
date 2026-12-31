#ifndef APP_PREFS_MENU_H
#define APP_PREFS_MENU_H

#include <stdint.h>

/* Typed-out preferences menu (Ctrl+Alt+Shift+P).
 *
 * The menu text is sent to the host as synthetic ADB keyboard events, so an
 * open text editor (SimpleText, TeachText, etc.) displays the current values.
 * While active, normal USB keyboard input is intercepted:
 *   1 = cycle right-click mode
 *   2 = cycle mouse speed
 *   3 = cycle scroll-wheel mode
 *   0 = restore defaults (preview only until Return)
 *   Return / keypad Enter = save and exit
 *   Escape = cancel (restore values from when the menu opened) and exit
 */
void prefs_menu_open(void);
void prefs_menu_close(void);
int prefs_menu_active(void);

/* Advance the typed text (call from the main loop). mods is the combined USB
 * modifier byte, used to wait for the opening hotkey modifiers to release. */
void prefs_menu_poll(uint8_t mods);

/* Handle a newly pressed USB HID usage while the menu is active. */
void prefs_menu_key(uint8_t mods, uint8_t usage);

#endif
