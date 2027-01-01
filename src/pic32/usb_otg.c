/*
 * Polled PIC32MX270 USB OTG host controller driver.
 *
 * In host mode the PIC32 USB module always uses endpoint 0 and the four
 * endpoint-0 buffer descriptors. The BDT entry order used here is:
 *   [0] RX (IN)  even    [1] RX (IN)  odd
 *   [2] TX (OUT/SETUP) even   [3] TX (OUT/SETUP) odd
 * PPBRST is pulsed before every token so the even descriptor is always used.
 * BDT lives at physical 0x4000 (virtual 0xA0004000).
 */

#include <stdint.h>

#include "pic32/usb_regs.h"
#include "pic32/usb_otg.h"
#include "pic32/time.h"
#include "adb/adb_device.h"

#define BDT_PHYS 0x0800u        /* same BDT address the stock firmware uses */

typedef struct {
    volatile uint32_t status;
    volatile uint32_t addr;
} bdt_entry_t;

#define BDT ((volatile bdt_entry_t *)(0xA0000000u + BDT_PHYS))
#define BD_RX_EVEN 0
#define BD_TX_EVEN 2

#define TOKEN_RETRIES 10000

static inline uint32_t phys(const void *p)
{
    return (uint32_t)p & 0x1FFFFFFFu;
}

/* Low-speed targets need LSPD too (stock writes 0x5D/0xDD). Do not rewrite
 * U1ADDR here: re-writing the address register before every token broke
 * keyboard traffic on hardware, so callers set U1ADDR before each transfer. */
static inline void apply_target(void)
{
    U1EP0 = EP_RETRYDIS | EP_CONDIS | EP_RXEN | EP_TXEN | EP_HSHK |
            ((U1ADDR & ADDR_LSPDEN) ? EP_LSPD : 0);
}

static int wait_trn(void)
{
    for (uint32_t i = 0; i < 200000u; i++) {
        /* Keep servicing the bit-banged ADB device while waiting on a USB
         * token. Otherwise hub rescans or stalled USB tokens can block the
         * main loop long enough for the Mac's ADB commands to be missed. */
        adb_device_poll();
        if (U1IR & INT_TRN)
            return 1;
    }
    return 0;
}

static void pp_reset(void)
{
    U1CON |= CON_PPBRST;
    U1CON &= ~CON_PPBRST;
}

static int token_tx(uint8_t pid, uint8_t ep, const void *buf, uint16_t len,
                    int data1)
{
    volatile bdt_entry_t *bd = &BDT[BD_TX_EVEN];
    uint32_t st = ((uint32_t)(len & 0x3FFu) << BD_COUNT_SHIFT);

    if (pid != TOK_PID_SETUP) {
        if (data1)
            st |= BD_DATA01;
        st |= BD_DTS;
    }
    bd->addr = phys(buf);
    bd->status = st;
    pp_reset();
    U1IR = INT_TRN;
    bd->status = st | BD_UOWN;
    apply_target();
    U1TOK = (uint32_t)(pid | (ep & TOK_EP_MASK));

    if (!wait_trn())
        return USB_TIMEOUT;
    (void)U1STAT;
    U1IR = INT_TRN;

    uint32_t res = (bd->status & BD_PID_MASK) >> BD_PID_SHIFT;
    if (res == USB_PID_ACK)
        return USB_OK;
    if (res == USB_PID_NAK)
        return USB_NAK;
    if (res == USB_PID_STALL)
        return USB_STALL;
    return USB_ERROR;
}

static int token_rx(uint8_t ep, void *buf, uint16_t maxlen, uint16_t *got,
                    int data1)
{
    volatile bdt_entry_t *bd = &BDT[BD_RX_EVEN];
    uint32_t st = ((uint32_t)(maxlen & 0x3FFu) << BD_COUNT_SHIFT) | BD_DTS;

    if (data1)
        st |= BD_DATA01;
    bd->addr = phys(buf);
    bd->status = st;
    pp_reset();
    U1IR = INT_TRN;
    bd->status = st | BD_UOWN;
    apply_target();
    U1TOK = (uint32_t)(TOK_PID_IN | (ep & TOK_EP_MASK));

    if (!wait_trn())
        return USB_TIMEOUT;
    (void)U1STAT;
    U1IR = INT_TRN;

    uint32_t v = bd->status;
    uint32_t res = (v & BD_PID_MASK) >> BD_PID_SHIFT;
    if (res == USB_PID_DATA0 || res == USB_PID_DATA1) {
        *got = (uint16_t)((v & BD_COUNT_MASK) >> BD_COUNT_SHIFT);
        return USB_OK;
    }
    if (res == USB_PID_NAK)
        return USB_NAK;
    if (res == USB_PID_STALL)
        return USB_STALL;
    return USB_ERROR;
}

int usb_otg_attach_pending(void)
{
    return (U1IR & INT_ATTACH) != 0;
}

void usb_otg_clear_attach(void)
{
    U1IR = INT_ATTACH;
}

int usb_otg_detach_pending(void)
{
    return (U1IR & INT_DETACH) != 0;
}

void usb_otg_clear_detach(void)
{
    U1IR = INT_DETACH;
}

void usb_otg_init(void)
{
    /* Keep USB interrupt flags updating while polling them (CPU interrupts
     * stay disabled globally in this firmware). */
    U1IE = INT_ATTACH | INT_DETACH;
    U1EIE = 0;
    U1CON = 0;
    U1IR = 0xFF;
    U1EIR = 0xFF;
    U1OTGIR = 0xFF;

    /* Stock ordering: clear pull-up/down/VBUS control bits, power the
     * module, then bring up host mode, then enable the host pulls/VBUS. */
    U1OTGCON &= 0x0Fu;

    U1PWRC |= PWRC_USBPWR;
    for (uint32_t i = 0; i < 200000u; i++) {
        if (!(U1PWRC & PWRC_USBBUSY))
            break;
    }
    delay_us(1000);

    U1CNFG1 = 2;        /* value used by the stock host setup */
    U1SOF = 0x6A;       /* stock host SOF threshold */

    for (int i = 0; i < 4; i++) {
        BDT[i].status = 0;
        BDT[i].addr = 0;
    }
    U1BDTP1 = (uint32_t)((BDT_PHYS >> 8) & 0xFEu);
    U1BDTP2 = (uint32_t)((BDT_PHYS >> 16) & 0xFFu);
    U1BDTP3 = (uint32_t)((BDT_PHYS >> 24) & 0xFFu);

    /* Match the stock host setup for endpoint 0: handshake + both
     * directions, control disable in host mode, hardware NAK retry off. */
    U1EP0 = EP_RETRYDIS | EP_CONDIS | EP_RXEN | EP_TXEN | EP_HSHK;
    U1ADDR = 0;

    /* Start SOF generation in host mode. Without SOFEN, a root device
     * plugged in after boot never raises an attach event and the host sits
     * in the "waiting for USB" state until power cycle. */
    U1CON = CON_HOSTEN | CON_SOFEN;
    U1CON = CON_HOSTEN | CON_SOFEN | CON_PPBRST;
    U1CON = CON_HOSTEN | CON_SOFEN;
    U1OTGCON = OTG_CON_DPPULDWN | OTG_CON_DMPULDWN;
    U1OTGCON |= OTG_CON_VBUSON;
    delay_us(1000);
}

void usb_otg_port_reset(void)
{
    U1ADDR = 0;
    U1CON = CON_HOSTEN | CON_USBRST;
    delay_us(12000);
    /* Start SOF generation once the reset is released. */
    U1CON = CON_HOSTEN | CON_SOFEN;
    delay_us(20000);
    U1IR = 0xFF & ~INT_ATTACH;
}

void usb_otg_set_address(uint8_t addr)
{
    /* Bit 7 is LSPDEN (low-speed next token); bits 6:0 are the address. */
    U1ADDR = (uint32_t)addr;
}

/* One control IN packet on EP0 with retries on NAK. */
static int ctrl_in_packet(uint8_t *buf, uint16_t want, int data1,
                          uint16_t *got)
{
    for (int n = 0; n < TOKEN_RETRIES; n++) {
        int r = token_rx(0, buf, want, got, data1);
        if (r == USB_OK)
            return USB_OK;
        if (r != USB_NAK)
            return r;
    }
    return USB_TIMEOUT;
}

static int ctrl_out_packet(const uint8_t *buf, uint16_t len, int data1)
{
    for (int n = 0; n < TOKEN_RETRIES; n++) {
        int r = token_tx(TOK_PID_OUT, 0, buf, len, data1);
        if (r == USB_OK)
            return USB_OK;
        if (r != USB_NAK)
            return r;
    }
    return USB_TIMEOUT;
}

static int ctrl_in_zlp(int data1)
{
    uint8_t dummy[8];
    uint16_t got;

    return ctrl_in_packet(dummy, sizeof(dummy), data1, &got);
}

int usb_otg_control(uint8_t mps, uint8_t bmRequestType, uint8_t bRequest,
                    uint16_t wValue, uint16_t wIndex,
                    void *data, uint16_t wLength)
{
    uint8_t setup[8];
    uint8_t *p = (uint8_t *)data;
    int r;

    setup[0] = bmRequestType;
    setup[1] = bRequest;
    setup[2] = (uint8_t)(wValue & 0xFF);
    setup[3] = (uint8_t)(wValue >> 8);
    setup[4] = (uint8_t)(wIndex & 0xFF);
    setup[5] = (uint8_t)(wIndex >> 8);
    setup[6] = (uint8_t)(wLength & 0xFF);
    setup[7] = (uint8_t)(wLength >> 8);

    for (int n = 0; n < TOKEN_RETRIES; n++) {
        r = token_tx(TOK_PID_SETUP, 0, setup, 8, 0);
        if (r == USB_OK)
            break;
        if (r != USB_NAK)
            return -1;
    }
    if (r != USB_OK)
        return -1;

    int toggle = 1;

    if (wLength > 0 && (bmRequestType & 0x80)) {
        uint16_t total = 0;

        while (total < wLength) {
            uint16_t want = (uint16_t)(wLength - total);
            uint16_t got = 0;

            if (want > mps)
                want = mps;
            r = ctrl_in_packet(p + total, want, toggle, &got);
            if (r != USB_OK)
                return -1;
            total = (uint16_t)(total + got);
            toggle ^= 1;
            if (got < mps || got < want)
                break;
        }
        if (ctrl_out_packet(setup, 0, 1) != USB_OK)
            return -1;
    } else {
        if (wLength > 0) {
            uint16_t sent = 0;

            while (sent < wLength) {
                uint16_t chunk = (uint16_t)(wLength - sent);
                if (chunk > mps)
                    chunk = mps;
                r = ctrl_out_packet(p + sent, chunk, toggle);
                if (r != USB_OK)
                    return -1;
                sent = (uint16_t)(sent + chunk);
                toggle ^= 1;
            }
        }
        if (ctrl_in_zlp(1) != USB_OK)
            return -1;
    }
    return 0;
}

int usb_otg_in(uint8_t ep, void *buf, uint16_t maxlen, uint16_t *got,
               int data1)
{
    return token_rx(ep, buf, maxlen, got, data1);
}
