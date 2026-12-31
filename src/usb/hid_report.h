#ifndef USB_HID_REPORT_H
#define USB_HID_REPORT_H

#include <stdint.h>

#define HID_MAX_BUTTONS 8

typedef struct {
    uint8_t valid;
    uint8_t report_id;              /* 0 = no report ID prefix */
    uint8_t buttons_count;          /* highest button number seen (1..8) */
    uint8_t button_bit[HID_MAX_BUTTONS]; /* bit offset per button, 0xFF unused */
    uint8_t has_x, has_y, has_wheel;
    uint8_t x_bit, x_size, x_signed;
    uint8_t y_bit, y_size, y_signed;
    uint8_t wheel_bit, wheel_size, wheel_signed;
} hid_mouse_map_t;

typedef struct {
    int32_t dx, dy, wheel;
    uint8_t buttons;                /* bit0 left, bit1 right, bit2 middle */
} hid_mouse_report_t;

/* Parse a HID report descriptor. Returns 1 if a mouse X/Y collection was
 * found and the map is usable, else 0. */
int hid_parse_mouse_descriptor(const uint8_t *desc, int len,
                               hid_mouse_map_t *map);

/* Decode one input report using a parsed map. Returns 1 on success. */
int hid_decode_mouse_report(const hid_mouse_map_t *map, const uint8_t *report,
                            int len, hid_mouse_report_t *out);

#endif
