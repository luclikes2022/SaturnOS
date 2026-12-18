#ifndef XHCI_H
#define XHCI_H

#include <stdint.h>

typedef struct {
    uint32_t param_lo;
    uint32_t param_hi;
    uint32_t status;
    uint32_t ctrl;
} __attribute__((packed)) xhci_trb_t;

typedef struct {
    uint8_t  slot_id;
    uint8_t  port_id;
    uint8_t  speed;
    uint8_t  ep_in_dci;
    uint16_t max_pkt;
    uint8_t  interval;
    uint8_t  hid_protocol; // 1 = keyboard, 2 = mouse
} xhci_usb_dev_t;

int  xhci_init(void);
int  xhci_control_in(uint8_t slot, uint8_t req_type, uint8_t req, uint16_t val, uint16_t idx, void *buf, uint16_t len);
int  xhci_control_out(uint8_t slot, uint8_t req_type, uint8_t req, uint16_t val, uint16_t idx);
void xhci_queue_intr_in(uint8_t slot, void *buf, uint16_t len);
int  xhci_poll_intr_in(uint8_t *out_slot);

int  xhci_dev_count(void);
xhci_usb_dev_t *xhci_get_dev(int index);
int xhci_get_err(void);

#endif
