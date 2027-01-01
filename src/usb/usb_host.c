/*
 * USB host core (M2): root device + one level of external hub.
 *
 * Enumerates the root port device; if it is a HID boot keyboard/mouse it is
 * used directly (M1 path), if it is a hub it is configured, its ports are
 * powered/reset, and downstream HID boot devices are enumerated on free USB
 * addresses. Hub interrupt IN reports trigger port scanning so connect and
 * disconnect are handled without re-enumerating the whole tree.
 *
 * All transfers are polled; delay_us() services the ADB engine so the Mac
 * keeps seeing ADB devices during longer USB waits.
 */

#include <stdint.h>

#include "pic32/usb_regs.h"
#include "pic32/usb_otg.h"
#include "pic32/time.h"
#include "usb/usb_host.h"
#include "usb/hid_report.h"
#include "app/usb_to_adb.h"

#define MAX_HID_IFACES 8
#define MAX_HUBS 2
#define MAX_ADDR 8                  /* USB addresses 0..7 used here */
#define CFG_BUF_SIZE 512

#define HID_PROTO_KEYBOARD 1
#define HID_PROTO_MOUSE 2

#define HUB_FEATURE_PORT_RESET 4
#define HUB_FEATURE_PORT_POWER 8
#define HUB_FEATURE_C_PORT_CONNECTION 16
#define HUB_FEATURE_C_PORT_RESET 20

#define HID_MODE_BOOT 0
#define HID_MODE_REPORT_MOUSE 1
#define HID_MODE_REPORT_KEYBOARD 2
#define HID_MODE_REPORT_GAMEPAD 3

typedef struct {
    uint8_t present;
    uint8_t addr;
    uint8_t protocol;
    uint8_t iface;
    uint8_t ep_in;
    uint8_t mode;
    uint16_t mps;
    uint8_t toggle;
    uint8_t err_streak;
    hid_report_map_t map;
} hid_iface_t;

typedef struct {
    uint8_t active;
    uint8_t addr;
    uint8_t mps0;
    uint8_t iface;
    uint8_t ep_in;
    uint8_t toggle;
    uint16_t mps;
    uint8_t nports;
    uint8_t port_addr[8];           /* assigned USB address per port, 0 none */
} hub_t;

typedef struct {
    uint8_t found;
    uint8_t iface;
    uint8_t ep_in;
    uint16_t mps;
} hub_cand_t;

typedef struct {
    uint8_t iface;
    uint8_t ep_in;
    uint16_t mps;
    uint16_t report_len;
} hid_rep_cand_t;

static hid_iface_t hids[MAX_HID_IFACES];
static hub_t hubs[MAX_HUBS];
static uint8_t dev_mps[MAX_ADDR];
static uint8_t addr_ls[MAX_ADDR];      /* address is a low-speed device */
static uint8_t addr_used[MAX_ADDR];
static volatile int host_ready;
static int host_state;

/* ---- control helpers (set the target address before every transfer) ---- */
static inline void set_target(uint8_t addr, int low_speed)
{
    usb_otg_set_address((uint8_t)(addr | (low_speed ? ADDR_LSPDEN : 0)));
}

static int ctrl_in(uint8_t addr, uint8_t mps, int low_speed, uint8_t bm,
                   uint8_t req, uint16_t val, uint16_t idx, void *data,
                   uint16_t len)
{
    set_target(addr, low_speed);
    return usb_otg_control(mps, bm, req, val, idx, data, len);
}

static int ctrl_out(uint8_t addr, uint8_t mps, int low_speed, uint8_t bm,
                    uint8_t req, uint16_t val, uint16_t idx, const void *data,
                    uint16_t len)
{
    set_target(addr, low_speed);
    return usb_otg_control(mps, bm, req, val, idx, (void *)data, len);
}

/* ---- address / device bookkeeping ---- */
static uint8_t alloc_addr(void)
{
    for (uint8_t a = 2; a < MAX_ADDR; a++) {
        if (!addr_used[a]) {
            addr_used[a] = 1;
            return a;
        }
    }
    return 0;
}

static void remove_addr(uint8_t addr)
{
    for (int i = 0; i < MAX_HID_IFACES; i++) {
        if (hids[i].present && hids[i].addr == addr) {
            app_hid_detached((uint8_t)i);
            hids[i].present = 0;
        }
    }
    for (int i = 0; i < MAX_HUBS; i++) {
        if (hubs[i].active && hubs[i].addr == addr)
            hubs[i].active = 0;
    }
    if (addr < MAX_ADDR) {
        addr_used[addr] = 0;
        dev_mps[addr] = 0;
        addr_ls[addr] = 0;
    }
}

/* ---- HID interface bookkeeping ---- */
static int hid_add(uint8_t addr, uint8_t iface, uint8_t protocol,
                   uint8_t ep_in, uint16_t mps, uint8_t mode,
                   const hid_report_map_t *map)
{
    for (int i = 0; i < MAX_HID_IFACES; i++) {
        if (hids[i].present && hids[i].addr == addr &&
            hids[i].iface == iface && hids[i].protocol == protocol)
            return 0;
    }
    for (int i = 0; i < MAX_HID_IFACES; i++) {
        if (!hids[i].present) {
            hids[i].present = 1;
            hids[i].addr = addr;
            hids[i].protocol = protocol;
            hids[i].iface = iface;
            hids[i].ep_in = ep_in;
            hids[i].mps = mps;
            hids[i].toggle = 0;
            hids[i].err_streak = 0;
            hids[i].mode = mode;
            if (map)
                hids[i].map = *map;
            else
                hids[i].map.valid = 0;
            app_hid_attached((uint8_t)i, protocol);
            return 0;
        }
    }
    return -1;
}

static hub_t *hub_alloc(void)
{
    for (int i = 0; i < MAX_HUBS; i++) {
        if (!hubs[i].active) {
            for (int p = 0; p < 8; p++)
                hubs[i].port_addr[p] = 0;
            hubs[i].active = 1;
            return &hubs[i];
        }
    }
    return 0;
}

/* Parse configuration descriptors; add HID interfaces for `addr` and fill
 * the hub candidate if `cand` is non-NULL. */
static int parse_config(uint8_t addr, uint16_t total, const uint8_t *cfg,
                        hub_cand_t *cand, hid_rep_cand_t *rc, int *nrc)
{
    uint8_t cur_iface = 0xFF;
    int cur_is_hid = 0;
    int cur_is_hid_boot = 0;
    int cur_is_hub = 0;
    uint8_t cur_proto = 0;
    uint16_t cur_report_len = 0;
    uint16_t p = 0;

    while (p + 2 <= total) {
        uint8_t blen = cfg[p];
        uint8_t btype = cfg[p + 1];
        if (blen < 2 || (uint16_t)(p + blen) > total)
            break;

        if (btype == 4 && blen >= 9) {          /* interface */
            cur_iface = cfg[p + 2];
            uint8_t cls = cfg[p + 5];
            uint8_t sub = cfg[p + 6];
            uint8_t proto = cfg[p + 7];
            cur_proto = proto;
            cur_is_hid = (cls == 3);
            cur_is_hid_boot = (cls == 3 && sub == 1 &&
                               (proto == HID_PROTO_KEYBOARD ||
                                proto == HID_PROTO_MOUSE));
            cur_is_hub = (cls == 9);
            cur_report_len = 0;
            if (cur_is_hub && cand) {
                cand->found = 1;
                cand->iface = cur_iface;
            }
        } else if (btype == 0x21 && blen >= 9 && cur_is_hid) {
            cur_report_len = (uint16_t)(cfg[p + 7] |
                                        (cfg[p + 8] << 8));
        } else if (btype == 5 && blen >= 7) {    /* endpoint */
            uint8_t ep_addr = cfg[p + 2];
            uint8_t attrs = cfg[p + 3];
            uint16_t mps = (uint16_t)(cfg[p + 4] |
                                      (cfg[p + 5] << 8));
            if ((ep_addr & 0x80u) && (attrs & 0x03u) == 0x03u) {
                mps &= 0x07FF;
                uint8_t ep = (uint8_t)(ep_addr & 0x0Fu);
                if (cur_is_hid_boot && mps > 0 && mps <= 64) {
                    if (hid_add(addr, cur_iface, cur_proto, ep, mps,
                                HID_MODE_BOOT, 0) != 0)
                        return -1;
                } else if (cur_is_hid && !cur_is_hid_boot && rc && nrc &&
                           *nrc < MAX_HID_IFACES && mps > 0 && mps <= 64 &&
                           cur_report_len > 0) {
                    rc[*nrc].iface = cur_iface;
                    rc[*nrc].ep_in = ep;
                    rc[*nrc].mps = mps;
                    rc[*nrc].report_len = cur_report_len;
                    (*nrc)++;
                } else if (cur_is_hub && cand) {
                    cand->ep_in = ep;
                    cand->mps = mps;
                }
            }
        }
        p = (uint16_t)(p + blen);
    }
    return 0;
}

/* ---- hub class requests ---- */
static int hub_get_status(hub_t *h, uint8_t port, uint16_t *st, uint16_t *ch)
{
    uint8_t b[4];
    if (ctrl_in(h->addr, h->mps0, 0, 0xA3, 0, 0, port, b, 4) != 0)
        return -1;
    *st = (uint16_t)(b[0] | (b[1] << 8));
    *ch = (uint16_t)(b[2] | (b[3] << 8));
    return 0;
}

static void hub_set_feature(hub_t *h, uint8_t feature, uint8_t port)
{
    (void)ctrl_out(h->addr, h->mps0, 0, 0x23, 3, feature, port, 0, 0);
}

static void hub_clear_feature(hub_t *h, uint8_t feature, uint8_t port)
{
    (void)ctrl_out(h->addr, h->mps0, 0, 0x23, 1, feature, port, 0, 0);
}

static int enumerate_device(uint8_t new_addr, int allow_hub, int low_speed);

static void hub_service_port(hub_t *h, uint8_t port)
{
    uint16_t st = 0, ch = 0;
    if (port == 0 || port > h->nports)
        return;
    if (hub_get_status(h, port, &st, &ch) != 0)
        return;

    uint8_t old = h->port_addr[port - 1];
    if (!(st & 0x0001)) {               /* disconnected */
        if (old) {
            remove_addr(old);
            h->port_addr[port - 1] = 0;
        }
        if (ch & 0x0011)
            hub_clear_feature(h, HUB_FEATURE_C_PORT_CONNECTION, port);
        if (ch & 0x0010)
            hub_clear_feature(h, HUB_FEATURE_C_PORT_RESET, port);
        return;
    }

    /* A connect-change on an already known port means a quick replug
     * happened between polls; reset and enumerate it again. */
    if (old && (ch & 0x0001)) {
        remove_addr(old);
        h->port_addr[port - 1] = 0;
        old = 0;
    }

    if (old == 0) {
        hub_clear_feature(h, HUB_FEATURE_C_PORT_CONNECTION, port);
        hub_clear_feature(h, HUB_FEATURE_C_PORT_RESET, port);
        hub_set_feature(h, HUB_FEATURE_PORT_RESET, port);
        delay_us(20000);
        for (int i = 0; i < 50; i++) {
            if (hub_get_status(h, port, &st, &ch) != 0)
                return;
            if (st & 0x0002)             /* port enabled */
                break;
            delay_us(10000);
        }
        hub_clear_feature(h, HUB_FEATURE_C_PORT_RESET, port);
        hub_clear_feature(h, HUB_FEATURE_C_PORT_CONNECTION, port);
        if (!(st & 0x0001))
            return;
        uint8_t a = alloc_addr();
        if (a == 0)
            return;
        int ls = (st & 0x0200) ? 1 : 0;     /* low-speed device attached */
        if (enumerate_device(a, 0, ls) != 0) {
            addr_used[a] = 0;
            dev_mps[a] = 0;
            return;
        }
        h->port_addr[port - 1] = a;
    } else {
        if (ch & 0x0011)
            hub_clear_feature(h, HUB_FEATURE_C_PORT_CONNECTION, port);
        if (ch & 0x0010)
            hub_clear_feature(h, HUB_FEATURE_C_PORT_RESET, port);
    }
}

/* Periodic poll: detect unplugged devices and enumerate newly connected ones
 * without disturbing already-enumerated devices on other ports. */
static void hub_rescan_port(hub_t *h, uint8_t port)
{
    uint16_t st = 0, ch = 0;
    if (port == 0 || port > h->nports)
        return;
    if (hub_get_status(h, port, &st, &ch) != 0)
        return;
    uint8_t old = h->port_addr[port - 1];
    if (!(st & 0x0001)) {
        if (old) {
            remove_addr(old);
            h->port_addr[port - 1] = 0;
        }
        if (ch & 0x0011)
            hub_clear_feature(h, HUB_FEATURE_C_PORT_CONNECTION, port);
        if (ch & 0x0010)
            hub_clear_feature(h, HUB_FEATURE_C_PORT_RESET, port);
    } else if (old == 0) {
        hub_service_port(h, port);
    }
}

static int hub_start(uint8_t addr, uint8_t mps0, const hub_cand_t *cand)
{
    hub_t *h = hub_alloc();
    if (!h)
        return -1;
    h->addr = addr;
    h->mps0 = mps0;
    h->iface = cand->iface;
    h->ep_in = cand->ep_in;
    h->mps = cand->mps;
    h->toggle = 0;
    h->nports = 0;

    uint8_t hd[32];
    for (int i = 0; i < 32; i++)
        hd[i] = 0;
    if (ctrl_in(addr, mps0, 0, 0xA0, 6, 0x2900, 0, hd, 32) != 0) {
        h->active = 0;
        return -1;
    }
    uint8_t nports = hd[2];
    uint8_t pwr_good = hd[5];
    if (nports == 0 || nports > 8) {
        h->active = 0;
        return -1;
    }
    h->nports = nports;

    for (uint8_t p = 1; p <= nports; p++)
        hub_set_feature(h, HUB_FEATURE_PORT_POWER, p);
    delay_us((uint32_t)pwr_good * 2000u + 2000u);

    /* Initial scan: reset and enumerate every connected port. */
    for (uint8_t p = 1; p <= nports; p++)
        hub_service_port(h, p);
    return 0;
}

static void hub_task(hub_t *h)
{
    if (!h->active || h->ep_in == 0)
        return;
    uint8_t buf[8];
    uint16_t got = 0;
    uint16_t max = h->mps;
    if (max > sizeof(buf))
        max = sizeof(buf);
    usb_otg_set_address(h->addr);
    int r = usb_otg_in(h->ep_in, buf, max, &got, h->toggle);
    if (r != USB_OK)
        return;
    h->toggle ^= 1;
    for (uint16_t i = 0; i < got; i++) {
        uint8_t bits = buf[i];
        for (int b = 0; b < 8; b++) {
            if (bits & (1u << b)) {
                uint8_t port = (uint8_t)(i * 8 + b + 1);
                if (port <= h->nports)
                    hub_service_port(h, port);
            }
        }
    }
}

/* ---- device enumeration ---- */
static int enumerate_device(uint8_t new_addr, int allow_hub, int low_speed)
{
    uint8_t desc[18];
    uint8_t cfg9[9];
    uint8_t cfg_buf[CFG_BUF_SIZE];
    uint16_t total;
    uint8_t mps = 8;
    hub_cand_t cand;
    hid_rep_cand_t rc[MAX_HID_IFACES];
    int nrc = 0;

    cand.found = 0;
    cand.iface = 0;
    cand.ep_in = 0;
    cand.mps = 0;

    if (ctrl_in(0, mps, low_speed, 0x80, 6, 0x0100, 0, desc, 8) != 0)
        return -1;
    if (desc[0] < 8 || desc[1] != 1)
        return -1;
    mps = desc[7];
    if (mps != 8 && mps != 16 && mps != 32 && mps != 64)
        return -1;

    if (ctrl_out(0, mps, low_speed, 0x00, 5, new_addr, 0, 0, 0) != 0)
        return -1;
    usb_otg_set_address(new_addr);
    delay_us(2000);
    addr_used[new_addr] = 1;
    dev_mps[new_addr] = mps;
    addr_ls[new_addr] = low_speed ? 1 : 0;

    if (ctrl_in(new_addr, mps, low_speed, 0x80, 6, 0x0100, 0, desc, sizeof(desc)) != 0)
        goto fail;
    if (desc[1] != 1)
        goto fail;
    if (ctrl_in(new_addr, mps, low_speed, 0x80, 6, 0x0200, 0, cfg9, sizeof(cfg9)) != 0)
        goto fail;
    if (cfg9[1] != 2 || cfg9[0] < 9)
        goto fail;
    total = (uint16_t)(cfg9[2] | (cfg9[3] << 8));
    if (total < 9 || total > CFG_BUF_SIZE)
        goto fail;
    if (ctrl_in(new_addr, mps, low_speed, 0x80, 6, 0x0200, 0, cfg_buf, total) != 0)
        goto fail;
    if (cfg_buf[1] != 2)
        goto fail;
    if (parse_config(new_addr, total, cfg_buf,
                     allow_hub ? &cand : 0, rc, &nrc) != 0)
        goto fail;

    uint8_t cfgval = cfg_buf[5] ? cfg_buf[5] : 1;
    if (ctrl_out(new_addr, mps, low_speed, 0x00, 9, cfgval, 0, 0, 0) != 0)
        goto fail;
    delay_us(2000);

    for (int i = 0; i < MAX_HID_IFACES; i++) {
        if (!hids[i].present || hids[i].addr != new_addr)
            continue;
        if (ctrl_out(new_addr, mps, low_speed, 0x21, 0x0B, 0, hids[i].iface, 0, 0) != 0)
            goto fail;
        /* Keyboards get a 200 ms idle rate (50 * 4 ms) so any missed USB
         * key-up report self-heals before the Mac's 400 ms key repeat starts. */
        uint16_t idle_val = (hids[i].protocol == HID_PROTO_KEYBOARD) ? 0x3200u : 0u;
        (void)ctrl_out(new_addr, mps, low_speed, 0x21, 0x0A, idle_val, hids[i].iface, 0, 0);
    }

    /* Prefer a boot keyboard over extra report-protocol keyboard collections
     * on composite devices (e.g. the Launch's shared media/keyboard HID). */
    int has_boot_keyboard = 0;
    for (int i = 0; i < MAX_HID_IFACES; i++) {
        if (hids[i].present && hids[i].addr == new_addr &&
            hids[i].protocol == HID_PROTO_KEYBOARD &&
            hids[i].mode == HID_MODE_BOOT) {
            has_boot_keyboard = 1;
            break;
        }
    }

    /* Non-boot HID interfaces: fetch the report descriptor and use
     * report-protocol keyboards and mice. Other kinds come later. */
    for (int i = 0; i < nrc; i++) {
        hid_report_map_t map;
        if (rc[i].report_len == 0 || rc[i].report_len > CFG_BUF_SIZE)
            continue;
        if (ctrl_in(new_addr, mps, low_speed, 0x81, 6, 0x2200, rc[i].iface,
                    cfg_buf, rc[i].report_len) != 0)
            continue;
        if (!hid_parse_report_descriptor(cfg_buf, rc[i].report_len, &map))
            continue;
        uint8_t proto, mode;
        if (map.kind == HID_KIND_MOUSE) {
            proto = HID_PROTO_MOUSE;
            mode = HID_MODE_REPORT_MOUSE;
        } else if (map.kind == HID_KIND_KEYBOARD) {
            if (has_boot_keyboard)
                continue;
            proto = HID_PROTO_KEYBOARD;
            mode = HID_MODE_REPORT_KEYBOARD;
        } else if (map.kind == HID_KIND_GAMEPAD) {
            proto = APP_PROTO_GAMEPAD;
            mode = HID_MODE_REPORT_GAMEPAD;
        } else {
            continue;
        }
        if (hid_add(new_addr, rc[i].iface, proto, rc[i].ep_in,
                    rc[i].mps, mode, &map) != 0)
            goto fail;
        (void)ctrl_out(new_addr, mps, low_speed, 0x21, 0x0B, 1, rc[i].iface,
                       0, 0);   /* SET_PROTOCOL(report) */
        uint16_t idle_val = (proto == HID_PROTO_KEYBOARD) ? 0x3200u : 0u;
        (void)ctrl_out(new_addr, mps, low_speed, 0x21, 0x0A, idle_val, rc[i].iface,
                       0, 0);   /* SET_IDLE (200 ms for keyboards, 0 otherwise) */
    }

    if (cand.found && allow_hub) {
        if (hub_start(new_addr, mps, &cand) != 0)
            goto fail;
    }
    return 0;

fail:
    remove_addr(new_addr);
    return -1;
}

void usb_host_init(void)
{
    host_ready = 0;
    host_state = 0;
    for (int i = 0; i < MAX_HID_IFACES; i++)
        hids[i].present = 0;
    for (int i = 0; i < MAX_HUBS; i++)
        hubs[i].active = 0;
    for (int i = 0; i < MAX_ADDR; i++) {
        addr_used[i] = 0;
        dev_mps[i] = 0;
        addr_ls[i] = 0;
    }
    addr_used[1] = 1;
    usb_otg_init();
}

static void host_clear_all(void)
{
    for (int i = 0; i < MAX_HID_IFACES; i++) {
        if (hids[i].present) {
            app_hid_detached((uint8_t)i);
            hids[i].present = 0;
        }
    }
    for (int i = 0; i < MAX_HUBS; i++)
        hubs[i].active = 0;
    for (int i = 0; i < MAX_ADDR; i++) {
        addr_used[i] = 0;
        dev_mps[i] = 0;
        addr_ls[i] = 0;
    }
    addr_used[1] = 1;
    host_ready = 0;
    host_state = 1;             /* retry reset/enumeration until it returns */
}

void usb_host_task(void)
{
    if (host_ready && usb_otg_detach_pending()) {
        usb_otg_clear_detach();
        host_clear_all();
        return;
    }

    if (!host_ready) {
        if (host_state == 0) {
            if (!usb_otg_attach_pending())
                return;
            usb_otg_clear_attach();
            host_state = 1;
        }
        usb_otg_port_reset();
        addr_used[1] = 1;
        if (enumerate_device(1, 1, 0) != 0) {
            addr_used[1] = 1;
            delay_us(50000);
            return;
        }
        host_ready = 1;
        host_state = 2;
    }

    /* Poll HID interrupt IN endpoints on all devices. */
    for (int i = 0; i < MAX_HID_IFACES; i++) {
        if (!hids[i].present)
            continue;
        uint8_t buf[64];
        uint16_t max = hids[i].mps;
        uint16_t got = 0;
        if (max > sizeof(buf))
            max = sizeof(buf);
        set_target(hids[i].addr, addr_ls[hids[i].addr]);
        int r = usb_otg_in(hids[i].ep_in, buf, max, &got, hids[i].toggle);
        if (r != USB_OK) {
            if (r == USB_ERROR) {
                if (++hids[i].err_streak >= 2) {
                    hids[i].toggle ^= 1;
                    hids[i].err_streak = 0;
                }
            } else if (r == USB_NAK) {
                hids[i].err_streak = 0;
            }
            continue;
        }
        hids[i].err_streak = 0;
        hids[i].toggle ^= 1;
        if (got == 0)
            continue;

        if (hids[i].mode == HID_MODE_REPORT_MOUSE) {
            hid_mouse_report_t mr;
            if (hid_decode_mouse_report(&hids[i].map, buf, got, &mr))
                app_on_mouse_report((uint8_t)i, (uint8_t)mr.buttons,
                                    mr.dx, mr.dy, (int)mr.wheel);
        } else if (hids[i].mode == HID_MODE_REPORT_KEYBOARD) {
            uint8_t mods;
            uint8_t bitmap[16];
            if (hid_decode_keyboard_report(&hids[i].map, buf, got, &mods,
                                           bitmap))
                app_on_keyboard_bitmap((uint8_t)i, mods, bitmap);
        } else if (hids[i].mode == HID_MODE_REPORT_GAMEPAD) {
            hid_gamepad_report_t gr;
            if (hid_decode_gamepad_report(&hids[i].map, buf, got, &gr))
                app_on_gamepad_report((uint8_t)i, &gr);
        } else if (hids[i].protocol == HID_PROTO_KEYBOARD) {
            if (got >= 8) {
                uint8_t keys[6];
                for (int k = 0; k < 6; k++)
                    keys[k] = buf[2 + k];
                app_on_keyboard_report((uint8_t)i, buf[0], keys);
            }
        } else if (hids[i].protocol == HID_PROTO_MOUSE) {
            if (got >= 3) {
                int wheel = (got >= 4) ? (int)(int8_t)buf[3] : 0;
                app_on_mouse_report((uint8_t)i, buf[0], (int8_t)buf[1],
                                    (int8_t)buf[2], wheel);
            }
        }
    }

    for (int i = 0; i < MAX_HUBS; i++)
        hub_task(&hubs[i]);

    /* Periodic safety rescan: catches ports that became ready after the
     * Launch's own hub bring-up, or hub change reports we missed. */
    static uint32_t next_rescan;
    uint32_t now = time_us();
    if ((int32_t)(now - next_rescan) >= 0) {
        next_rescan = now + 500000u;    /* every 500 ms */
        for (int i = 0; i < MAX_HUBS; i++) {
            hub_t *h = &hubs[i];
            if (!h->active)
                continue;
            for (uint8_t p = 1; p <= h->nports; p++)
                hub_rescan_port(h, p);
        }
    }
}

int usb_host_ready(void)
{
    return host_ready;
}

int usb_host_stage(void)
{
    if (host_ready)
        return 2;
    return host_state == 0 ? 0 : 1;
}

int usb_host_hid_count(void)
{
    int n = 0;
    for (int i = 0; i < MAX_HID_IFACES; i++) {
        if (hids[i].present)
            n++;
    }
    return n;
}

int usb_host_mouse_count(void)
{
    int n = 0;
    for (int i = 0; i < MAX_HID_IFACES; i++) {
        if (hids[i].present && hids[i].protocol == HID_PROTO_MOUSE)
            n++;
    }
    return n;
}
