/*
 * Minimal HID report descriptor parser, focused on mouse input reports.
 *
 * Handles global/local/main items enough for standard mouse descriptors:
 * buttons (Usage Page 0x09, usages 1..N, variable input bits), X/Y/Wheel
 * (Usage Page 0x01, usages 0x30/0x31/0x38, variable relative input), report
 * IDs, and multi-byte bit fields. Other items are skipped safely.
 */

#include <stddef.h>

#include "usb/hid_report.h"

void *memset(void *dst, int c, size_t n);

#define MAX_USAGES 24
#define MAX_REPORTS 4

typedef struct {
    uint8_t id;
    uint32_t bitpos;
} report_off_t;

typedef struct {
    uint32_t usage_page;
    int32_t logical_min, logical_max;
    uint32_t report_size, report_count, report_id;

    uint32_t usages[MAX_USAGES];
    int nusages;
    int has_umin, has_umax;
    uint32_t umin, umax;

    report_off_t reports[MAX_REPORTS];
    int nreports;
} parse_state_t;

static report_off_t *report_offset(parse_state_t *st, uint8_t id)
{
    for (int i = 0; i < st->nreports; i++) {
        if (st->reports[i].id == id)
            return &st->reports[i];
    }
    if (st->nreports >= MAX_REPORTS)
        return 0;
    report_off_t *r = &st->reports[st->nreports++];
    r->id = id;
    r->bitpos = id ? 8u : 0u;    /* first byte holds the report ID */
    return r;
}

static void clear_locals(parse_state_t *st)
{
    st->nusages = 0;
    st->has_umin = 0;
    st->has_umax = 0;
}

static void add_usage(parse_state_t *st, uint32_t data)
{
    uint32_t full;
    if (data > 0xFFFFu)
        full = data;             /* extended usage already includes page */
    else
        full = ((st->usage_page & 0xFFFFu) << 16) | (data & 0xFFFFu);
    if (st->nusages < MAX_USAGES)
        st->usages[st->nusages++] = full;
}

static int usage_at(parse_state_t *st, uint32_t i, uint32_t *out)
{
    if (st->nusages > 0) {
        if (i < (uint32_t)st->nusages)
            *out = st->usages[i];
        else
            *out = st->usages[st->nusages - 1];
        return 1;
    }
    if (st->has_umin && st->has_umax && i <= (st->umax - st->umin)) {
        *out = st->umin + i;
        return 1;
    }
    return 0;
}

int hid_parse_mouse_descriptor(const uint8_t *desc, int len,
                               hid_mouse_map_t *map)
{
    parse_state_t st;
    int pos = 0;

    memset(map, 0, sizeof(*map));
    for (int i = 0; i < HID_MAX_BUTTONS; i++)
        map->button_bit[i] = 0xFF;
    memset(&st, 0, sizeof(st));

    while (pos < len) {
        uint8_t prefix = desc[pos++];
        if (prefix == 0xFE) {    /* long item */
            if (pos + 2 > len)
                break;
            uint8_t dsize = desc[pos];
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

        if (btype == 0) {            /* Main */
            if (btag == 8) {         /* Input */
                report_off_t *ro = report_offset(&st, (uint8_t)st.report_id);
                if (ro) {
                    uint32_t start = ro->bitpos;
                    uint32_t nbits = st.report_size * st.report_count;
                    int constant = raw & 1;
                    int variable = (raw >> 1) & 1;
                    int relative = (raw >> 2) & 1;

                    if (!constant && variable) {
                        for (uint32_t i = 0; i < st.report_count; i++) {
                            uint32_t u = 0;
                            if (!usage_at(&st, i, &u))
                                continue;
                            uint32_t bit = start + i * st.report_size;
                            uint32_t page = u >> 16;
                            uint32_t usage = u & 0xFFFFu;
                            if (page == 0x09) {           /* Button */
                                if (usage >= 1 && usage <= HID_MAX_BUTTONS) {
                                    map->button_bit[usage - 1] =
                                        (uint8_t)bit;
                                    if (usage > map->buttons_count)
                                        map->buttons_count = (uint8_t)usage;
                                }
                            } else if (page == 0x01) {    /* Generic Desktop */
                                int sign = (st.logical_min < 0) || relative;
                                if (usage == 0x30) {      /* X */
                                    map->has_x = 1;
                                    map->report_id = (uint8_t)st.report_id;
                                    map->x_bit = (uint8_t)bit;
                                    map->x_size = (uint8_t)st.report_size;
                                    map->x_signed = (uint8_t)(sign ? 1 : 0);
                                } else if (usage == 0x31) { /* Y */
                                    map->has_y = 1;
                                    map->y_bit = (uint8_t)bit;
                                    map->y_size = (uint8_t)st.report_size;
                                    map->y_signed = (uint8_t)(sign ? 1 : 0);
                                } else if (usage == 0x38) { /* Wheel */
                                    map->has_wheel = 1;
                                    map->wheel_bit = (uint8_t)bit;
                                    map->wheel_size =
                                        (uint8_t)st.report_size;
                                    map->wheel_signed =
                                        (uint8_t)(sign ? 1 : 0);
                                }
                            }
                        }
                    }
                    ro->bitpos = start + nbits;
                }
                clear_locals(&st);
            } else if (btag == 10 || btag == 12) { /* Collection / End */
                clear_locals(&st);
            } else {
                clear_locals(&st);    /* Output / Feature */
            }
        } else if (btype == 1) {     /* Global */
            switch (btag) {
            case 0: st.usage_page = raw; break;
            case 1:
                st.logical_min = bsize == 1 ? (int8_t)raw :
                                 bsize == 2 ? (int16_t)raw : (int32_t)raw;
                break;
            case 2:
                st.logical_max = bsize == 1 ? (int8_t)raw :
                                 bsize == 2 ? (int16_t)raw : (int32_t)raw;
                break;
            case 7: st.report_size = raw; break;
            case 8:
                st.report_id = raw & 0xFFu;
                (void)report_offset(&st, (uint8_t)st.report_id);
                break;
            case 9: st.report_count = raw; break;
            default: break;
            }
        } else if (btype == 2) {     /* Local */
            switch (btag) {
            case 0: add_usage(&st, raw); break;
            case 1:
                st.umin = raw > 0xFFFFu ? raw :
                          ((st.usage_page & 0xFFFFu) << 16) | (raw & 0xFFFFu);
                st.has_umin = 1;
                break;
            case 2:
                st.umax = raw > 0xFFFFu ? raw :
                          ((st.usage_page & 0xFFFFu) << 16) | (raw & 0xFFFFu);
                st.has_umax = 1;
                break;
            default: break;
            }
        }
    }

    map->valid = (map->has_x && map->has_y) ? 1 : 0;
    return map->valid;
}

static int32_t read_bits(const uint8_t *buf, int len, uint32_t bitpos,
                         uint32_t bits, int is_signed)
{
    int32_t v = 0;
    int total = len * 8;

    if (bits == 0 || bits > 31)
        return 0;
    for (uint32_t i = 0; i < bits; i++) {
        int bpos = (int)(bitpos + i);
        int vbit = 0;
        if (bpos < total)
            vbit = (buf[bpos >> 3] >> (bpos & 7)) & 1;
        if (vbit)
            v |= (int32_t)(1u << i);
    }
    if (is_signed && (v & (int32_t)(1u << (bits - 1)))) {
        /* sign extend */
        v |= (int32_t)(~((1u << bits) - 1u));
    }
    return v;
}

int hid_decode_mouse_report(const hid_mouse_map_t *map, const uint8_t *report,
                            int len, hid_mouse_report_t *out)
{
    out->dx = out->dy = out->wheel = 0;
    out->buttons = 0;
    if (!map->valid)
        return 0;
    if (map->report_id) {
        if (len < 1 || report[0] != map->report_id)
            return 0;
    }
    if (map->has_x)
        out->dx = read_bits(report, len, map->x_bit, map->x_size,
                            map->x_signed);
    if (map->has_y)
        out->dy = read_bits(report, len, map->y_bit, map->y_size,
                            map->y_signed);
    if (map->has_wheel)
        out->wheel = read_bits(report, len, map->wheel_bit, map->wheel_size,
                               map->wheel_signed);
    for (int i = 0; i < map->buttons_count && i < HID_MAX_BUTTONS; i++) {
        if (map->button_bit[i] == 0xFF)
            continue;
        if (read_bits(report, len, map->button_bit[i], 1, 0))
            out->buttons |= (uint8_t)(1u << i);
    }
    return 1;
}
