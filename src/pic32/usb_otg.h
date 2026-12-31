#ifndef PIC32_USB_OTG_H
#define PIC32_USB_OTG_H

#include <stdint.h>

/* Token results */
#define USB_OK    0
#define USB_NAK   1
#define USB_STALL 2
#define USB_TIMEOUT 3
#define USB_ERROR 4

void usb_otg_init(void);
void usb_otg_port_reset(void);
void usb_otg_set_address(uint8_t addr);
int usb_otg_attach_pending(void);
void usb_otg_clear_attach(void);
int usb_otg_detach_pending(void);
void usb_otg_clear_detach(void);

/* Control transfer on endpoint 0. Returns 0 on success. */
int usb_otg_control(uint8_t mps, uint8_t bmRequestType, uint8_t bRequest,
                    uint16_t wValue, uint16_t wIndex,
                    void *data, uint16_t wLength);

/* Interrupt/bulk IN token. Returns USB_OK and sets *got, or USB_NAK/STALL/... */
int usb_otg_in(uint8_t ep, void *buf, uint16_t maxlen, uint16_t *got,
               int data1);

#endif
