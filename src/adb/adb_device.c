/*
 * Clean-room ADB device engine: one keyboard (default address 2) and one
 * mouse (default address 3), following the Apple Desktop Bus protocol.
 *
 * Command byte: AAAA CC RR  (address, command, register)
 *   CC=0, RR=0  SendReset (global reset)
 *   CC=0, RR=1  Flush
 *   CC=2        Listen (host sends two data bytes)
 *   CC=3        Talk   (device replies with two data bytes)
 *
 * Keyboard register 0: two key events, MSB first; each byte bit7=release,
 *   bits6..0 keycode; 0xFF = no event.
 * Keyboard register 2: high byte = modifier/key status (active low),
 *   low byte = LED status (bits 2..0, 1 = off).
 * Register 3: high byte = 0x60 | address (SRQ/exceptional flags + address),
 *   low byte = handler ID.
 * Mouse register 0: bit15 = button released (1) / pressed (0),
 *   bits14..8 = Y delta (7-bit two's complement, negative up),
 *   bits6..0 = X delta (7-bit two's complement, negative left).
 */

#include <stdint.h>

#include "adb/adb_hal.h"
#include "adb/adb_device.h"
#include "app/gamepad_profiles.h"
#include "app/version.h"

#define KBD_DEFAULT_ADDR 2
#define MOUSE_DEFAULT_ADDR 3
#define KBD_DEFAULT_HANDLER 2      /* Apple Extended Keyboard */
#define MOUSE_DEFAULT_HANDLER 1    /* standard mouse */

#define CMD_SEND_RESET 0
#define CMD_FLUSH 1
#define CMD_LISTEN 2
#define CMD_TALK 3

#define REG0 0
#define REG1 1
#define REG2 2
#define REG3 3

#define KBD_EVENT_QUEUE 64
#define KBD_RELEASE_RESERVE 8

static uint8_t kbd_addr, kbd_handler, kbd_flags;
static uint8_t mouse_addr, mouse_handler, mouse_flags;
static uint8_t mouse_default_handler = MOUSE_DEFAULT_HANDLER;
static uint8_t config_right_click = 0;
static uint8_t config_mouse_scale = 1;
static uint8_t config_scroll_mode = 0;
static uint8_t config_host_configured = 0;
static uint8_t config_pending = 0;
static volatile uint32_t config_activity;

static uint8_t kbd_events[KBD_EVENT_QUEUE];
static int kbd_ev_head, kbd_ev_count;

/* Active modifier bits: bit0 Command, bit1 Option, bit2 Shift, bit3 Control */
static uint8_t kbd_mods_active;
/* Low three register-2 bits as sent by the host; 1 = LED off */
static uint8_t kbd_leds = 0x07;

static int16_t mouse_dx, mouse_dy;
static int mouse_wheel;
static uint8_t mouse_buttons;
static uint8_t mouse_dirty;   /* pending data/button change for SRQ */
static int mouse_talk_seq;
#ifdef __mips__
#define OW_HI_BSS __attribute__((section(".bsshi")))
#else
#define OW_HI_BSS
#endif

static uint8_t v3_active;
static uint8_t xfer_active;
static uint8_t xfer_seq;
/* Volatile so the MIPS compiler cannot narrow these to bytes or fold the
 * 408-byte snapshot length into a flag. */
static volatile uint16_t xfer_off;
static volatile uint16_t xfer_len;
static uint8_t xfer_buf[ADB_OW_V3_SNAPSHOT_SIZE] OW_HI_BSS;

static void ow_abort_transfers(void)
{
    gp_profiles_clear_response();
    gp_profiles_write_abort();
    xfer_active = 0;
    xfer_off = 0;
    xfer_len = 0;
}

static uint8_t crc8(const uint8_t *p, int n)
{
    uint8_t c = 0;
    for (int i = 0; i < n; i++) {
        c ^= p[i];
        for (int b = 0; b < 8; b++)
            c = (uint8_t)((c & 0x80u) ? ((c << 1) ^ 0x07u) : (c << 1));
    }
    return c;
}

static void v3_fill_status(uint8_t *reply)
{
    reply[0] = ADB_OW_V3_STATUS_MAGIC;
    reply[1] = ADB_MOUSE_CONFIG_VERSION_V3;
    reply[2] = OPEN_WOMBAT_VERSION_PACKED;
    reply[3] = (uint8_t)((config_right_click & 1u) |
                         ((config_scroll_mode & 1u) << 1) |
                         ((config_host_configured & 1u) << 2) |
                         ((xfer_active & 1u) << 3) |
                         ((gp_profiles_write_active() & 1u) << 4));
    reply[4] = config_mouse_scale;
    reply[5] = (uint8_t)gp_profiles_custom_count();
    reply[6] = (uint8_t)gp_profiles_active();
    reply[7] = gp_profiles_generation();
}

static void v3_fill_empty_record(uint8_t *dst)
{
    for (int i = 0; i < GP_PROFILE_RECORD_SIZE; i++)
        dst[i] = 0;
    dst[GP_PROFILE_NAME_LEN - 1] = 0;
    for (int i = 0; i < GP_KEY_COUNT; i++)
        dst[GP_PROFILE_NAME_LEN + i] = GP_PROFILE_KEY_NONE;
}

static void v3_copy_record(uint8_t *dst, int id)
{
    gp_profile_t rec;
    if (gp_profile_get_record(id, &rec) == 0) {
        const uint8_t *src = (const uint8_t *)&rec;
        for (int i = 0; i < GP_PROFILE_RECORD_SIZE; i++)
            dst[i] = src[i];
    } else {
        v3_fill_empty_record(dst);
    }
}

static void v3_start_xfer(uint16_t len)
{
    xfer_len = len;
    xfer_off = 0;
    xfer_seq = 0;
    xfer_active = 1;
}

static int v3_build_snapshot(void)
{
    v3_fill_status(xfer_buf);
    xfer_buf[3] = (uint8_t)(xfer_buf[3] & 0x07u);
    for (int id = 0; id < GP_MAX_PROFILES; id++) {
        v3_copy_record(xfer_buf + ADB_OW_V3_SNAPSHOT_HDR +
                       id * GP_PROFILE_RECORD_SIZE, id);
    }
    v3_start_xfer(ADB_OW_V3_SNAPSHOT_SIZE);
    return 0;
}

static int v3_build_record(int id)
{
    if (id < 0 || id >= GP_MAX_PROFILES)
        return -1;
    v3_copy_record(xfer_buf, id);
    v3_start_xfer(GP_PROFILE_RECORD_SIZE);
    return 0;
}

static int v3_next_chunk(uint8_t *reply)
{
    if (!xfer_active)
        return 0;
    reply[0] = xfer_seq;
    for (int i = 0; i < 6; i++) {
        uint16_t idx = (uint16_t)(xfer_off + i);
        reply[1 + i] = idx < xfer_len ? xfer_buf[idx] : 0;
    }
    reply[7] = crc8(reply, 7);
    xfer_off = (uint16_t)(xfer_off + 6);
    xfer_seq++;
    if (xfer_off >= xfer_len)
        xfer_active = 0;
    return 8;
}

static void kbd_queue_clear(void)
{
    kbd_ev_head = 0;
    kbd_ev_count = 0;
}

void adb_device_set_mouse_config(uint8_t right_click_mode, uint8_t mouse_scale,
                                 uint8_t scroll_mode, uint8_t host_configured)
{
    config_right_click = right_click_mode ? 1 : 0;
    if (mouse_scale < 1)
        mouse_scale = 1;
    if (mouse_scale > 16)
        mouse_scale = 16;
    config_mouse_scale = mouse_scale;
    config_scroll_mode = scroll_mode ? 1 : 0;
    config_host_configured = host_configured ? 1 : 0;
}

uint32_t adb_device_config_activity(void)
{
    return config_activity;
}

int adb_device_take_mouse_config(uint8_t *right_click_mode, uint8_t *mouse_scale,
                                 uint8_t *scroll_mode, uint8_t *host_configured)
{
    if (!config_pending)
        return 0;
    config_pending = 0;
    if (right_click_mode)
        *right_click_mode = config_right_click;
    if (mouse_scale)
        *mouse_scale = config_mouse_scale;
    if (scroll_mode)
        *scroll_mode = config_scroll_mode;
    if (host_configured)
        *host_configured = config_host_configured;
    return 1;
}

void adb_device_set_mouse_default_handler(uint8_t handler)
{
    mouse_default_handler = handler ? handler : MOUSE_DEFAULT_HANDLER;
    /* Preserve a host-selected custom wheel handler while the bus is live;
     * it returns to the default handler on the next ADB reset. */
    if (mouse_handler != ADB_MOUSE_HANDLER_WHEEL)
        mouse_handler = mouse_default_handler;
}

void adb_device_reset(void)
{
    kbd_addr = KBD_DEFAULT_ADDR;
    kbd_handler = KBD_DEFAULT_HANDLER;
    kbd_flags = 0x60;
    mouse_addr = MOUSE_DEFAULT_ADDR;
    mouse_handler = mouse_default_handler;
    mouse_flags = 0x60;
    kbd_queue_clear();
    kbd_mods_active = 0;
    kbd_leds = 0x07;
    mouse_dx = 0;
    mouse_dy = 0;
    mouse_wheel = 0;
    mouse_buttons = 0;
    mouse_dirty = 0;
    v3_active = 0;
    ow_abort_transfers();
}

void adb_device_init(void)
{
    adb_device_reset();
    adb_hal_init();
}

void adb_kbd_push_event(uint8_t event)
{
    int is_release = (event & 0x80u) != 0;

    if (!is_release && kbd_ev_count >= KBD_EVENT_QUEUE - KBD_RELEASE_RESERVE)
        return;
    if (kbd_ev_count >= KBD_EVENT_QUEUE) {
        /* Never drop a key-up event: evict the oldest queued entry instead. */
        kbd_ev_head = (kbd_ev_head + 1) % KBD_EVENT_QUEUE;
        kbd_ev_count--;
    }
    int tail = (kbd_ev_head + kbd_ev_count) % KBD_EVENT_QUEUE;
    kbd_events[tail] = event;
    kbd_ev_count++;
}

int adb_kbd_queue_tap(uint8_t keycode)
{
    if (kbd_ev_count + 2 > KBD_EVENT_QUEUE - KBD_RELEASE_RESERVE)
        return 0;
    adb_kbd_push_event(keycode);
    adb_kbd_push_event((uint8_t)(0x80u | keycode));
    return 1;
}

void adb_kbd_set_modifiers(uint8_t active_mask)
{
    kbd_mods_active = active_mask & 0x0F;
    /* Reflect Caps Lock state (active when the Caps LED bit is 0). */
}

int adb_kbd_caps_led_on(void)
{
    return (kbd_leds & 0x02) == 0;
}

void adb_mouse_add(int dx, int dy, uint8_t buttons)
{
    int32_t nx = (int32_t)mouse_dx + dx;
    int32_t ny = (int32_t)mouse_dy + dy;

    if (nx > 4096)
        nx = 4096;
    if (nx < -4096)
        nx = -4096;
    if (ny > 4096)
        ny = 4096;
    if (ny < -4096)
        ny = -4096;
    mouse_dx = (int16_t)nx;
    mouse_dy = (int16_t)ny;
    buttons &= 0x0Fu;
    if (dx != 0 || dy != 0 || buttons != mouse_buttons)
        mouse_dirty = 1;
    mouse_buttons = buttons;
}

void adb_mouse_add_wheel(int dz)
{
    if (dz == 0 || mouse_handler != ADB_MOUSE_HANDLER_WHEEL)
        return;
    int nw = mouse_wheel + dz;
    if (nw > 127)
        nw = 127;
    if (nw < -127)
        nw = -127;
    mouse_wheel = nw;
    if (mouse_wheel != 0)
        mouse_dirty = 1;
}

uint8_t adb_kbd_addr(void)
{
    return kbd_addr;
}

uint8_t adb_mouse_addr(void)
{
    return mouse_addr;
}

static int clamp7(int v)
{
    if (v > 63)
        return 63;
    if (v < -64)
        return -64;
    return v;
}

static int kbd_talk(int reg, uint8_t *reply)
{
    switch (reg) {
    case REG0:
        if (kbd_ev_count == 0)
            return 0;
        reply[0] = kbd_events[kbd_ev_head];
        kbd_ev_head = (kbd_ev_head + 1) % KBD_EVENT_QUEUE;
        kbd_ev_count--;
        if (kbd_ev_count > 0) {
            reply[1] = kbd_events[kbd_ev_head];
            kbd_ev_head = (kbd_ev_head + 1) % KBD_EVENT_QUEUE;
            kbd_ev_count--;
        } else {
            reply[1] = 0xFF;
        }
        return 2;
    case REG2: {
        uint8_t high = (uint8_t)~kbd_mods_active;
        if (adb_kbd_caps_led_on())
            high &= (uint8_t)~(1u << 5);
        reply[0] = high;
        reply[1] = (uint8_t)(0xF8u | (kbd_leds & 0x07u));
        return 2;
    }
    case REG3:
        reply[0] = (uint8_t)((kbd_flags & 0x70u) | (kbd_addr & 0x0Fu));
        reply[1] = kbd_handler;
        return 2;
    default:
        return 0;
    }
}

static int mouse_talk(int reg, uint8_t *reply)
{
    switch (reg) {
    case REG0: {
        int dx = clamp7(mouse_dx);
        int dy = clamp7(mouse_dy);
        mouse_dx = (int16_t)(mouse_dx - dx);
        mouse_dy = (int16_t)(mouse_dy - dy);
        uint8_t left = (mouse_buttons & 0x01u) ? 0x00u : 0x80u;
        reply[0] = (uint8_t)(left | ((uint8_t)dy & 0x7Fu));
        int extended = (mouse_handler == 4) ||
                       (mouse_handler == ADB_MOUSE_HANDLER_WHEEL);
        if (extended) {
            /* Apple Extended Mouse protocol: 3-byte register 0.
             * byte0 = left button + Y low 7 bits
             * byte1 = right button + X low 7 bits
             * byte2 = middle button | Y high 3 | fourth button | X high 3
             * Handler 0x77 appends byte3 = signed wheel delta. */
            uint8_t right = (mouse_buttons & 0x02u) ? 0x00u : 0x80u;
            uint8_t middle = (mouse_buttons & 0x04u) ? 0x00u : 0x80u;
            uint8_t fourth = (mouse_buttons & 0x08u) ? 0x00u : 0x08u;
            uint8_t xhi = (dx < 0) ? 0x07u : 0x00u;
            uint8_t yhi = (dy < 0) ? 0x07u : 0x00u;
            reply[1] = (uint8_t)(right | ((uint8_t)dx & 0x7Fu));
            reply[2] = (uint8_t)(middle | (yhi << 4) | fourth | xhi);
            if (mouse_handler == ADB_MOUSE_HANDLER_WHEEL) {
                int dz = mouse_wheel;
                if (dz > 127)
                    dz = 127;
                if (dz < -127)
                    dz = -127;
                mouse_wheel -= dz;
                reply[3] = (uint8_t)(int8_t)dz;
                mouse_dirty = (mouse_dx != 0 || mouse_dy != 0 ||
                               mouse_wheel != 0) ? 1 : 0;
                mouse_talk_seq++;
                return 4;
            }
            mouse_dirty = (mouse_dx != 0 || mouse_dy != 0) ? 1 : 0;
            mouse_talk_seq++;
            return 3;
        }
        reply[1] = (uint8_t)((uint8_t)dx & 0x7Fu);
        mouse_dirty = (mouse_dx != 0 || mouse_dy != 0) ? 1 : 0;
        mouse_talk_seq++;
        return 2;
    }
    case REG1:
        if (mouse_handler == ADB_MOUSE_HANDLER_WHEEL && v3_active &&
            xfer_active)
            return v3_next_chunk(reply);
        if (mouse_handler == 4 || mouse_handler == ADB_MOUSE_HANDLER_WHEEL) {
            /* Extended mouse info: 4-char ID, resolution (LE), class,
             * button count. Hosts check for an 8-byte reply before treating
             * handler 4 as a real extended mouse. */
            reply[0] = 'O';
            reply[1] = 'W';
            reply[2] = 'B';
            reply[3] = 'T';
            reply[4] = 0xC8;   /* 200 units/inch */
            reply[5] = 0x00;
            reply[6] = 1;      /* mouse */
            reply[7] = 4;      /* left, right, middle, fourth */
            return 8;
        }
        return 0;
    case REG2:
        if (mouse_handler != ADB_MOUSE_HANDLER_WHEEL)
            return 0;
        config_activity++;
        if (v3_active) {
            v3_fill_status(reply);
            return 8;
        }
        if (gp_profiles_response_pending()) {
            (void)gp_profiles_read_next(reply);
            return 2;
        }
        reply[0] = (uint8_t)((ADB_MOUSE_CONFIG_VERSION << 4) |
                             (config_right_click & 1u) |
                             ((config_scroll_mode & 1u) << 1) |
                             ((config_host_configured & 1u) << 2));
        reply[1] = config_mouse_scale;
        return 2;
    case REG3:
        reply[0] = (uint8_t)((mouse_flags & 0x70u) | (mouse_addr & 0x0Fu));
        reply[1] = mouse_handler;
        return 2;
    default:
        return 0;
    }
}

static void set_address_handler(uint8_t *addr, uint8_t *flags,
                                uint8_t *handler, const uint8_t *data)
{
    uint8_t new_addr = data[0] & 0x0Fu;

    *flags = (uint8_t)(data[0] & 0x70u);
    *handler = data[1];
    if (new_addr != 0)
        *addr = new_addr;
}

static void adb_handle_command(uint8_t cmd)
{
    uint8_t addr = (uint8_t)(cmd >> 4);
    uint8_t op = (uint8_t)((cmd >> 2) & 0x03u);
    uint8_t reg = (uint8_t)(cmd & 0x03u);
    uint8_t reply[8];
    int n = 0;

    if ((cmd & 0x0Fu) == 0x00u) {      /* SendReset */
        adb_device_reset();
        return;
    }
    if ((cmd & 0x0Fu) == 0x01u) {      /* Flush */
        if (addr == kbd_addr)
            kbd_queue_clear();
        if (addr == mouse_addr) {
            mouse_dx = 0;
            mouse_dy = 0;
            mouse_wheel = 0;
        }
        return;
    }

    if (addr == kbd_addr) {
        if (op == CMD_TALK) {
            n = kbd_talk(reg, reply);
        } else if (op == CMD_LISTEN) {
            uint8_t data[2] = {0, 0};
            if (adb_hal_recv_data(data, 2) != 2)
                return;
            if (reg == REG2) {
                kbd_leds = (uint8_t)(data[1] & 0x07u);
            } else if (reg == REG3) {
                set_address_handler(&kbd_addr, &kbd_flags, &kbd_handler, data);
            }
        }
        if (n > 0)
            adb_hal_send_data(reply, n);
        return;
    }

    if (addr == mouse_addr) {
        if (op == CMD_TALK) {
            n = mouse_talk(reg, reply);
        } else if (op == CMD_LISTEN) {
            uint8_t data[8] = {0};
            int dlen = (reg == REG2 && v3_active) ? 8 : 2;
            int got = adb_hal_recv_data(data, dlen);
            if (got != dlen && !(reg == REG2 && v3_active && got == 2))
                return;
            if (reg == REG3) {
                set_address_handler(&mouse_addr, &mouse_flags, &mouse_handler,
                                    data);
                ow_abort_transfers();
                if (mouse_handler != ADB_MOUSE_HANDLER_WHEEL) {
                    mouse_wheel = 0;
                    v3_active = 0;
                }
            } else if (reg == REG2 &&
                       mouse_handler == ADB_MOUSE_HANDLER_WHEEL) {
                config_activity++;
                /* 0x24/0x00 always aborts a stuck v2/v3 transfer so recovery
                 * does not require a power cycle. */
                if (data[0] == 0x24u && data[1] == 0x00u) {
                    ow_abort_transfers();
                } else if (data[0] == 0x30u && data[1] == 0x00u) {
                    ow_abort_transfers();
                    v3_active = 1;
                } else if (v3_active && got == 8) {
                    uint8_t vcmd = data[0] & 0x0Fu;
                    uint8_t arg = data[1];
                    if ((data[0] >> 4) != ADB_MOUSE_CONFIG_VERSION_V3) {
                        /* Ignore malformed v3 packets. */
                    } else if (vcmd == 6) {
                        if (gp_profiles_write_active())
                            (void)gp_profiles_write_data(&data[2], 6);
                    } else {
                        ow_abort_transfers();
                        switch (vcmd) {
                        case 0:     /* re-hello / abort */
                        case 1:     /* abort */
                            break;
                        case 2:     /* snapshot read */
                            (void)v3_build_snapshot();
                            break;
                        case 3:     /* profile write begin, arg = custom slot */
                            (void)gp_profiles_write_begin(arg);
                            break;
                        case 7:     /* profile write begin, arg = profile id */
                            (void)gp_profiles_write_begin_id(arg);
                            break;
                        case 8:     /* one 40-byte profile record, arg = id */
                            (void)v3_build_record(arg);
                            break;
                        case 4:     /* set active */
                            if (gp_profiles_set_active(arg) == 0)
                                gp_profiles_mark_dirty();
                            break;
                        case 5: {   /* apply settings */
                            uint8_t scale = data[3];
                            if (scale >= 1 && scale <= 16) {
                                config_right_click = data[2] & 1u;
                                config_scroll_mode =
                                    (uint8_t)((data[2] >> 1) & 1u);
                                config_host_configured = 1;
                                config_mouse_scale = scale;
                                config_pending = 1;
                                gp_profiles_bump_generation();
                            }
                            break;
                        }
                        default:
                            break;
                        }
                    }
                } else if (gp_profiles_write_active()) {
                    (void)gp_profiles_write_data(data, 2);
                } else if ((data[0] >> 4) == ADB_MOUSE_CONFIG_VERSION) {
                    uint8_t cmd = data[0] & 0x0Fu;
                    uint8_t arg = data[1];
                    /* Any new mailbox command aborts a stale/partial response
                     * left behind by an interrupted profile read. */
                    gp_profiles_clear_response();
                    switch (cmd) {
                    case 0:
                        (void)gp_profiles_write_begin(arg);
                        break;
                    case 1:
                        (void)gp_profiles_read_begin(arg);
                        break;
                    case 2:
                        if (gp_profiles_set_active(arg) == 0)
                            gp_profiles_mark_dirty();
                        break;
                    case 3:
                        (void)gp_profiles_summary_begin();
                        break;
                    case 4:     /* explicit clear/abort response mailbox */
                    default:
                        ow_abort_transfers();
                        break;
                    }
                } else {
                    uint8_t version = (uint8_t)(data[0] >> 4);
                    uint8_t scale = data[1];
                    if (version == ADB_MOUSE_CONFIG_WRITE_V1 &&
                        scale >= 1 && scale <= 16) {
                        ow_abort_transfers();
                        config_right_click = data[0] & 1u;
                        config_scroll_mode =
                            (uint8_t)((data[0] >> 1) & 1u);
                        config_host_configured = 1;
                        config_mouse_scale = scale;
                        config_pending = 1;
                        gp_profiles_bump_generation();
                    }
                }
            }
        }
        if (n > 0)
            adb_hal_send_data(reply, n);
        return;
    }
}

int adb_kbd_events_pending(void)
{
    return kbd_ev_count;
}

int adb_mouse_talk_seq(void)
{
    return mouse_talk_seq;
}

int adb_device_srq_wanted(uint8_t cmd)
{
    uint8_t addr = (uint8_t)(cmd >> 4);
    uint8_t op = (uint8_t)((cmd >> 2) & 0x03u);
    uint8_t reg = (uint8_t)(cmd & 0x03u);

    if ((cmd & 0x0Fu) == 0x00u)   /* SendReset: no SRQ */
        return 0;

    int kbd_served = (addr == kbd_addr && op == CMD_TALK && reg == REG0);
    int mouse_served = (addr == mouse_addr && op == CMD_TALK && reg == REG0);

    if (kbd_ev_count > 0 && !kbd_served)
        return 1;
    if (mouse_dirty && !mouse_served)
        return 1;
    return 0;
}

void adb_device_poll(void)
{
    uint8_t cmd;

    if (adb_hal_recv_command(&cmd))
        adb_handle_command(cmd);
}
