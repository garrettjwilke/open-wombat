/* Host-compiled tests for app-level mouse mapping and right-click modes. */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "adb/adb_device.h"
#include "adb/adb_hal.h"
#include "app/keymap.h"
#include "app/usb_to_adb.h"

/* Host stub for the prefs-menu pacing clock. */
uint32_t time_us(void)
{
    static uint32_t now;
    now += 1000u;
    return now;
}

static uint8_t q_cmd;
static int q_cmd_valid;
static uint8_t q_data[8];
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
    for (int i = 0; i < dlen && i < 8; i++)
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

    /* Default mode, step 1: USB right down queues Ctrl press but must not
     * click until the host has drained the keyboard event. */
    app_on_mouse_report(0, 0x02, 0, 0, 0);
    assert(run_cmd(0x3C, 0, 0) == 2);         /* mouse still released */
    assert(reply[0] == 0x80 && reply[1] == 0x00);
    assert(run_cmd(0x2C, 0, 0) == 2);         /* Ctrl press event 0x36 */
    assert(reply[0] == 0x36);
    assert(run_cmd(0x2E, 0, 0) == 2);         /* keyboard reg2: Ctrl active */
    assert((reply[0] & 0x08) == 0);

    /* Step 2: Ctrl event delivered -> app poll presses the left button. */
    app_usb_poll();
    assert(run_cmd(0x3C, 0, 0) == 2);
    assert(reply[0] == 0x00 && reply[1] == 0x00);   /* left pressed */

    /* Step 3: right up releases the mouse button first; Ctrl stays until the
     * mouse release has been served to the host. */
    app_on_mouse_report(0, 0x00, 0, 0, 0);
    assert(run_cmd(0x3C, 0, 0) == 2);
    assert(reply[0] == 0x80 && reply[1] == 0x00);   /* mouse released */
    assert(run_cmd(0x2C, 0, 0) == -1);              /* Ctrl still held */
    app_usb_poll();                                 /* mouse release seen */
    assert(run_cmd(0x2C, 0, 0) == 2);
    assert(reply[0] == 0xB6);                       /* Ctrl release event */
    assert(run_cmd(0x2E, 0, 0) == 2);
    assert((reply[0] & 0x08) != 0);                 /* Ctrl inactive again */

    /* A normal left click must not synthesize Ctrl. */
    app_on_mouse_report(0, 0x01, 0, 0, 0);
    assert(run_cmd(0x3C, 0, 0) == 2);
    assert(reply[0] == 0x00 && reply[1] == 0x00);
    assert(run_cmd(0x2C, 0, 0) == -1);        /* no key event queued */
    app_on_mouse_report(0, 0x00, 0, 0, 0);
    assert(run_cmd(0x3C, 0, 0) == 2);
    assert(reply[0] == 0x80);

    /* Real-right mode: handler ID 4, extended 3-byte report, no Ctrl. */
    app_set_right_click_mode(APP_RIGHT_CLICK_REAL);
    assert(app_right_click_mode() == APP_RIGHT_CLICK_REAL);
    assert(run_cmd(0x3F, 0, 0) == 2);         /* mouse Talk reg3 */
    assert(reply[0] == 0x63 && reply[1] == 0x04);
    app_on_mouse_report(0, 0x02, 0, 0, 0);
    assert(run_cmd(0x3C, 0, 0) == 3);
    assert(reply[0] == 0x80 && reply[1] == 0x00 && reply[2] == 0x88);
    assert(run_cmd(0x2C, 0, 0) == -1);        /* no synthetic Ctrl */
    app_on_mouse_report(0, 0x00, 0, 0, 0);
    assert(run_cmd(0x3C, 0, 0) == 3);
    assert(reply[0] == 0x80 && reply[1] == 0x80 && reply[2] == 0x88);

    /* Switch back: handler 1 and ordered Ctrl+left click again. */
    app_set_right_click_mode(APP_RIGHT_CLICK_CTRL_LEFT);
    assert(run_cmd(0x3F, 0, 0) == 2);
    assert(reply[1] == 0x01);
    app_on_mouse_report(0, 0x02, 0, 0, 0);
    assert(run_cmd(0x2C, 0, 0) == 2 && reply[0] == 0x36);
    app_usb_poll();
    assert(run_cmd(0x3C, 0, 0) == 2 && reply[0] == 0x00);
    app_on_mouse_report(0, 0x00, 0, 0, 0);
    assert(run_cmd(0x3C, 0, 0) == 2 && reply[0] == 0x80);
    app_usb_poll();
    assert(run_cmd(0x2C, 0, 0) == 2 && reply[0] == 0xB6);

    /* Default scroll mode: wheel ticks become ADB Up/Down arrow taps. */
    while (run_cmd(0x2C, 0, 0) != -1) {
    }
    app_set_scroll_mode(APP_SCROLL_ARROWS);
    assert(app_get_scroll_mode() == APP_SCROLL_ARROWS);
    app_on_mouse_report(0, 0, 0, 0, 1);
    assert(run_cmd(0x2C, 0, 0) == 2);
    assert(reply[0] == ADB_KEY_UP && reply[1] == (0x80 | ADB_KEY_UP));
    app_on_mouse_report(0, 0, 0, 0, -1);
    assert(run_cmd(0x2C, 0, 0) == 2);
    assert(reply[0] == ADB_KEY_DOWN && reply[1] == (0x80 | ADB_KEY_DOWN));

    /* More ticks than the keyboard event queue holds must all be delivered
     * as complete press+release pairs, refilled by app_usb_poll(). */
    app_on_mouse_report(0, 0, 0, 0, 10);
    int events = 0;
    for (int i = 0; i < 100 && events < 20; i++) {
        app_usb_poll();
        int n = run_cmd(0x2C, 0, 0);
        if (n != 2)
            break;
        for (int j = 0; j < 2; j++) {
            uint8_t e = reply[j];
            if (e == 0xFF)
                continue;
            uint8_t want = (events & 1) ? (uint8_t)(0x80 | ADB_KEY_UP)
                                        : (uint8_t)ADB_KEY_UP;
            assert(e == want);
            events++;
        }
    }
    assert(events == 20);
    assert(run_cmd(0x2C, 0, 0) == -1);

    /* True wheel mode: no arrow events, wheel only on handler 0x77. */
    app_set_scroll_mode(APP_SCROLL_WHEEL);
    assert(app_get_scroll_mode() == APP_SCROLL_WHEEL);
    app_on_mouse_report(0, 0, 0, 0, 3);
    assert(run_cmd(0x2C, 0, 0) == -1);
    assert(run_cmd(0x3C, 0, 0) == 2);        /* standard handler: 2 bytes */

    {
        uint8_t d[2] = {0x63, 0x77};
        assert(run_cmd(0x3B, d, 2) == -1);
    }
    assert(run_cmd(0x3F, 0, 0) == 2 && reply[1] == 0x77);
    app_on_mouse_report(0, 0, 0, 0, 3);
    assert(run_cmd(0x2C, 0, 0) == -1);
    assert(run_cmd(0x3C, 0, 0) == 4);
    assert(reply[0] == 0x80 && reply[1] == 0x80 && reply[2] == 0x88 &&
           reply[3] == 0x03);

    /* Host GUI configuration through reg2 syncs app settings. */
    app_set_host_configured(1);
    app_on_mouse_report(0, 0, 0, 0, 2);
    assert(run_cmd(0x3E, 0, 0) == 2);
    assert(reply[0] == 0x26 && reply[1] == 1);  /* proto2, wheel|host_cfg, 1x */
    {
        uint8_t cfg[2] = {0x17, 4};  /* real-right, wheel, host-cfg, 4x */
        assert(run_cmd(0x3A, cfg, 2) == -1);
    }
    uint8_t nrc = 9, nms = 9, nsm = 9, nhc = 9;
    assert(adb_device_take_mouse_config(&nrc, &nms, &nsm, &nhc) == 1);
    assert(nrc == 1 && nms == 4 && nsm == 1 && nhc == 1);
    app_set_right_click_mode(nrc);
    app_set_mouse_scale(nms);
    app_set_scroll_mode(nsm);
    app_set_host_configured(nhc);
    assert(app_right_click_mode() == APP_RIGHT_CLICK_REAL);
    assert(app_get_mouse_scale() == 4);
    assert(app_get_scroll_mode() == APP_SCROLL_WHEEL);
    assert(app_host_configured() == 1);
    assert(run_cmd(0x3E, 0, 0) == 2 && reply[0] == 0x27 && reply[1] == 4);

    /* Changing right-click mode must not clobber a host-selected wheel
     * handler; an ADB reset still restores the mode default. */
    app_set_right_click_mode(APP_RIGHT_CLICK_REAL);
    assert(run_cmd(0x3F, 0, 0) == 2 && reply[1] == 0x77);

    puts("USB->ADB mapping tests passed");
    return 0;
}
