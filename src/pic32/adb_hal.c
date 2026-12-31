/*
 * Real-hardware ADB transport (bit-banged on RA1).
 *
 * M1 is emulator-first: the emulator replaces these functions with stubs so
 * the protocol engine can be exercised without bus timing. The bit-bang
 * implementation using RA1 (long low ~65 us for 0, short low ~35 us for 1,
 * 100 us bit cells, with interrupts disabled during critical timing) lands
 * with the hardware bring-up in M2.
 */

#include "adb/adb_hal.h"

void adb_hal_init(void)
{
}

int adb_hal_recv_command(uint8_t *cmd)
{
    (void)cmd;
    return 0;
}

int adb_hal_recv_data(uint8_t *buf, int len)
{
    (void)buf;
    (void)len;
    return 0;
}

void adb_hal_send_data(const uint8_t *buf, int len)
{
    (void)buf;
    (void)len;
}
