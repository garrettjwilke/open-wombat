/* Host-compiled unit checks for pure ADB device logic (SRQ decision). */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "adb/adb_device.h"
#include "adb/adb_hal.h"

void adb_hal_init(void) {}
int adb_hal_recv_command(uint8_t *cmd) { (void)cmd; return 0; }
int adb_hal_recv_data(uint8_t *buf, int len) { (void)buf; (void)len; return 0; }
void adb_hal_send_data(const uint8_t *buf, int len) { (void)buf; (void)len; }

int main(void)
{
    adb_device_init();

    /* Idle: no SRQ. */
    assert(adb_device_srq_wanted(0x3C) == 0);
    assert(adb_device_srq_wanted(0x2C) == 0);

    /* Keyboard event pending: assert SRQ when the host talks to mouse or
     * sends anything other than keyboard Talk reg0. */
    adb_kbd_push_event(0x00);
    assert(adb_device_srq_wanted(0x3C) == 1);   /* mouse Talk reg0 */
    assert(adb_device_srq_wanted(0x2C) == 0);   /* will be served */
    assert(adb_device_srq_wanted(0x2F) == 1);   /* keyboard Talk reg3 */
    assert(adb_device_srq_wanted(0x2B) == 1);   /* keyboard Listen reg3 */
    assert(adb_device_srq_wanted(0x00) == 0);   /* SendReset */

    /* Mouse movement pending likewise. */
    adb_device_reset();
    adb_mouse_add(1, 0, 0);
    assert(adb_device_srq_wanted(0x2C) == 1);
    assert(adb_device_srq_wanted(0x3C) == 0);

    /* Zero movement/same buttons does not make the mouse dirty. */
    adb_device_reset();
    adb_mouse_add(0, 0, 0);
    assert(adb_device_srq_wanted(0x2C) == 0);

    /* Button changes count as data. */
    adb_device_reset();
    adb_mouse_add(0, 0, 1);
    assert(adb_device_srq_wanted(0x2C) == 1);

    puts("ADB unit tests passed");
    return 0;
}
