#ifndef ADB_DEVICE_H
#define ADB_DEVICE_H

#include <stdint.h>

void adb_device_init(void);
void adb_device_reset(void);

/* Queue keyboard events (code with bit7 = release). Two events per Talk 0. */
void adb_kbd_push_event(uint8_t event);
/* Queue a synthetic press+release pair if there is room for both events.
 * Returns 1 if queued, 0 if the queue lacks space (no partial tap). */
int adb_kbd_queue_tap(uint8_t keycode);
void adb_kbd_set_modifiers(uint8_t active_mask);
int adb_kbd_caps_led_on(void);

/* Accumulate mouse movement and buttons:
 * bit0 left, bit1 right, bit2 middle, bit3 fourth (0 = pressed). */
void adb_mouse_add(int dx, int dy, uint8_t buttons);

/* Open-wombat wheel extension: private handler ID 0x77. When the host has
 * selected this handler, register 0 returns the 3 extended-mouse bytes plus
 * byte 3 = signed wheel delta (positive = up/away). Wheel deltas are dropped
 * for standard/extended handlers so they cannot strand SRQ. */
#define ADB_MOUSE_HANDLER_WHEEL 0x77u
void adb_mouse_add_wheel(int dz);

/* Default ADB handler ID for the mouse (1 = standard 2-byte, 4 = extended
 * 3-byte with right/middle/fourth buttons). Applied on resets too. */
void adb_device_set_mouse_default_handler(uint8_t handler);

/* Handle at most one host command from the HAL. Call from the main loop. */
void adb_device_poll(void);

/* Progress counters used to order synthetic Ctrl+click on the bus. */
int adb_kbd_events_pending(void);
int adb_mouse_talk_seq(void);

/* True if a device has register-0 data that this command will not service,
 * so the HAL should assert SRQ during the command stop bit. */
int adb_device_srq_wanted(uint8_t cmd);

/* Introspection for tests/diagnostics. */
uint8_t adb_kbd_addr(void);
uint8_t adb_mouse_addr(void);

#endif
