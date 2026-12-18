#include "xhci.h"
#include <stddef.h>

#define MAX_SLOTS 8
#define RING_LEN  64

#define TRB_NORMAL      1
#define TRB_SETUP       2
#define TRB_DATA        3
#define TRB_STATUS      4
#define TRB_LINK        6
#define TRB_ENABLE_SLOT 9
#define TRB_ADDR_DEV    11
#define TRB_CFG_EP      12
#define TRB_XFER_EVENT  32
#define TRB_CMD_COMP    33

typedef struct {
    uint64_t addr;
    uint32_t size;
    uint32_t rsvd;
} __attribute__((packed)) xhci_erst_entry_t;

static uint64_t dcbaa[MAX_SLOTS + 1]               __attribute__((aligned(64)));
static uint32_t dev_ctx[MAX_SLOTS + 1][32 * 8]     __attribute__((aligned(64)));
static uint32_t input_ctx[33 * 8]                  __attribute__((aligned(64)));
static xhci_trb_t cmd_ring[RING_LEN]               __attribute__((aligned(64)));
static xhci_trb_t evt_ring[RING_LEN]               __attribute__((aligned(64)));
static xhci_erst_entry_t erst[1]                   __attribute__((aligned(64)));
static xhci_trb_t ep0_ring[MAX_SLOTS + 1][RING_LEN] __attribute__((aligned(64)));
static xhci_trb_t int_ring[MAX_SLOTS + 1][RING_LEN] __attribute__((aligned(64)));
static uint8_t desc_buf[256]                       __attribute__((aligned(64)));

static uint32_t cmd_enq = 0, cmd_ccs = 1;
static uint32_t evt_deq = 0, evt_ccs = 1;
static uint32_t ep0_enq[MAX_SLOTS + 1], ep0_ccs[MAX_SLOTS + 1];
static uint32_t int_enq[MAX_SLOTS + 1], int_ccs[MAX_SLOTS + 1];

static volatile uint8_t  *cap_base = 0;
static volatile uint32_t *op_base  = 0;
static volatile uint32_t *rt_base  = 0;
static volatile uint32_t *db_base  = 0;
static uint8_t max_ports = 0;
static uint8_t ctx_size  = 32;

static xhci_usb_dev_t usb_devs[MAX_SLOTS];
static int usb_dev_num = 0;

static inline void outl(uint16_t p, uint32_t v) { __asm__ volatile ("outl %0, %1" : : "a"(v), "Nd"(p)); }
static inline uint32_t inl(uint16_t p) { uint32_t r; __asm__ volatile ("inl %1, %0" : "=a"(r) : "Nd"(p)); return r; }

static uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off) {
    uint32_t addr = (1U << 31) | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) | ((uint32_t)func << 8) | (off & 0xFC);
    outl(0xCF8, addr);
    return inl(0xCFC);
}

static void pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint32_t val) {
    uint32_t addr = (1U << 31) | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) | ((uint32_t)func << 8) | (off & 0xFC);
    outl(0xCF8, addr);
    outl(0xCFC, val);
}

static void mem_zero(void *dst, size_t n) {
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) p[i] = 0;
}

static void delay_loops(volatile uint32_t count) {
    while (count--) __asm__ volatile ("nop");
}

static int xhci_err = 0;
int xhci_get_err(void) { return xhci_err; }

static uint32_t find_xhci_bar(void) {
    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t dev = 0; dev < 32; dev++) {
            for (uint8_t fn = 0; fn < 8; fn++) {
                uint32_t id = pci_read32(bus, dev, fn, 0x00);
                if ((id & 0xFFFF) == 0xFFFF) {
                    if (fn == 0) break;
                    continue;
                }
                uint32_t cls = pci_read32(bus, dev, fn, 0x08);
                if (((cls >> 24) & 0xFF) == 0x0C && ((cls >> 16) & 0xFF) == 0x03 && ((cls >> 8) & 0xFF) == 0x30) {
                    uint32_t bar0 = pci_read32(bus, dev, fn, 0x10);
                    uint32_t bar1 = pci_read32(bus, dev, fn, 0x14);

                    // If OVMF placed 64-bit BAR0 above 4GB, relocate it below 4GB for 32-bit kernel
                    if ((bar0 & 0x04) && bar1 != 0) {
                        uint32_t cmd = pci_read32(bus, dev, fn, 0x04);
                        pci_write32(bus, dev, fn, 0x04, cmd & ~0x02U);
                        pci_write32(bus, dev, fn, 0x10, 0xFEBF0000U);
                        pci_write32(bus, dev, fn, 0x14, 0x00000000U);
                    }

                    uint32_t cmd = pci_read32(bus, dev, fn, 0x04);
                    pci_write32(bus, dev, fn, 0x04, cmd | 0x06);
                    return pci_read32(bus, dev, fn, 0x10) & ~0xFU;
                }
            }
        }
    }
    return 0;
}

static void ring_doorbell(uint8_t slot, uint32_t target) {
    db_base[slot] = target;
}

static void push_trb(xhci_trb_t *ring, uint32_t *enq, uint32_t *ccs, uint32_t lo, uint32_t hi, uint32_t status, uint32_t ctrl) {
    uint32_t idx = *enq;
    ring[idx].param_lo = lo;
    ring[idx].param_hi = hi;
    ring[idx].status   = status;
    ring[idx].ctrl     = (ctrl & ~1U) | (*ccs & 1U);

    idx++;
    if (idx == RING_LEN - 1) {
        ring[idx].param_lo = (uint32_t)(uintptr_t)&ring[0];
        ring[idx].param_hi = 0;
        ring[idx].status   = 0;
        ring[idx].ctrl     = (TRB_LINK << 10) | (1U << 1) | (*ccs & 1U);
        idx = 0;
        *ccs ^= 1;
    }
    *enq = idx;
}

static int wait_event(uint32_t want_type, uint8_t want_slot, uint8_t *out_slot, uint8_t *out_code) {
    int timeout = 5000000;
    while (--timeout > 0) {
        xhci_trb_t *ev = &evt_ring[evt_deq];
        if ((ev->ctrl & 1U) == evt_ccs) {
            uint32_t type = (ev->ctrl >> 10) & 0x3F;
            uint8_t  slot = (ev->ctrl >> 24) & 0xFF;
            uint8_t  code = (ev->status >> 24) & 0xFF;

            evt_deq++;
            if (evt_deq == RING_LEN) {
                evt_deq = 0;
                evt_ccs ^= 1;
            }
            uint32_t erdp = (uint32_t)(uintptr_t)&evt_ring[evt_deq];
            rt_base[8 + 6] = erdp | (1U << 3);
            rt_base[8 + 7] = 0;

            if (type == want_type && (want_slot == 0 || slot == want_slot)) {
                if (out_slot) *out_slot = slot;
                if (out_code) *out_code = code;
                return (code == 1 || code == 13);
            }
        }
    }
    return 0;
}

int xhci_control_in(uint8_t slot, uint8_t req_type, uint8_t req, uint16_t val, uint16_t idx, void *buf, uint16_t len) {
    uint32_t setup_lo = req_type | ((uint32_t)req << 8) | ((uint32_t)val << 16);
    uint32_t setup_hi = idx | ((uint32_t)len << 16);

    push_trb(ep0_ring[slot], &ep0_enq[slot], &ep0_ccs[slot],
             setup_lo, setup_hi, 8, (TRB_SETUP << 10) | (1U << 6) | (3U << 16));
    push_trb(ep0_ring[slot], &ep0_enq[slot], &ep0_ccs[slot],
             (uint32_t)(uintptr_t)buf, 0, len, (TRB_DATA << 10) | (1U << 16));
    push_trb(ep0_ring[slot], &ep0_enq[slot], &ep0_ccs[slot],
             0, 0, 0, (TRB_STATUS << 10) | (1U << 5));

    ring_doorbell(slot, 1);
    return wait_event(TRB_XFER_EVENT, slot, NULL, NULL);
}

int xhci_control_out(uint8_t slot, uint8_t req_type, uint8_t req, uint16_t val, uint16_t idx) {
    uint32_t setup_lo = req_type | ((uint32_t)req << 8) | ((uint32_t)val << 16);
    uint32_t setup_hi = idx;

    push_trb(ep0_ring[slot], &ep0_enq[slot], &ep0_ccs[slot],
             setup_lo, setup_hi, 8, (TRB_SETUP << 10) | (1U << 6));
    push_trb(ep0_ring[slot], &ep0_enq[slot], &ep0_ccs[slot],
             0, 0, 0, (TRB_STATUS << 10) | (1U << 16) | (1U << 5));

    ring_doorbell(slot, 1);
    return wait_event(TRB_XFER_EVENT, slot, NULL, NULL);
}

void xhci_queue_intr_in(uint8_t slot, void *buf, uint16_t len) {
    xhci_usb_dev_t *dev = NULL;
    for (int i = 0; i < usb_dev_num; i++) {
        if (usb_devs[i].slot_id == slot) { dev = &usb_devs[i]; break; }
    }
    if (!dev) return;

    push_trb(int_ring[slot], &int_enq[slot], &int_ccs[slot],
             (uint32_t)(uintptr_t)buf, 0, len, (TRB_NORMAL << 10) | (1U << 5) | (1U << 2));
    ring_doorbell(slot, dev->ep_in_dci);
}

int xhci_poll_intr_in(uint8_t *out_slot) {
    if (!rt_base) return 0;
    xhci_trb_t *ev = &evt_ring[evt_deq];
    if ((ev->ctrl & 1U) != evt_ccs) return 0;

    uint32_t type = (ev->ctrl >> 10) & 0x3F;
    uint8_t  slot = (ev->ctrl >> 24) & 0xFF;

    evt_deq++;
    if (evt_deq == RING_LEN) {
        evt_deq = 0;
        evt_ccs ^= 1;
    }
    uint32_t erdp = (uint32_t)(uintptr_t)&evt_ring[evt_deq];
    rt_base[8 + 6] = erdp | (1U << 3);
    rt_base[8 + 7] = 0;

    if (type == TRB_XFER_EVENT) {
        if (out_slot) *out_slot = slot;
        return 1;
    }
    return 0;
}
static uint32_t *ctx_entry(uint32_t *base, uint32_t index) {
    return (uint32_t *)((uint8_t *)base + index * ctx_size);
}

static uint8_t interval_to_xhci(uint8_t speed, uint8_t bInterval) {
    if (speed >= 3) return (bInterval > 0 && bInterval <= 16) ? (bInterval - 1) : 3;
    uint32_t frames = (bInterval ? bInterval : 10) * 8;
    uint8_t exp = 3;
    while ((1U << (exp + 1)) <= frames && exp < 10) exp++;
    return exp;
}

static void setup_port_device(uint8_t port, uint8_t speed) {
    push_trb(cmd_ring, &cmd_enq, &cmd_ccs, 0, 0, 0, (TRB_ENABLE_SLOT << 10));
    ring_doorbell(0, 0);

    uint8_t slot = 0;
    if (!wait_event(TRB_CMD_COMP, 0, &slot, NULL) || slot == 0 || slot > MAX_SLOTS) return;

    mem_zero(dev_ctx[slot], sizeof(dev_ctx[slot]));
    mem_zero(input_ctx, sizeof(input_ctx));
    mem_zero(ep0_ring[slot], sizeof(ep0_ring[slot]));
    ep0_enq[slot] = 0;
    ep0_ccs[slot] = 1;
    dcbaa[slot] = (uint32_t)(uintptr_t)dev_ctx[slot];

    uint16_t mps0 = (speed == 4) ? 512 : (speed == 3 ? 64 : 8);

    uint32_t *icc = ctx_entry(input_ctx, 0);
    icc[1] = 0x03;

    uint32_t *sc = ctx_entry(input_ctx, 1);
    sc[0] = (1U << 27) | ((uint32_t)speed << 20);
    sc[1] = ((uint32_t)port << 16);

    uint32_t *ep0 = ctx_entry(input_ctx, 2);
    ep0[1] = (3U << 1) | (4U << 3) | ((uint32_t)mps0 << 16);
    ep0[2] = (uint32_t)(uintptr_t)&ep0_ring[slot][0] | 1U;
    ep0[3] = 0;
    ep0[4] = 8;

    push_trb(cmd_ring, &cmd_enq, &cmd_ccs, (uint32_t)(uintptr_t)input_ctx, 0, 0,
             (TRB_ADDR_DEV << 10) | ((uint32_t)slot << 24));
    ring_doorbell(0, 0);
    if (!wait_event(TRB_CMD_COMP, 0, NULL, NULL)) return;

        mem_zero(desc_buf, sizeof(desc_buf));
    if (!xhci_control_in(slot, 0x80, 6, (1 << 8) | 0, 0, desc_buf, 8)) return;

    mem_zero(desc_buf, sizeof(desc_buf));
    if (!xhci_control_in(slot, 0x80, 6, (2 << 8) | 0, 0, desc_buf, 9)) return;
    uint16_t total_len = desc_buf[2] | (desc_buf[3] << 8);

    if (total_len > sizeof(desc_buf)) total_len = sizeof(desc_buf);
    if (!xhci_control_in(slot, 0x80, 6, (2 << 8) | 0, 0, desc_buf, total_len)) return;

    uint8_t cfg_val = desc_buf[5];
    uint8_t cur_if = 0, cur_proto = 0, found_hid = 0;
    uint8_t ep_addr = 0, ep_interval = 10;
    uint16_t ep_mps = 8;

    uint16_t off = 0;
    while (off + 2 <= total_len) {
        uint8_t dlen  = desc_buf[off];
        uint8_t dtype = desc_buf[off + 1];
        if (dlen == 0) break;

        if (dtype == 4 && dlen >= 9) {
            uint8_t if_num   = desc_buf[off + 2];
            uint8_t if_class = desc_buf[off + 5];
            uint8_t if_sub   = desc_buf[off + 6];
            uint8_t if_proto = desc_buf[off + 7];
            if (if_class == 3 && if_sub == 1 && (if_proto == 1 || if_proto == 2)) {
                cur_if    = if_num;
                cur_proto = if_proto;
                found_hid = 1;
            } else {
                found_hid = 0;
            }
        } else if (dtype == 5 && dlen >= 7 && found_hid) {
            uint8_t addr = desc_buf[off + 2];
            uint8_t attr = desc_buf[off + 3];
            if ((addr & 0x80) && (attr & 0x03) == 3) {
                ep_addr     = addr;
                ep_mps      = desc_buf[off + 4] | (desc_buf[off + 5] << 8);
                ep_interval = desc_buf[off + 6];
                break;
            }
        }
        off += dlen;
    }

    if (!found_hid || ep_addr == 0) return;

    if (!xhci_control_out(slot, 0x00, 9, cfg_val, 0)) return;
    xhci_control_out(slot, 0x21, 0x0B, 0, cur_if);

    uint8_t ep_num = ep_addr & 0x0F;
    uint8_t dci    = ep_num * 2 + 1;

    mem_zero(input_ctx, sizeof(input_ctx));
    mem_zero(int_ring[slot], sizeof(int_ring[slot]));
    int_enq[slot] = 0;
    int_ccs[slot] = 1;

    icc = ctx_entry(input_ctx, 0);
    icc[1] = (1U << 0) | (1U << dci);

    sc = ctx_entry(input_ctx, 1);
    sc[0] = ((uint32_t)dci << 27) | ((uint32_t)speed << 20);
    sc[1] = ((uint32_t)port << 16);

    uint32_t *ep_in = ctx_entry(input_ctx, dci + 1);
    uint8_t xhci_int = interval_to_xhci(speed, ep_interval);
    ep_in[0] = ((uint32_t)xhci_int << 16);
    ep_in[1] = (3U << 1) | (7U << 3) | ((uint32_t)ep_mps << 16);
    ep_in[2] = (uint32_t)(uintptr_t)&int_ring[slot][0] | 1U;
    ep_in[3] = 0;
    ep_in[4] = ep_mps;

    push_trb(cmd_ring, &cmd_enq, &cmd_ccs, (uint32_t)(uintptr_t)input_ctx, 0, 0,
             (TRB_CFG_EP << 10) | ((uint32_t)slot << 24));
    ring_doorbell(0, 0);
    if (!wait_event(TRB_CMD_COMP, 0, NULL, NULL)) return;

    if (usb_dev_num < MAX_SLOTS) {
        usb_devs[usb_dev_num].slot_id      = slot;
        usb_devs[usb_dev_num].port_id      = port;
        usb_devs[usb_dev_num].speed        = speed;
        usb_devs[usb_dev_num].ep_in_dci    = dci;
        usb_devs[usb_dev_num].max_pkt      = ep_mps;
        usb_devs[usb_dev_num].interval     = ep_interval;
        usb_devs[usb_dev_num].hid_protocol = cur_proto;
        usb_dev_num++;
    }
}

int xhci_init(void) {
    xhci_err = 0;
    uint32_t bar = find_xhci_bar();
    if (!bar) { xhci_err = 1; return 0; }

    cap_base = (volatile uint8_t *)(uintptr_t)bar;
    uint8_t cap_len  = cap_base[0];
    uint32_t hcs1    = *(volatile uint32_t *)(cap_base + 0x04);
    uint32_t hcc1    = *(volatile uint32_t *)(cap_base + 0x10);
    uint32_t dboff   = *(volatile uint32_t *)(cap_base + 0x14) & ~0x3U;
    uint32_t rtsoff  = *(volatile uint32_t *)(cap_base + 0x18) & ~0x1FU;

    max_ports = (hcs1 >> 24) & 0xFF;
    ctx_size  = (hcc1 & (1U << 2)) ? 64 : 32;

    op_base = (volatile uint32_t *)(cap_base + cap_len);
    db_base = (volatile uint32_t *)(cap_base + dboff);
    rt_base = (volatile uint32_t *)(cap_base + rtsoff);

    op_base[0] &= ~1U;
    int t = 1000000;
    while (!(op_base[1] & 1U) && --t > 0);

    op_base[0] |= (1U << 1);
    t = 1000000;
    while ((op_base[0] & (1U << 1)) && --t > 0);
    while ((op_base[1] & (1U << 11)) && --t > 0);

    op_base[14] = MAX_SLOTS;

    mem_zero(dcbaa, sizeof(dcbaa));
    op_base[12] = (uint32_t)(uintptr_t)dcbaa;
    op_base[13] = 0;

    mem_zero(cmd_ring, sizeof(cmd_ring));
    cmd_enq = 0;
    cmd_ccs = 1;
    op_base[6] = (uint32_t)(uintptr_t)&cmd_ring[0] | 1U;
    op_base[7] = 0;

    mem_zero(evt_ring, sizeof(evt_ring));
    mem_zero(erst, sizeof(erst));
    evt_deq = 0;
    evt_ccs = 1;
    erst[0].addr = (uint32_t)(uintptr_t)&evt_ring[0];
    erst[0].size = RING_LEN;

    rt_base[8 + 2] = 1;
    rt_base[8 + 6] = (uint32_t)(uintptr_t)&evt_ring[0];
    rt_base[8 + 7] = 0;
    rt_base[8 + 4] = (uint32_t)(uintptr_t)&erst[0];
    rt_base[8 + 5] = 0;

    op_base[0] |= 1U;
    delay_loops(5000000);

    usb_dev_num = 0;
    int seen_port = 0;
    for (uint8_t p = 1; p <= max_ports; p++) {
        volatile uint32_t *portsc = &op_base[256 + (p - 1) * 4];
        uint32_t v = *portsc;
        if (!(v & (1U << 9))) {
            *portsc = (v & 0x0E00C3E0U) | (1U << 9); // Power port on
            delay_loops(1000000);
            v = *portsc;
        }
        if (!(v & 1U)) continue;
        seen_port = 1;

        *portsc = (v & 0x0E00C3E0U) | (1U << 4);
        t = 1000000;
        while ((*portsc & (1U << 4)) && --t > 0);
        delay_loops(1000000);

        v = *portsc;
        if (v & (1U << 1)) {
            uint8_t speed = (v >> 10) & 0x0F;
            setup_port_device(p, speed);
        }
    }

    if (usb_dev_num == 0) {
        xhci_err = seen_port ? 3 : 2;
        return 0;
    }
    return 1;
}


int xhci_dev_count(void) {
    return usb_dev_num;
}

xhci_usb_dev_t *xhci_get_dev(int index) {
    if (index < 0 || index >= usb_dev_num) return NULL;
    return &usb_devs[index];
}
