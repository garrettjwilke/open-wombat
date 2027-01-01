/* Host-compiled unit checks for ADB device logic: SRQ, standard/extended mouse. */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "adb/adb_device.h"
#include "adb/adb_hal.h"
#include "app/gamepad_profiles.h"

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

    /* Standard mouse protocol (handler 1): 2-byte register 0, left button. */
    adb_device_reset();
    adb_mouse_add(10, -5, 0x01);
    assert(run_cmd(0x3C, 0, 0) == 2);
    assert(reply[0] == 0x7B && reply[1] == 0x0A);   /* left down, y=-5, x=10 */

    /* Switch mouse handler to 4 (Extended Mouse Protocol) via Listen reg3. */
    {
        uint8_t d[2] = {0x63, 0x04};
        assert(run_cmd(0x3B, d, 2) == -1);
    }
    /* Left+right pressed, dx=+5, dy=+3 -> 3-byte extended report. */
    adb_mouse_add(5, 3, 0x03);
    assert(run_cmd(0x3C, 0, 0) == 3);
    assert(reply[0] == 0x03);   /* left down, y low */
    assert(reply[1] == 0x05);   /* right down, x low */
    assert(reply[2] == 0x88);   /* middle/fourth up, high bits 0 */

    /* Right button only, negative deltas: sign-extended high bits. */
    adb_mouse_add(-3, -5, 0x02);
    assert(run_cmd(0x3C, 0, 0) == 3);
    assert(reply[0] == 0xFB);   /* left up, y=-5 */
    assert(reply[1] == 0x7D);   /* right down, x=-3 */
    assert(reply[2] == 0xFF);   /* middle/fourth up, yhi=7, xhi=7 */

    /* Extended mouse info: handler 4 must return 8 bytes from reg 1. */
    assert(run_cmd(0x3D, 0, 0) == 8);
    assert(reply[0] == 'O' && reply[1] == 'W' && reply[2] == 'B' &&
           reply[3] == 'T');
    assert(reply[4] == 0xC8 && reply[5] == 0x00);
    assert(reply[6] == 1 && reply[7] == 4);

    /* Handler default persists over ADB reset; handler 1 restores 2 bytes. */
    adb_device_set_mouse_default_handler(4);
    adb_device_reset();
    adb_mouse_add(0, 0, 0x02);  /* right pressed */
    assert(run_cmd(0x3C, 0, 0) == 3);
    assert(reply[1] == 0x00);   /* right down, x=0 */
    adb_device_set_mouse_default_handler(1);
    adb_device_reset();
    adb_mouse_add(0, 0, 0x02);
    assert(run_cmd(0x3C, 0, 0) == 2);
    assert(reply[0] == 0x80 && reply[1] == 0x00); /* standard: right ignored */

    /* Wheel deltas are dropped for standard/extended handlers. */
    adb_device_reset();
    adb_mouse_add_wheel(3);
    assert(adb_device_srq_wanted(0x2C) == 0);
    assert(run_cmd(0x3C, 0, 0) == 2);
    assert(reply[0] == 0x80 && reply[1] == 0x00);

    /* Open-wombat wheel handler 0x77: 3 extended bytes + signed wheel. */
    {
        uint8_t d[2] = {0x63, 0x77};
        assert(run_cmd(0x3B, d, 2) == -1);
    }
    assert(run_cmd(0x3F, 0, 0) == 2 && reply[1] == 0x77);
    assert(run_cmd(0x3D, 0, 0) == 8);
    assert(reply[0] == 'O' && reply[7] == 4);
    adb_mouse_add_wheel(3);
    assert(adb_device_srq_wanted(0x2C) == 1);
    assert(run_cmd(0x3C, 0, 0) == 4);
    assert(reply[0] == 0x80 && reply[1] == 0x80 && reply[2] == 0x88 &&
           reply[3] == 0x03);
    assert(adb_device_srq_wanted(0x2C) == 0);

    /* Negative wheel delta is two's-complement signed. */
    adb_mouse_add_wheel(-2);
    assert(run_cmd(0x3C, 0, 0) == 4 && reply[3] == 0xFE);

    /* Movement, left button and wheel travel in one 4-byte packet. */
    adb_mouse_add(5, 3, 0x01);
    adb_mouse_add_wheel(5);
    assert(run_cmd(0x3C, 0, 0) == 4);
    assert(reply[0] == 0x03 && reply[1] == 0x85 && reply[2] == 0x88 &&
           reply[3] == 0x05);

    /* Wheel accumulation clamps to the signed byte range. */
    adb_mouse_add_wheel(200);
    assert(run_cmd(0x3C, 0, 0) == 4 && reply[3] == 0x7F);

    /* Host configuration protocol on reg2 while handler 0x77 is active. */
    uint8_t rc = 9, sc = 9, sm = 9, hc = 9;
    assert(adb_device_take_mouse_config(&rc, &sm, &sc, &hc) == 0);
    assert(run_cmd(0x3E, 0, 0) == 2);
    assert(reply[0] == 0x20 && reply[1] == 1);  /* proto 2, defaults */
    {
        uint8_t cfg[2] = {0x17, 3};  /* real-right, true-wheel, host-cfg, 3x */
        assert(run_cmd(0x3A, cfg, 2) == -1);
    }
    assert(adb_device_take_mouse_config(&rc, &sm, &sc, &hc) == 1);
    assert(rc == 1 && sc == 1 && sm == 3 && hc == 1);
    assert(run_cmd(0x3E, 0, 0) == 2);
    assert(reply[0] == 0x27 && reply[1] == 3);
    /* Invalid scale or version is ignored. */
    {
        uint8_t bad[2] = {0x10, 0};
        assert(run_cmd(0x3A, bad, 2) == -1);
        uint8_t bad2[2] = {0x20, 4};
        assert(run_cmd(0x3A, bad2, 2) == -1);
    }
    assert(adb_device_take_mouse_config(&rc, &sm, &sc, &hc) == 0);
    assert(run_cmd(0x3E, 0, 0) == 2);
    assert(reply[0] == 0x27 && reply[1] == 3);
    adb_device_set_mouse_config(0, 1, 0, 0);

    /* Reset restores handler 1 and drops any pending wheel. */
    adb_device_reset();
    assert(run_cmd(0x3F, 0, 0) == 2 && reply[1] == 0x01);
    adb_mouse_add_wheel(4);
    assert(adb_device_srq_wanted(0x2C) == 0);

    /* Synthetic arrow taps: press+release pair, atomic, queue-capacity safe. */
    adb_device_reset();
    assert(adb_kbd_queue_tap(0x3E) == 1);
    assert(run_cmd(0x2C, 0, 0) == 2);
    assert(reply[0] == 0x3E && reply[1] == 0xBE);
    for (int i = 0; i < 28; i++)
        assert(adb_kbd_queue_tap(0x3D) == 1);
    assert(adb_kbd_queue_tap(0x3D) == 0);   /* no room for a complete pair */
    /* Key-up events still fit in the release reserve when presses are full. */
    adb_kbd_push_event(0x80u | 0x00u);
    assert(run_cmd(0x2C, 0, 0) == 2);
    assert(reply[0] == 0x3D && reply[1] == 0xBD);

    /* Protocol v3: hello, 8-byte status, snapshot chunks, abort recovery. */
    gp_profiles_init();
    adb_device_reset();
    {
        uint8_t d[2] = {0x63, 0x77};
        assert(run_cmd(0x3B, d, 2) == -1);
    }
    assert(run_cmd(0x3E, 0, 0) == 2);
    assert(reply[0] == 0x20 && reply[1] == 1);
    {
        uint8_t hello[2] = {0x30, 0x00};
        assert(run_cmd(0x3A, hello, 2) == -1);
    }
    assert(run_cmd(0x3E, 0, 0) == 8);
    assert(reply[0] == ADB_OW_V3_STATUS_MAGIC);
    assert(reply[1] == ADB_MOUSE_CONFIG_VERSION_V3);
    assert(reply[2] == 0x0A);
    assert(reply[4] == 1);
    assert(reply[5] == 0 && reply[6] == 0);

    /* Status is never replaced by mailbox bytes. */
    {
        uint8_t snap[8] = {0x32, 0, 0, 0, 0, 0, 0, 0};
        assert(run_cmd(0x3A, snap, 8) == -1);
    }
    assert(run_cmd(0x3E, 0, 0) == 8);
    assert(reply[0] == ADB_OW_V3_STATUS_MAGIC && reply[1] == 3);
    assert((reply[3] & 0x08) != 0);

    {
        uint8_t chunk[8];
        uint8_t snap[ADB_OW_V3_SNAPSHOT_SIZE];
        int got = 0;
        uint8_t expect_seq = 0;
        while (got < ADB_OW_V3_SNAPSHOT_SIZE) {
            uint8_t crc = 0;
            int n = run_cmd(0x3D, 0, 0);
            int i, b;
            assert(n == 8);
            for (i = 0; i < 8; i++)
                chunk[i] = reply[i];
            assert(chunk[0] == expect_seq);
            for (i = 0; i < 7; i++) {
                crc ^= chunk[i];
                for (b = 0; b < 8; b++)
                    crc = (uint8_t)((crc & 0x80u) ? ((crc << 1) ^ 0x07u)
                                                  : (crc << 1));
            }
            assert(chunk[7] == crc);
            for (i = 0; i < 6 && got < ADB_OW_V3_SNAPSHOT_SIZE; i++)
                snap[got++] = chunk[1 + i];
            expect_seq++;
        }
        assert(snap[0] == ADB_OW_V3_STATUS_MAGIC && snap[1] == 3);
        assert(snap[ADB_OW_V3_SNAPSHOT_HDR] == 'A'); /* Arrows */
    }
    assert(run_cmd(0x3E, 0, 0) == 8);
    assert((reply[3] & 0x08) == 0);
    /* Talk reg1 returns identity again after the transfer. */
    assert(run_cmd(0x3D, 0, 0) == 8);
    assert(reply[0] == 'O' && reply[1] == 'W');

    {
        uint8_t begin[8] = {0x38, 0, 0, 0, 0, 0, 0, 0};
        uint8_t rec[42];
        int got = 0;
        uint8_t expect_seq = 0;
        assert(run_cmd(0x3A, begin, 8) == -1);
        while (got < 42) {
            int n = run_cmd(0x3D, 0, 0);
            int i;
            assert(n == 8);
            assert(reply[0] == expect_seq);
            for (i = 0; i < 6 && got < 42; i++)
                rec[got++] = reply[1 + i];
            expect_seq++;
        }
        assert(rec[0] == 'A' && rec[1] == 'r');
        assert(rec[20] == 0x00 && rec[21] == 0x06);
    }

    /* Stuck v2 write is aborted by 0x24, handler change, and reset. */
    adb_device_reset();
    {
        uint8_t d[2] = {0x63, 0x77};
        uint8_t begin[2] = {0x20, 0};
        uint8_t partial[2] = {'X', 'Y'};
        uint8_t clr[2] = {0x24, 0x00};
        assert(run_cmd(0x3B, d, 2) == -1);
        assert(run_cmd(0x3A, begin, 2) == -1);
        assert(gp_profiles_write_active() == 1);
        assert(run_cmd(0x3A, partial, 2) == -1);
        assert(gp_profiles_write_active() == 1);
        assert(run_cmd(0x3A, clr, 2) == -1);
        assert(gp_profiles_write_active() == 0);
        assert(run_cmd(0x3E, 0, 0) == 2);
        assert((reply[0] >> 4) == 2);
    }
    {
        uint8_t begin[2] = {0x20, 0};
        uint8_t set4[2] = {0x63, 0x04};
        uint8_t d[2] = {0x63, 0x77};
        assert(run_cmd(0x3A, begin, 2) == -1);
        assert(gp_profiles_write_active() == 1);
        assert(run_cmd(0x3B, set4, 2) == -1);
        assert(gp_profiles_write_active() == 0);
        assert(run_cmd(0x3B, d, 2) == -1);
    }
    {
        uint8_t begin[2] = {0x20, 0};
        assert(run_cmd(0x3A, begin, 2) == -1);
        assert(gp_profiles_write_active() == 1);
        adb_device_reset();
        assert(gp_profiles_write_active() == 0);
    }

    /* v3 write uses 6-byte payload chunks and a new command aborts it. */
    gp_profiles_init();
    adb_device_reset();
    {
        uint8_t d[2] = {0x63, 0x77};
        uint8_t hello[2] = {0x30, 0x00};
        uint8_t begin[8] = {0x33, 0, 0, 0, 0, 0, 0, 0};
        uint8_t data[8] = {0x36, 0, 'Z', 'Z', 0, 0, 0, 0};
        uint8_t abort[8] = {0x31, 0, 0, 0, 0, 0, 0, 0};
        assert(run_cmd(0x3B, d, 2) == -1);
        assert(run_cmd(0x3A, hello, 2) == -1);
        assert(run_cmd(0x3A, begin, 8) == -1);
        assert(gp_profiles_write_active() == 1);
        assert(run_cmd(0x3A, data, 8) == -1);
        assert(gp_profiles_write_active() == 1);
        assert(run_cmd(0x3E, 0, 0) == 8);
        assert(reply[0] == ADB_OW_V3_STATUS_MAGIC);
        assert((reply[3] & 0x10) != 0);
        assert(run_cmd(0x3A, abort, 8) == -1);
        assert(gp_profiles_write_active() == 0);
        assert(run_cmd(0x3E, 0, 0) == 8);
        assert((reply[3] & 0x10) == 0);
    }

    puts("ADB unit tests passed");
    return 0;
}
