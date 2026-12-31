#ifndef USB_USB_HOST_H
#define USB_USB_HOST_H

#include <stdint.h>

void usb_host_init(void);
void usb_host_task(void);
int usb_host_ready(void);

#endif
