/* Host-compiled unit tests for the HID report descriptor parser/decoder. */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "usb/hid_report.h"

/* Standard 3-button/3-axis relative mouse with 5 padding bits. */
static const uint8_t desc_mouse[] = {
    0x05, 0x01,        /* Usage Page (Generic Desktop) */
    0x09, 0x02,        /* Usage (Mouse) */
    0xA1, 0x01,        /* Collection (Application) */
    0x09, 0x01,        /*   Usage (Pointer) */
    0xA1, 0x00,        /*   Collection (Physical) */
    0x05, 0x09,        /*     Usage Page (Button) */
    0x19, 0x01,        /*     Usage Minimum (1) */
    0x29, 0x03,        /*     Usage Maximum (3) */
    0x15, 0x00,        /*     Logical Minimum (0) */
    0x25, 0x01,        /*     Logical Maximum (1) */
    0x95, 0x03,        /*     Report Count (3) */
    0x75, 0x01,        /*     Report Size (1) */
    0x81, 0x02,        /*     Input (Data,Var,Abs) */
    0x95, 0x01,        /*     Report Count (1) */
    0x75, 0x05,        /*     Report Size (5) */
    0x81, 0x03,        /*     Input (Const,Var,Abs) */
    0x05, 0x01,        /*     Usage Page (Generic Desktop) */
    0x09, 0x30,        /*     Usage (X) */
    0x09, 0x31,        /*     Usage (Y) */
    0x15, 0x81,        /*     Logical Minimum (-127) */
    0x25, 0x7F,        /*     Logical Maximum (127) */
    0x75, 0x08,        /*     Report Size (8) */
    0x95, 0x02,        /*     Report Count (2) */
    0x81, 0x06,        /*     Input (Data,Var,Rel) */
    0xC0, 0xC0
};

/* Same but with Report ID 7 and a wheel field. */
static const uint8_t desc_mouse_rid[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01,
    0x85, 0x07,
    0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x05,
    0x15, 0x00, 0x25, 0x01,
    0x95, 0x05, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,
    0x15, 0x81, 0x25, 0x7F,
    0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
    0xC0, 0xC0
};

/* Keyboard descriptor: must classify as keyboard, not mouse. */
static const uint8_t desc_not_mouse[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0xC0
};


/* Boot-style keyboard with modifier bits and a 6-key usage array. */
static const uint8_t desc_keyboard[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x91, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65,
    0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00,
    0xC0
};

/* NKRO keyboard: modifier bits plus 160-bit usage bitmap (usages 0..0x9F). */
static const uint8_t desc_keyboard_nkro[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x05, 0x07, 0x19, 0x00, 0x2A, 0x9F, 0x00,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0xA0, 0x81, 0x02,
    0xC0
};


/* Gamepad matching the DualSense USB layout: 6 axes, hat, 15 buttons. */
static const uint8_t desc_gamepad[] = {
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01,
    0x85, 0x01,
    0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35,
    0x09, 0x33, 0x09, 0x34,
    0x15, 0x00, 0x26, 0xFF, 0x00,
    0x75, 0x08, 0x95, 0x06, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07,
    0x75, 0x04, 0x95, 0x01, 0x81, 0x42,
    0x75, 0x04, 0x95, 0x01, 0x81, 0x03,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x0F,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x0F, 0x81, 0x02,
    0x75, 0x01, 0x95, 0x01, 0x81, 0x03,
    0xC0
};

int main(void)
{
    hid_report_map_t map;
    hid_mouse_report_t rep;

    assert(hid_parse_report_descriptor(desc_mouse, sizeof(desc_mouse), &map));
    assert(map.valid && map.kind == HID_KIND_MOUSE && map.report_id == 0);
    assert(map.buttons_count == 3);
    assert(map.buttons[0].first == 1 && map.buttons[0].count == 3 &&
           map.buttons[0].bitpos == 0 && map.buttons[0].size == 1);
    assert((map.axis_mask & (1u << HID_AXIS_X)) &&
           map.u.axes[HID_AXIS_X].bitpos == 8 &&
           map.u.axes[HID_AXIS_X].size == 8 &&
           (map.u.axes[HID_AXIS_X].flags & HID_AXIS_FLAG_SIGNED));
    assert((map.axis_mask & (1u << HID_AXIS_Y)) &&
           map.u.axes[HID_AXIS_Y].bitpos == 16 &&
           map.u.axes[HID_AXIS_Y].size == 8 &&
           (map.u.axes[HID_AXIS_Y].flags & HID_AXIS_FLAG_SIGNED));
    assert(!(map.axis_mask & (1u << HID_AXIS_WHEEL)));

    uint8_t r1[3] = {0x05, 0x10, 0xF6};   /* left+middle, dx=16, dy=-10 */
    assert(hid_decode_mouse_report(&map, r1, sizeof(r1), &rep));
    assert(rep.buttons == 0x05 && rep.dx == 16 && rep.dy == -10);

    uint8_t r2[3] = {0x00, 0x80, 0x7F};   /* dx=-128, dy=127 */
    assert(hid_decode_mouse_report(&map, r2, sizeof(r2), &rep));
    assert(rep.buttons == 0 && rep.dx == -128 && rep.dy == 127);

    assert(hid_parse_report_descriptor(desc_mouse_rid,
                                       sizeof(desc_mouse_rid), &map));
    assert(map.valid && map.kind == HID_KIND_MOUSE && map.report_id == 7);
    assert(map.buttons_count == 5);
    assert(map.u.axes[HID_AXIS_X].bitpos == 16 &&
           map.u.axes[HID_AXIS_Y].bitpos == 24 &&
           map.u.axes[HID_AXIS_WHEEL].bitpos == 32);

    uint8_t r3[5] = {0x07, 0x12, 0xFE, 0x05, 0xFF}; /* right+bit4, dx=-2,dy=5, wheel=-1 */
    assert(hid_decode_mouse_report(&map, r3, sizeof(r3), &rep));
    assert(rep.buttons == 0x12 && rep.dx == -2 && rep.dy == 5 &&
           rep.wheel == -1);

    uint8_t r4[5] = {0x08, 0x12, 0xFE, 0x05, 0xFF}; /* wrong report ID */
    assert(!hid_decode_mouse_report(&map, r4, sizeof(r4), &rep));

    assert(hid_parse_report_descriptor(desc_not_mouse,
                                       sizeof(desc_not_mouse), &map));
    assert(map.valid && map.kind == HID_KIND_KEYBOARD);
    assert(!hid_decode_mouse_report(&map, r1, sizeof(r1), &rep));

    {
        uint8_t mods;
        uint8_t bitmap[16];
        assert(hid_parse_report_descriptor(desc_keyboard,
                                           sizeof(desc_keyboard), &map));
        assert(map.valid && map.kind == HID_KIND_KEYBOARD);

        uint8_t k1[8] = {0x02, 0x00, 0x04, 0x05, 0, 0, 0, 0};
        assert(hid_decode_keyboard_report(&map, k1, sizeof(k1), &mods,
                                          bitmap));
        assert(mods == 0x02);                    /* left shift */
        assert((bitmap[0] & 0x30) == 0x30);      /* usages 4 and 5 */
        assert((bitmap[0] & ~0x30) == 0);

        uint8_t k2[8] = {0x00, 0x00, 0x04, 0x04, 0, 0, 0, 0};
        assert(hid_decode_keyboard_report(&map, k2, sizeof(k2), &mods,
                                          bitmap));
        assert(mods == 0x00 && (bitmap[0] & 0x10));

        assert(hid_parse_report_descriptor(desc_keyboard_nkro,
                                           sizeof(desc_keyboard_nkro), &map));
        assert(map.valid && map.kind == HID_KIND_KEYBOARD);
        uint8_t nk[21];
        for (int i = 0; i < 21; i++)
            nk[i] = 0;
        nk[0] = 0x04;                /* left ctrl modifier */
        nk[1 + 0] = 0x10;            /* usage 4 (offset 8 + 4 = byte1 bit4) */
        nk[1 + 11] = 0x01;           /* usage 0x5C? (offset 8 + 0x5C) */
        assert(hid_decode_keyboard_report(&map, nk, sizeof(nk), &mods,
                                          bitmap));
        assert(mods == 0x04);
        assert((bitmap[0] & 0x10) != 0);
    }

    {
        hid_gamepad_report_t gr;
        assert(hid_parse_report_descriptor(desc_gamepad,
                                           sizeof(desc_gamepad), &map));
        assert(map.valid && map.kind == HID_KIND_GAMEPAD &&
               map.report_id == 1);
        assert(map.buttons_count == 15);
        assert(map.axis_mask & (1u << HID_AXIS_X));
        assert(map.axis_mask & (1u << HID_AXIS_HAT));

        uint8_t g1[10] = {0x01, 0x80, 0x80, 0x80, 0x80, 0, 0,
                          0x08, 0x00, 0x00};
        assert(hid_decode_gamepad_report(&map, g1, sizeof(g1), &gr));
        assert(gr.hat == -1);
        assert(gr.axis[HID_AXIS_X] >= -1 && gr.axis[HID_AXIS_X] <= 1);
        assert(gr.axis[HID_AXIS_RX] == -127);
        assert(gr.buttons == 0);

        uint8_t g2[10] = {0x01, 0xFF, 0x00, 0xFF, 0x00, 0x00, 0xFF,
                          0x00, 0x03, 0x41};
        assert(hid_decode_gamepad_report(&map, g2, sizeof(g2), &gr));
        assert(gr.axis[HID_AXIS_X] > 100 && gr.axis[HID_AXIS_Y] < -100);
        assert(gr.axis[HID_AXIS_Z] > 100 && gr.axis[HID_AXIS_RZ] < -100);
        assert(gr.hat == 0);
        assert(gr.buttons == 0x4103);
        uint8_t badid[1] = {0x02};
        assert(!hid_decode_gamepad_report(&map, badid, 1, &gr));
    }

    puts("HID report parser tests passed");
    return 0;
}
