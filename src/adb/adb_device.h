#ifndef ADB_DEVICE_H
#define ADB_DEVICE_H

#include <stdint.h>

void adb_device_init(void);
void adb_device_reset(void);

/* Queue keyboard events (code with bit7 = release). Two events per Talk 0. */
void adb_kbd_push_event(uint8_t event);
void adb_kbd_set_modifiers(uint8_t active_mask);
int adb_kbd_caps_led_on(void);

/* Accumulate mouse movement and buttons (bit0 = left pressed). */
void adb_mouse_add(int dx, int dy, uint8_t buttons);

/* Handle at most one host command from the HAL. Call from the main loop. */
void adb_device_poll(void);

/* True if a device has register-0 data that this command will not service,
 * so the HAL should assert SRQ during the command stop bit. */
int adb_device_srq_wanted(uint8_t cmd);

/* Introspection for tests/diagnostics. */
uint8_t adb_kbd_addr(void);
uint8_t adb_mouse_addr(void);

#endif
