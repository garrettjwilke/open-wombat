/*
 * USB host core (M1): direct-attached HID boot keyboard/mouse.
 *
 * Enumerates one device on the root port, selects all HID boot keyboard and
 * mouse interfaces (protocol 1/2, subclass 1), switches them to boot protocol
 * and polls their interrupt IN endpoints. Hub support (the Launch's built-in
 * hub) comes in M2.
 */

#include <stdint.h>

#include "pic32/usb_regs.h"
#include "pic32/usb_otg.h"
#include "pic32/time.h"
#include "usb/usb_host.h"
#include "app/usb_to_adb.h"

#define MAX_HID_IFACES 4
#define CFG_BUF_SIZE 512

#define HID_PROTO_KEYBOARD 1
#define HID_PROTO_MOUSE 2

typedef struct {
    uint8_t present;
    uint8_t protocol;
    uint8_t iface;
    uint8_t ep_in;
    uint16_t mps;
    uint8_t toggle;
} hid_iface_t;

static hid_iface_t hids[MAX_HID_IFACES];
static int nhids;
static uint8_t ep0_mps;
static uint8_t cfg_buf[CFG_BUF_SIZE];
static volatile int host_ready;
static int host_state;      /* 0 = wait for attach, 1 = enumerating/retry */

static int hid_add(uint8_t iface, uint8_t protocol, uint8_t ep_in, uint16_t mps)
{
    for (int i = 0; i < nhids; i++) {
        if (hids[i].iface == iface && hids[i].protocol == protocol)
            return 0;
    }
    if (nhids >= MAX_HID_IFACES)
        return -1;
    hids[nhids].present = 1;
    hids[nhids].protocol = protocol;
    hids[nhids].iface = iface;
    hids[nhids].ep_in = ep_in;
    hids[nhids].mps = mps;
    hids[nhids].toggle = 0;
    nhids++;
    return 0;
}

static int control_in(uint8_t bm, uint8_t req, uint16_t val, uint16_t idx,
                      void *data, uint16_t len)
{
    return usb_otg_control(ep0_mps, bm, req, val, idx, data, len);
}

static int control_out(uint8_t bm, uint8_t req, uint16_t val, uint16_t idx,
                       const void *data, uint16_t len)
{
    return usb_otg_control(ep0_mps, bm, req, val, idx, (void *)data, len);
}

static int enumerate(void)
{
    uint8_t desc[18];
    uint8_t cfg9[9];

    nhids = 0;
    ep0_mps = 8;

    /* First 8 bytes of the device descriptor to learn bMaxPacketSize0. */
    if (control_in(0x80, 6, 0x0100, 0, desc, 8) != 0)
        return -1;
    if (desc[0] < 8 || desc[1] != 1)
        return -1;
    ep0_mps = desc[7];
    if (ep0_mps != 8 && ep0_mps != 16 && ep0_mps != 32 && ep0_mps != 64)
        return -1;

    /* SET_ADDRESS(1) */
    if (control_out(0x00, 5, 1, 0, 0, 0) != 0)
        return -1;
    usb_otg_set_address(1);
    delay_us(2000);

    /* Full device descriptor */
    if (control_in(0x80, 6, 0x0100, 0, desc, sizeof(desc)) != 0)
        return -1;
    if (desc[1] != 1)
        return -1;

    /* Configuration descriptor: header first, then the whole thing. */
    if (control_in(0x80, 6, 0x0200, 0, cfg9, sizeof(cfg9)) != 0)
        return -1;
    if (cfg9[1] != 2 || cfg9[0] < 9)
        return -1;
    uint16_t total = (uint16_t)(cfg9[2] | (cfg9[3] << 8));
    if (total < 9 || total > CFG_BUF_SIZE)
        return -1;
    if (control_in(0x80, 6, 0x0200, 0, cfg_buf, total) != 0)
        return -1;
    if (cfg_buf[1] != 2)
        return -1;

    /* Walk descriptors: find HID boot keyboard/mouse interfaces. */
    uint8_t cur_iface = 0xFF;
    int cur_proto = 0;
    int cur_is_hid_boot = 0;
    uint16_t p = 0;
    while (p + 2 <= total) {
        uint8_t blen = cfg_buf[p];
        uint8_t btype = cfg_buf[p + 1];
        if (blen < 2 || p + blen > total)
            break;
        if (btype == 4 && blen >= 9) {           /* interface */
            cur_iface = cfg_buf[p + 2];
            uint8_t cls = cfg_buf[p + 5];
            uint8_t sub = cfg_buf[p + 6];
            uint8_t proto = cfg_buf[p + 7];
            cur_proto = proto;
            cur_is_hid_boot = (cls == 3 && sub == 1 &&
                               (proto == HID_PROTO_KEYBOARD ||
                                proto == HID_PROTO_MOUSE));
        } else if (btype == 5 && blen >= 7 && cur_is_hid_boot) {
            uint8_t ep_addr = cfg_buf[p + 2];
            uint8_t attrs = cfg_buf[p + 3];
            uint16_t mps = (uint16_t)(cfg_buf[p + 4] |
                                      (cfg_buf[p + 5] << 8));
            if ((ep_addr & 0x80u) && (attrs & 0x03u) == 0x03u) {
                mps &= 0x07FF;
                if (mps > 0 && mps < 64)
                    hid_add(cur_iface, (uint8_t)cur_proto,
                            (uint8_t)(ep_addr & 0x0Fu), mps);
            }
        }
        p = (uint16_t)(p + blen);
    }
    if (nhids == 0)
        return -1;

    /* SET_CONFIGURATION(configuration value 1) */
    if (control_out(0x00, 9, 1, 0, 0, 0) != 0)
        return -1;
    delay_us(2000);

    /* HID class requests for each selected interface. */
    for (int i = 0; i < nhids; i++) {
        uint8_t iface = hids[i].iface;
        if (control_out(0x21, 0x0B, 0, iface, 0, 0) != 0) /* SET_PROTOCOL boot */
            return -1;
        (void)control_out(0x21, 0x0A, 0, iface, 0, 0);   /* SET_IDLE 0 */
    }
    return 0;
}

void usb_host_init(void)
{
    host_ready = 0;
    host_state = 0;
    nhids = 0;
    usb_otg_init();
}

void usb_host_task(void)
{
    if (!host_ready) {
        if (host_state == 0) {
            if (!usb_otg_attach_pending())
                return;
            usb_otg_clear_attach();
            host_state = 1;
        }
        usb_otg_port_reset();
        if (enumerate() != 0) {
            delay_us(50000);
            return;
        }
        host_ready = 1;
        host_state = 2;
    }

    for (int i = 0; i < nhids; i++) {
        uint8_t buf[32];
        uint16_t max = hids[i].mps;
        uint16_t got = 0;

        if (max > sizeof(buf))
            max = sizeof(buf);
        int r = usb_otg_in(hids[i].ep_in, buf, max, &got,
                           hids[i].toggle);
        if (r != USB_OK)
            continue;
        hids[i].toggle ^= 1;
        if (got == 0)
            continue;

        if (hids[i].protocol == HID_PROTO_KEYBOARD) {
            if (got >= 8) {
                uint8_t keys[6];
                for (int k = 0; k < 6; k++)
                    keys[k] = buf[2 + k];
                app_on_keyboard_report(buf[0], keys);
            }
        } else if (hids[i].protocol == HID_PROTO_MOUSE) {
            if (got >= 3)
                app_on_mouse_report(buf[0], (int8_t)buf[1], (int8_t)buf[2]);
        }
    }
}

int usb_host_ready(void)
{
    return host_ready;
}
