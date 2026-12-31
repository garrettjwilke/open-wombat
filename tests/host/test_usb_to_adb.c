/* Host-compiled tests for app-level mouse mapping and right-click modes. */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "adb/adb_device.h"
#include "adb/adb_hal.h"
#include "app/usb_to_adb.h"

static uint8_t q_cmd;
static int q_cmd_valid;
static uint8_t q_data[4];
static int q_data_len;
static uint8_t reply[8];
static int reply_len;

void adb_hal_init(void) {}

int adb_hal_recv_command(uint8_t *cmd)
{
    if (!q_cmd_valid)
        return 0;
    *cmd = q_cmd;
    q_cmd_valid = 0;
    return 1;
}

int adb_hal_recv_data(uint8_t *buf, int len)
{
    for (int i = 0; i < len; i++)
        buf[i] = i < q_data_len ? q_data[i] : 0;
    return len;
}

void adb_hal_send_data(const uint8_t *buf, int len)
{
    if (len > (int)sizeof(reply))
        len = sizeof(reply);
    for (int i = 0; i < len; i++)
        reply[i] = buf[i];
    reply_len = len;
}

static int run_cmd(uint8_t cmd, const uint8_t *data, int dlen)
{
    reply_len = -1;
    q_cmd = cmd;
    q_cmd_valid = 1;
    q_data_len = dlen;
    for (int i = 0; i < dlen && i < 4; i++)
        q_data[i] = data[i];
    adb_device_poll();
    return reply_len;
}

int main(void)
{
    adb_device_init();
    app_usb_to_adb_init();
    app_set_right_click_mode(APP_RIGHT_CLICK_CTRL_LEFT);
    app_hid_attached(0, APP_PROTO_MOUSE);
    assert(app_right_click_mode() == APP_RIGHT_CLICK_CTRL_LEFT);

    /* Default mode: right button -> Control press + left mouse click. */
    app_on_mouse_report(0, 0x02, 0, 0);       /* USB right button down */
    assert(run_cmd(0x3C, 0, 0) == 2);         /* mouse reg0: left pressed */
    assert(reply[0] == 0x00 && reply[1] == 0x00);
    assert(run_cmd(0x2C, 0, 0) == 2);         /* Ctrl press event 0x36 */
    assert(reply[0] == 0x36);
    assert(run_cmd(0x2E, 0, 0) == 2);         /* keyboard reg2: Ctrl active */
    assert((reply[0] & 0x08) == 0);

    app_on_mouse_report(0, 0x00, 0, 0);       /* right button up */
    assert(run_cmd(0x3C, 0, 0) == 2);
    assert(reply[0] == 0x80 && reply[1] == 0x00); /* left released */
    assert(run_cmd(0x2C, 0, 0) == 2);         /* Ctrl release event 0xB6 */
    assert(reply[0] == 0xB6);
    assert(run_cmd(0x2E, 0, 0) == 2);
    assert((reply[0] & 0x08) != 0);           /* Ctrl inactive again */

    /* A normal left click must not synthesize Ctrl. */
    app_on_mouse_report(0, 0x01, 0, 0);
    assert(run_cmd(0x3C, 0, 0) == 2);
    assert(reply[0] == 0x00 && reply[1] == 0x00);
    assert(run_cmd(0x2C, 0, 0) == -1);        /* no key event queued */
    app_on_mouse_report(0, 0x00, 0, 0);
    assert(run_cmd(0x3C, 0, 0) == 2);
    assert(reply[0] == 0x80);

    /* Real-right mode: handler ID 4, extended 3-byte report, no Ctrl. */
    app_set_right_click_mode(APP_RIGHT_CLICK_REAL);
    assert(app_right_click_mode() == APP_RIGHT_CLICK_REAL);
    assert(run_cmd(0x3F, 0, 0) == 2);         /* mouse Talk reg3 */
    assert(reply[0] == 0x63 && reply[1] == 0x04);
    app_on_mouse_report(0, 0x02, 0, 0);
    assert(run_cmd(0x3C, 0, 0) == 3);
    assert(reply[0] == 0x80 && reply[1] == 0x00 && reply[2] == 0x88);
    assert(run_cmd(0x2C, 0, 0) == -1);        /* no synthetic Ctrl */
    app_on_mouse_report(0, 0x00, 0, 0);
    assert(run_cmd(0x3C, 0, 0) == 3);
    assert(reply[0] == 0x80 && reply[1] == 0x80 && reply[2] == 0x88);

    /* Switch back: handler 1 and standard 2-byte right-click-as-ctrl. */
    app_set_right_click_mode(APP_RIGHT_CLICK_CTRL_LEFT);
    assert(run_cmd(0x3F, 0, 0) == 2);
    assert(reply[1] == 0x01);
    app_on_mouse_report(0, 0x02, 0, 0);
    assert(run_cmd(0x3C, 0, 0) == 2);
    assert(reply[0] == 0x00);

    puts("USB->ADB mapping tests passed");
    return 0;
}
