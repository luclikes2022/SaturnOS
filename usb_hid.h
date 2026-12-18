#ifndef USB_HID_H
#define USB_HID_H

#include <stdint.h>

void    usb_hid_init(void);
void    usb_hid_poll(void);
uint8_t usb_hid_get_key(void);
int     usb_hid_get_mouse(int *dx, int *dy, uint8_t *buttons);

#endif
