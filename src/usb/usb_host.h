#ifndef USB_USB_HOST_H
#define USB_USB_HOST_H

#include <stdint.h>

void usb_host_init(void);
void usb_host_task(void);
int usb_host_ready(void);

/* 0 = waiting for attach, 1 = resetting/enumerating/retrying, 2 = ready */
int usb_host_stage(void);

/* Number of active HID boot keyboard/mouse interfaces. */
int usb_host_hid_count(void);
int usb_host_mouse_count(void);

#endif
