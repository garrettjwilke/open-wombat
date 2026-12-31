/*
 * HID report descriptor parser for keyboards, mice and game controllers.
 *
 * Handles the global/local/main items needed by real desktop HID devices:
 * application collections (Keyboard/Mouse/Gamepad/Joystick), report IDs,
 * push/pop global state, usage lists and usage ranges, variable fields,
 * arrays (keyboard keys), 1..32 bit fields, and multiple input report IDs.
 * Only the fields needed by the app are retained in the compact report map.
 */

#include <stddef.h>

#include "usb/hid_report.h"

void *memset(void *dst, int c, size_t n);

#define MAX_USAGES 32
#define MAX_INPUT_REPORTS 24
#define GLOBAL_STACK 4

typedef struct {
    uint32_t usage_page;
    int32_t logical_min;
    int32_t logical_max;
    uint32_t report_size;
    uint32_t report_count;
    uint8_t report_id;
} globals_t;

typedef struct {
    globals_t g;
    globals_t stack[GLOBAL_STACK];
    int sp;
    uint32_t usages[MAX_USAGES];
    int nusages;
    uint32_t umin, umax;
    int has_umin, has_umax;
} parse_t;

typedef struct {
    uint8_t id;
    uint8_t used;
    uint32_t bitpos;
} report_off_t;

static int32_t sign_decode(uint32_t raw, int bsize)
{
    if (bsize == 1)
        return (int8_t)raw;
    if (bsize == 2)
        return (int16_t)raw;
    return (int32_t)raw;
}

static uint32_t make_usage(uint32_t page, uint32_t raw)
{
    if (raw > 0xFFFFu)
        return raw;          /* extended (4-byte) usage already has page */
    return ((page & 0xFFFFu) << 16) | (raw & 0xFFFFu);
}

static void clear_locals(parse_t *st)
{
    st->nusages = 0;
    st->has_umin = 0;
    st->has_umax = 0;
}

static void add_usage(parse_t *st, uint32_t raw)
{
    if (st->nusages < MAX_USAGES)
        st->usages[st->nusages++] = make_usage(st->g.usage_page, raw);
}

static int usage_at(parse_t *st, uint32_t i, uint32_t *out)
{
    if (st->nusages > 0) {
        if (i < (uint32_t)st->nusages)
            *out = st->usages[i];
        else
            *out = st->usages[st->nusages - 1];
        return 1;
    }
    if (st->has_umin && st->has_umax && st->umax >= st->umin &&
        i <= (st->umax - st->umin)) {
        *out = st->umin + i;
        return 1;
    }
    return 0;
}

static report_off_t *report_offset(report_off_t *tbl, int *ntbl, uint8_t id)
{
    for (int i = 0; i < *ntbl; i++) {
        if (tbl[i].id == id)
            return &tbl[i];
    }
    if (*ntbl >= MAX_INPUT_REPORTS)
        return 0;
    report_off_t *r = &tbl[(*ntbl)++];
    r->id = id;
    r->used = 1;
    r->bitpos = id ? 8u : 0u;
    return r;
}

static int app_kind_from_usage(uint32_t full)
{
    uint32_t page = full >> 16;
    uint32_t usage = full & 0xFFFFu;

    if (page != 0x01)
        return 0;
    if (usage == 0x06)          /* Keyboard */
        return HID_KIND_KEYBOARD;
    if (usage == 0x02)          /* Mouse */
        return HID_KIND_MOUSE;
    if (usage == 0x04 || usage == 0x05) /* Joystick / Game Pad */
        return HID_KIND_GAMEPAD;
    return 0;
}

static uint8_t kind_bit(int kind)
{
    if (kind == HID_KIND_KEYBOARD)
        return HID_KINDS_KEYBOARD;
    if (kind == HID_KIND_MOUSE)
        return HID_KINDS_MOUSE;
    if (kind == HID_KIND_GAMEPAD)
        return HID_KINDS_GAMEPAD;
    return 0;
}

static int axis_index(uint32_t page, uint32_t usage)
{
    if (page != 0x01)
        return -1;
    switch (usage) {
    case 0x30: return HID_AXIS_X;
    case 0x31: return HID_AXIS_Y;
    case 0x32: return HID_AXIS_Z;
    case 0x33: return HID_AXIS_RX;
    case 0x34: return HID_AXIS_RY;
    case 0x35: return HID_AXIS_RZ;
    case 0x38: return HID_AXIS_WHEEL;
    case 0x39: return HID_AXIS_HAT;
    default:   return -1;
    }
}

static int16_t clamp16(int32_t v)
{
    if (v > 32767)
        return 32767;
    if (v < -32768)
        return -32768;
    return (int16_t)v;
}

static void add_button(hid_report_map_t *map, uint32_t usage, uint32_t bit,
                       uint32_t size)
{
    if (usage < 1 || usage > HID_MAX_BUTTONS)
        return;
    if (usage > map->buttons_count)
        map->buttons_count = (uint8_t)usage;

    for (int i = 0; i < HID_BUTTON_RANGES; i++) {
        hid_button_range_t *r = &map->buttons[i];
        if (r->count == 0) {
            r->bitpos = (uint16_t)bit;
            r->first = (uint8_t)usage;
            r->count = 1;
            r->size = (uint8_t)size;
            return;
        }
        if (r->size == size && usage == (uint32_t)r->first + r->count &&
            bit == (uint32_t)r->bitpos + (uint32_t)r->count * r->size) {
            if (r->count < 255)
                r->count++;
            return;
        }
    }
}

static void add_kbd_field(hid_report_map_t *map, int *nkbd, uint32_t bit,
                          uint32_t size, uint32_t count, uint8_t flags,
                          uint32_t umin, uint32_t umax, int32_t logical_min)
{
    if (*nkbd >= HID_KBD_MAX_FIELDS || count == 0)
        return;
    hid_kbd_field_t *f = &map->u.kbd[(*nkbd)++];
    f->bitpos = (uint16_t)bit;
    f->usage_min = (uint16_t)(umin & 0xFFFFu);
    f->usage_max = (uint16_t)(umax & 0xFFFFu);
    f->count = (uint16_t)count;
    f->logical_min = clamp16(logical_min);
    f->size = (uint8_t)size;
    f->flags = flags;
}

int hid_parse_report_descriptor(const uint8_t *desc, int len,
                                hid_report_map_t *map)
{
    parse_t st;
    report_off_t reports[MAX_INPUT_REPORTS];
    int nreports = 0;
    int pos = 0;
    int depth = 0;
    int app_depth = 0;
    int app_kind = 0;
    int nkbd = 0;
    int point_seen = 0;
    int have_point_id = 0;
    int have_kbd_id = 0;
    uint8_t point_id = 0, kbd_id = 0;

    memset(map, 0, sizeof(*map));
    memset(&st, 0, sizeof(st));
    memset(reports, 0, sizeof(reports));

    while (pos < len) {
        uint8_t prefix = desc[pos++];
        if (prefix == 0xFE) {            /* long item */
            if (pos + 2 > len)
                break;
            uint8_t dsize = desc[pos];
            if (pos + 2 + dsize > len)
                break;
            pos += 2 + dsize;
            continue;
        }
        int bsize = prefix & 3;
        if (bsize == 3)
            bsize = 4;
        int btype = (prefix >> 2) & 3;
        int btag = prefix >> 4;
        if (pos + bsize > len)
            break;
        uint32_t raw = 0;
        for (int i = 0; i < bsize; i++)
            raw |= (uint32_t)desc[pos + i] << (8 * i);
        pos += bsize;

        if (btype == 0) {                /* Main */
            if (btag == 8) {             /* Input */
                report_off_t *ro = report_offset(reports, &nreports,
                                                 st.g.report_id);
                if (ro) {
                    uint32_t start = ro->bitpos;
                    uint32_t size = st.g.report_size;
                    uint32_t count = st.g.report_count;
                    uint32_t nbits = size * count;
                    ro->bitpos = start + nbits;

                    int constant = raw & 1;
                    int variable = (raw >> 1) & 1;
                    int relative = (raw >> 2) & 1;
                    int valid_app = (app_kind != 0);

                    if (!constant && valid_app && nbits != 0) {
                        int signed_field = (st.g.logical_min < 0) ||
                                           relative;
                        if (variable) {
                            if (app_kind == HID_KIND_KEYBOARD) {
                                if (!point_seen) {
                                    uint32_t u0 = 0, u1 = 0;
                                    (void)usage_at(&st, 0, &u0);
                                    if (count > 1)
                                        (void)usage_at(&st, count - 1, &u1);
                                    else
                                        u1 = u0;
                                    add_kbd_field(map, &nkbd, start, size,
                                                  count, HID_KBD_FIELD_VAR,
                                                  u0, u1,
                                                  st.g.logical_min);
                                    if (!have_kbd_id) {
                                        kbd_id = st.g.report_id;
                                        have_kbd_id = 1;
                                    }
                                }
                            } else {
                                point_seen = 1;
                                if (!have_point_id) {
                                    point_id = st.g.report_id;
                                    have_point_id = 1;
                                }
                                uint32_t loop = count > 64 ? 64 : count;
                                for (uint32_t i = 0; i < loop; i++) {
                                    uint32_t full = 0;
                                    if (!usage_at(&st, i, &full))
                                        continue;
                                    uint32_t page = full >> 16;
                                    uint32_t usage = full & 0xFFFFu;
                                    uint32_t bit = start + i * size;
                                    if (page == 0x09) {
                                        add_button(map, usage, bit, size);
                                    } else if (page == 0x01) {
                                        int ai = axis_index(page, usage);
                                        if (ai >= 0) {
                                            hid_axis_t *a =
                                                &map->u.axes[ai];
                                            a->bitpos = (uint16_t)bit;
                                            a->size = (uint8_t)size;
                                            a->logical_min =
                                                clamp16(st.g.logical_min);
                                            a->logical_max =
                                                clamp16(st.g.logical_max);
                                            a->flags = HID_AXIS_FLAG_PRESENT |
                                                (signed_field ?
                                                 HID_AXIS_FLAG_SIGNED : 0) |
                                                (relative ?
                                                 HID_AXIS_FLAG_RELATIVE : 0);
                                            map->axis_mask |=
                                                (uint8_t)(1u << ai);
                                        }
                                    }
                                }
                            }
                        } else {
                            /* Array field (keyboard boot/NKRO key array). */
                            if (app_kind == HID_KIND_KEYBOARD &&
                                !point_seen) {
                                uint32_t u0 = st.has_umin ? st.umin : 0;
                                uint32_t u1 = st.has_umax ? st.umax : u0;
                                if (!st.has_umin || !st.has_umax) {
                                    uint32_t a = 0, b = 0;
                                    if (usage_at(&st, 0, &a))
                                        u0 = a;
                                    if (usage_at(&st,
                                                 count > 1 ? count - 1 : 0,
                                                 &b))
                                        u1 = b;
                                }
                                add_kbd_field(map, &nkbd, start, size, count,
                                              HID_KBD_FIELD_ARRAY, u0, u1,
                                              st.g.logical_min);
                                if (!have_kbd_id) {
                                    kbd_id = st.g.report_id;
                                    have_kbd_id = 1;
                                }
                            }
                        }
                    }
                }
                clear_locals(&st);
            } else if (btag == 10) {     /* Collection */
                int ctype = (int)(raw & 0xFFu);
                if (ctype == 1) {        /* Application */
                    uint32_t u = 0;
                    app_kind = 0;
                    if (usage_at(&st, 0, &u))
                        app_kind = app_kind_from_usage(u);
                    app_depth = depth;
                    if (app_kind)
                        map->kinds |= kind_bit(app_kind);
                }
                depth++;
                clear_locals(&st);
            } else if (btag == 12) {     /* End Collection */
                if (depth > 0) {
                    depth--;
                    if (depth == app_depth)
                        app_kind = 0;
                }
                clear_locals(&st);
            } else {
                clear_locals(&st);       /* Output / Feature */
            }
        } else if (btype == 1) {         /* Global */
            switch (btag) {
            case 0: st.g.usage_page = raw; break;
            case 1: st.g.logical_min = sign_decode(raw, bsize); break;
            case 2: st.g.logical_max = sign_decode(raw, bsize); break;
            case 5:            /* Push */
                if (st.sp < GLOBAL_STACK)
                    st.stack[st.sp++] = st.g;
                break;
            case 6:            /* Pop */
                if (st.sp > 0)
                    st.g = st.stack[--st.sp];
                break;
            case 7: st.g.report_size = raw; break;
            case 8: st.g.report_id = (uint8_t)raw; break;
            case 9: st.g.report_count = raw; break;
            default: break;
            }
        } else if (btype == 2) {         /* Local */
            switch (btag) {
            case 0: add_usage(&st, raw); break;
            case 1: st.umin = make_usage(st.g.usage_page, raw);
                    st.has_umin = 1; break;
            case 2: st.umax = make_usage(st.g.usage_page, raw);
                    st.has_umax = 1; break;
            default: break;
            }
        }
    }

    if (map->kinds & HID_KINDS_GAMEPAD)
        map->kind = HID_KIND_GAMEPAD;
    else if (map->kinds & HID_KINDS_MOUSE)
        map->kind = HID_KIND_MOUSE;
    else if (map->kinds & HID_KINDS_KEYBOARD)
        map->kind = HID_KIND_KEYBOARD;

    if (map->kind == HID_KIND_KEYBOARD) {
        map->report_id = kbd_id;
        map->valid = (nkbd > 0) ? 1 : 0;
    } else {
        map->report_id = point_id;
        if (map->kind == HID_KIND_MOUSE)
            map->valid = ((map->axis_mask & (1u << HID_AXIS_X)) &&
                          (map->axis_mask & (1u << HID_AXIS_Y))) ? 1 : 0;
        else if (map->kind == HID_KIND_GAMEPAD)
            map->valid = (map->axis_mask != 0 ||
                          map->buttons_count != 0) ? 1 : 0;
    }
    return map->valid;
}

static int32_t read_bits(const uint8_t *buf, int len, uint32_t bitpos,
                         uint32_t bits, int is_signed)
{
    uint32_t v = 0;
    int total = len * 8;

    if (bits == 0 || bits > 31 || bitpos >= (uint32_t)total)
        return 0;
    for (uint32_t i = 0; i < bits; i++) {
        uint32_t bp = bitpos + i;
        int vbit = 0;
        if ((int)bp < total)
            vbit = (buf[bp >> 3] >> (bp & 7)) & 1;
        if (vbit)
            v |= (1u << i);
    }
    if (is_signed && (v & (1u << (bits - 1))))
        v |= ~((1u << bits) - 1u);
    return (int32_t)v;
}

static int32_t axis_value(const hid_report_map_t *map, int axis,
                          const uint8_t *report, int len)
{
    if (!(map->axis_mask & (1u << axis)))
        return 0;
    const hid_axis_t *a = &map->u.axes[axis];
    int is_signed = (a->flags & HID_AXIS_FLAG_SIGNED) ? 1 : 0;
    return read_bits(report, len, a->bitpos, a->size, is_signed);
}

int hid_decode_mouse_report(const hid_report_map_t *map, const uint8_t *report,
                            int len, hid_mouse_report_t *out)
{
    out->dx = out->dy = out->wheel = 0;
    out->buttons = 0;
    if (!map->valid || map->kind != HID_KIND_MOUSE)
        return 0;
    if (map->report_id) {
        if (len < 1 || report[0] != map->report_id)
            return 0;
    }
    out->dx = axis_value(map, HID_AXIS_X, report, len);
    out->dy = axis_value(map, HID_AXIS_Y, report, len);
    out->wheel = axis_value(map, HID_AXIS_WHEEL, report, len);
    for (int r = 0; r < HID_BUTTON_RANGES; r++) {
        const hid_button_range_t *br = &map->buttons[r];
        for (uint32_t i = 0; i < br->count; i++) {
            uint32_t num = (uint32_t)br->first + i;
            if (num < 1 || num > HID_MAX_BUTTONS)
                continue;
            uint32_t bit = (uint32_t)br->bitpos + i * br->size;
            if (read_bits(report, len, bit, br->size, 0))
                out->buttons |= (1u << (num - 1));
        }
    }
    return 1;
}

int hid_decode_keyboard_report(const hid_report_map_t *map,
                               const uint8_t *report, int len,
                               uint8_t *mods_out, uint8_t keys_bitmap[16])
{
    *mods_out = 0;
    memset(keys_bitmap, 0, 16);
    if (!map->valid || map->kind != HID_KIND_KEYBOARD)
        return 0;
    if (map->report_id) {
        if (len < 1 || report[0] != map->report_id)
            return 0;
    }
    /* Find the keyboard fields stored in the union. The parser did not keep
     * a separate field count; scan the JSON-free fixed slots using flags==0
     * as empty. add_kbd_field fills slots from zero sequentially. */
    for (int fi = 0; fi < HID_KBD_MAX_FIELDS; fi++) {
        const hid_kbd_field_t *f = &map->u.kbd[fi];
        if (f->flags == 0 && f->count == 0)
            continue;
        if (f->flags & HID_KBD_FIELD_VAR) {
            uint32_t count = f->count;
            if (count > 256)
                count = 256;
            for (uint32_t i = 0; i < count; i++) {
                uint32_t bit = (uint32_t)f->bitpos + i * f->size;
                if (!read_bits(report, len, bit, f->size, 0))
                    continue;
                uint32_t usage = (uint32_t)f->usage_min + i;
                if (usage >= 0xE0 && usage <= 0xE7)
                    *mods_out |= (uint8_t)(1u << (usage - 0xE0));
                else if (usage < 128)
                    keys_bitmap[usage >> 3] |= (uint8_t)(1u << (usage & 7));
            }
        } else {
            uint32_t count = f->count;
            if (count > 64)
                count = 64;
            for (uint32_t i = 0; i < count; i++) {
                uint32_t bit = (uint32_t)f->bitpos + i * f->size;
                int32_t val = read_bits(report, len, bit, f->size, 0);
                if (val == 0)
                    continue;
                int32_t usage = (int32_t)f->usage_min +
                                (val - f->logical_min);
                if (usage < (int32_t)f->usage_min ||
                    usage > (int32_t)f->usage_max || usage > 0xFF)
                    continue;
                uint32_t u = (uint32_t)usage;
                if (u >= 0xE0 && u <= 0xE7)
                    *mods_out |= (uint8_t)(1u << (u - 0xE0));
                else if (u < 128)
                    keys_bitmap[u >> 3] |= (uint8_t)(1u << (u & 7));
            }
        }
    }
    return 1;
}

int hid_decode_gamepad_report(const hid_report_map_t *map, const uint8_t *report,
                              int len, hid_gamepad_report_t *out)
{
    for (int i = 0; i < HID_AXIS_COUNT; i++)
        out->axis[i] = 0;
    out->buttons = 0;
    out->hat = -1;
    if (!map->valid || map->kind != HID_KIND_GAMEPAD)
        return 0;
    if (map->report_id) {
        if (len < 1 || report[0] != map->report_id)
            return 0;
    }
    for (int ai = 0; ai < HID_AXIS_COUNT; ai++) {
        if (!(map->axis_mask & (1u << ai)))
            continue;
        const hid_axis_t *a = &map->u.axes[ai];
        if (ai == HID_AXIS_HAT) {
            int32_t h = read_bits(report, len, a->bitpos, a->size, 0);
            out->hat = (h >= 0 && h <= 7) ? (int8_t)h : (int8_t)-1;
            continue;
        }
        int is_signed = (a->flags & HID_AXIS_FLAG_SIGNED) ? 1 : 0;
        int32_t raw = read_bits(report, len, a->bitpos, a->size, is_signed);
        int32_t lo = a->logical_min;
        int32_t hi = a->logical_max;
        int32_t norm;
        if (hi > lo) {
            if (raw < lo)
                raw = lo;
            if (raw > hi)
                raw = hi;
            norm = ((raw - lo) * 255) / (hi - lo) - 127;
        } else {
            norm = raw;
        }
        if (norm < -127)
            norm = -127;
        if (norm > 128)
            norm = 128;
        out->axis[ai] = (int16_t)norm;
    }
    for (int r = 0; r < HID_BUTTON_RANGES; r++) {
        const hid_button_range_t *br = &map->buttons[r];
        for (uint32_t i = 0; i < br->count; i++) {
            uint32_t num = (uint32_t)br->first + i;
            if (num < 1 || num > 32)
                continue;
            uint32_t bit = (uint32_t)br->bitpos + i * br->size;
            if (read_bits(report, len, bit, br->size, 0))
                out->buttons |= (1u << (num - 1));
        }
    }
    return 1;
}
