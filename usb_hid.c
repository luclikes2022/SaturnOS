#include "usb_hid.h"
#include "xhci.h"

static uint8_t kbd_slot = 0;
static uint8_t mouse_slot = 0;

static uint8_t kbd_buf[8]   __attribute__((aligned(64)));
static uint8_t mouse_buf[8] __attribute__((aligned(64)));
static uint8_t prev_keys[6];

static uint8_t key_queue[32];
static uint8_t kq_head = 0, kq_tail = 0;

static int acc_dx = 0, acc_dy = 0;
static uint8_t mouse_btns = 0;
static int mouse_updated = 0;

static const char hid_lower[128] = {
    [0x04]='a',[0x05]='b',[0x06]='c',[0x07]='d',[0x08]='e',[0x09]='f',
    [0x0A]='g',[0x0B]='h',[0x0C]='i',[0x0D]='j',[0x0E]='k',[0x0F]='l',
    [0x10]='m',[0x11]='n',[0x12]='o',[0x13]='p',[0x14]='q',[0x15]='r',
    [0x16]='s',[0x17]='t',[0x18]='u',[0x19]='v',[0x1A]='w',[0x1B]='x',
    [0x1C]='y',[0x1D]='z',[0x1E]='1',[0x1F]='2',[0x20]='3',[0x21]='4',
    [0x22]='5',[0x23]='6',[0x24]='7',[0x25]='8',[0x26]='9',[0x27]='0',
    [0x28]='\n',[0x29]=27,[0x2A]='\b',[0x2B]='\t',[0x2C]=' ',[0x2D]='-',
    [0x2E]='=',[0x2F]='[',[0x30]=']',[0x31]='\\',[0x33]=';',[0x34]='\'',
    [0x35]='`',[0x36]=',',[0x37]='.',[0x38]='/'
};

static const char hid_upper[128] = {
    [0x04]='A',[0x05]='B',[0x06]='C',[0x07]='D',[0x08]='E',[0x09]='F',
    [0x0A]='G',[0x0B]='H',[0x0C]='I',[0x0D]='J',[0x0E]='K',[0x0F]='L',
    [0x10]='M',[0x11]='N',[0x12]='O',[0x13]='P',[0x14]='Q',[0x15]='R',
    [0x16]='S',[0x17]='T',[0x18]='U',[0x19]='V',[0x1A]='W',[0x1B]='X',
    [0x1C]='Y',[0x1D]='Z',[0x1E]='!',[0x1F]='@',[0x20]='#',[0x21]='$',
    [0x22]='%',[0x23]='^',[0x24]='&',[0x25]='*',[0x26]='(',[0x27]=')',
    [0x28]='\n',[0x29]=27,[0x2A]='\b',[0x2B]='\t',[0x2C]=' ',[0x2D]='_',
    [0x2E]='+',[0x2F]='{',[0x30]='}',[0x31]='|',[0x33]=':',[0x34]='"',
    [0x35]='~',[0x36]='<',[0x37]='>',[0x38]='?'
};

static void push_key(uint8_t ch) {
    if (!ch) return;
    uint8_t next = (kq_head + 1) & 31;
    if (next != kq_tail) {
        key_queue[kq_head] = ch;
        kq_head = next;
    }
}

void usb_hid_init(void) {
    kbd_slot = 0;
    mouse_slot = 0;
    int count = xhci_dev_count();
    for (int i = 0; i < count; i++) {
        xhci_usb_dev_t *d = xhci_get_dev(i);
        if (!d) continue;
        if (d->hid_protocol == 1 && !kbd_slot) {
            kbd_slot = d->slot_id;
            xhci_queue_intr_in(kbd_slot, kbd_buf, 8);
        } else if (d->hid_protocol == 2 && !mouse_slot) {
            mouse_slot = d->slot_id;
            xhci_queue_intr_in(mouse_slot, mouse_buf, 4);
        }
    }
}

void usb_hid_poll(void) {
    uint8_t slot = 0;
    while (xhci_poll_intr_in(&slot)) {
        if (slot == kbd_slot && kbd_slot != 0) {
            int shift = (kbd_buf[0] & 0x22) != 0; // Left/Right Shift
            for (int i = 2; i < 8; i++) {
                uint8_t code = kbd_buf[i];
                if (code == 0 || code >= 128) continue;
                int was_down = 0;
                for (int j = 0; j < 6; j++) {
                    if (prev_keys[j] == code) { was_down = 1; break; }
                }
                if (!was_down) {
                    if (code == 0x50) push_key(0x80);      // KEY_LEFT
                    else if (code == 0x4F) push_key(0x81); // KEY_RIGHT
                    else push_key((uint8_t)(shift ? hid_upper[code] : hid_lower[code]));
                }
            }
            for (int i = 0; i < 6; i++) prev_keys[i] = kbd_buf[i + 2];
            xhci_queue_intr_in(kbd_slot, kbd_buf, 8);
        } else if (slot == mouse_slot && mouse_slot != 0) {
            mouse_btns = mouse_buf[0];
            acc_dx += (int8_t)mouse_buf[1];
            acc_dy += (int8_t)mouse_buf[2];
            mouse_updated = 1;
            xhci_queue_intr_in(mouse_slot, mouse_buf, 4);
        }
    }
}

uint8_t usb_hid_get_key(void) {
    usb_hid_poll();
    if (kq_head == kq_tail) return 0;
    uint8_t ch = key_queue[kq_tail];
    kq_tail = (kq_tail + 1) & 31;
    return ch;
}

int usb_hid_get_mouse(int *dx, int *dy, uint8_t *buttons) {
    usb_hid_poll();
    if (!mouse_updated) return 0;
    *dx = acc_dx;
    *dy = acc_dy;
    *buttons = mouse_btns;
    acc_dx = 0;
    acc_dy = 0;
    mouse_updated = 0;
    return 1;
}
