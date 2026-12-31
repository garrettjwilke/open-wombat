#ifndef USB_HID_REPORT_H
#define USB_HID_REPORT_H

#include <stdint.h>

#define HID_KIND_KEYBOARD 1
#define HID_KIND_MOUSE    2
#define HID_KIND_GAMEPAD  3

#define HID_KINDS_KEYBOARD 0x01u
#define HID_KINDS_MOUSE    0x02u
#define HID_KINDS_GAMEPAD  0x04u

#define HID_MAX_BUTTONS 32

enum {
    HID_AXIS_X = 0,
    HID_AXIS_Y,
    HID_AXIS_Z,
    HID_AXIS_RX,
    HID_AXIS_RY,
    HID_AXIS_RZ,
    HID_AXIS_WHEEL,
    HID_AXIS_HAT,
    HID_AXIS_COUNT
};

#define HID_AXIS_FLAG_PRESENT  0x01u
#define HID_AXIS_FLAG_SIGNED   0x02u
#define HID_AXIS_FLAG_RELATIVE 0x04u

typedef struct {
    uint16_t bitpos;
    int16_t logical_min;
    int16_t logical_max;
    uint8_t size;
    uint8_t flags;
} hid_axis_t;

#define HID_KBD_FIELD_ARRAY 0x01u
#define HID_KBD_FIELD_VAR   0x02u
#define HID_KBD_MAX_FIELDS  4

typedef struct {
    uint16_t bitpos;
    uint16_t usage_min;
    uint16_t usage_max;
    uint16_t count;
    int16_t logical_min;
    uint8_t size;
    uint8_t flags;
} hid_kbd_field_t;

typedef struct {
    uint16_t bitpos;
    uint8_t first;
    uint8_t count;
    uint8_t size;
    uint8_t pad;
} hid_button_range_t;

#define HID_BUTTON_RANGES 2

typedef struct {
    uint8_t valid;
    uint8_t kind;          /* HID_KIND_* (primary type) */
    uint8_t kinds;         /* HID_KINDS_* bitmask found in application collections */
    uint8_t report_id;     /* primary input report ID (0 = no prefix) */
    uint8_t buttons_count; /* highest button usage seen */
    uint8_t axis_mask;     /* bit per HID_AXIS_* */
    uint8_t pad[2];
    hid_button_range_t buttons[HID_BUTTON_RANGES];
    union {
        hid_axis_t axes[HID_AXIS_COUNT];
        hid_kbd_field_t kbd[HID_KBD_MAX_FIELDS];
    } u;
} hid_report_map_t;

typedef struct {
    int32_t dx, dy, wheel;
    uint32_t buttons;              /* bit0 left, bit1 right, bit2 middle */
} hid_mouse_report_t;

typedef struct {
    int16_t axis[HID_AXIS_COUNT];  /* normalized -127..128 */
    uint32_t buttons;              /* bit0 = button 1 */
    int8_t hat;                    /* -1 centered, else 0..7 (0=up) */
} hid_gamepad_report_t;

/* Parse a HID report descriptor and classify the interface (keyboard, mouse,
 * gamepad) while extracting the fields used by that type. Returns 1 if a
 * recognized device with usable fields was found, else 0. */
int hid_parse_report_descriptor(const uint8_t *desc, int len,
                                hid_report_map_t *map);

/* Decode one mouse input report using a parsed map. Returns 1 on success. */
int hid_decode_mouse_report(const hid_report_map_t *map, const uint8_t *report,
                            int len, hid_mouse_report_t *out);

/* Decode one keyboard input report into the USB boot-style modifier byte and
 * a 16-byte bitmap of pressed keyboard usages 0..127 (modifier usages
 * 0xE0..0xE7 are moved into *mods_out). Returns 1 on success. */
int hid_decode_keyboard_report(const hid_report_map_t *map, const uint8_t *report,
                               int len, uint8_t *mods_out,
                               uint8_t keys_bitmap[16]);

/* Decode one gamepad input report (axes normalized to -127..128, buttons
 * bitmask, hat -1/0..7). Returns 1 on success. */
int hid_decode_gamepad_report(const hid_report_map_t *map, const uint8_t *report,
                              int len, hid_gamepad_report_t *out);

#endif
