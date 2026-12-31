/*
 * ADB bus transport interface.
 *
 * The protocol engine in adb_device.c works on whole command/data bytes.
 * The real implementation (src/pic32/adb_hal.c) bit-bangs RA1 with the ADB
 * timing; the emulator can replace these functions at link/run time.
 */

#ifndef ADB_HAL_H
#define ADB_HAL_H

#include <stdint.h>

void adb_hal_init(void);

/* Returns 1 and stores a host command byte, or 0 if no command is pending. */
int adb_hal_recv_command(uint8_t *cmd);

/* Receive len payload bytes of a Listen command. Returns bytes received. */
int adb_hal_recv_data(uint8_t *buf, int len);

/* Send a Talk reply (start bit + len bytes + stop bit). */
void adb_hal_send_data(const uint8_t *buf, int len);

#endif
