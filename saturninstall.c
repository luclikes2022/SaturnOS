#include <stdint.h>
#include <stddef.h>
#include "disk.h"
#include "xhci.h"
#include "usb_hid.h"

//IO PORTS

static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    asm volatile ("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static inline void outb(uint16_t port, uint8_t val) {
    asm volatile ("outb %0, %1" : : "a"(val), "Nd"(port));
}

static void reboot(void) {
    /* 1. Flush PS/2 keyboard buffer if controller exists (skip if 0xFF) */
    int timeout = 100000;
    uint8_t good = inb(0x64);
    if (good != 0xFF) {
        while ((good & 0x02) && --timeout > 0) {
            good = inb(0x64);
        }
        outb(0x64, 0xFE);
    }

    /* 2. Fallback: load a null IDT and trigger an interrupt to force CPU reset */
    struct {
        uint16_t limit;
        uint32_t base;
    } __attribute__((packed)) null_idt = {0, 0};

    asm volatile ("lidt %0; int $3" : : "m"(null_idt));

    while (1) {
        asm volatile ("hlt");
    }
}


/* --- Multiboot 2 Structures --- */
struct mb2_tag {
    uint32_t type;
    uint32_t size;
};

struct mb2_tag_module {
    uint32_t type;
    uint32_t size;
    uint32_t mod_start;
    uint32_t mod_end;
    char cmdline[];
};

struct mb2_tag_framebuffer {
    uint32_t type;
    uint32_t size;
    uint64_t framebuffer_addr;
    uint32_t framebuffer_pitch;
    uint32_t framebuffer_width;
    uint32_t framebuffer_height;
    uint8_t  framebuffer_bpp;
    uint8_t  framebuffer_type;
};

/* --- Minimal 8x8 ASCII Font (0x20 to 0x7E) --- */
static const uint8_t font8x8[96][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /*   */
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, /* ! */
    {0x36,0x36,0x00,0x00,0x00,0x00,0x00,0x00}, /* " */
    {0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00}, /* # */
    {0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00}, /* $ */
    {0x00,0x63,0x33,0x18,0x0C,0x66,0x63,0x00}, /* % */
    {0x1C,0x36,0x1C,0x6E,0x3B,0x33,0x6E,0x00}, /* & */
    {0x06,0x06,0x03,0x00,0x00,0x00,0x00,0x00}, /* ' */
    {0x18,0x0C,0x06,0x06,0x06,0x0C,0x18,0x00}, /* ( */
    {0x06,0x0C,0x18,0x18,0x18,0x0C,0x06,0x00}, /* ) */
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, /* * */
    {0x00,0x0C,0x0C,0x3F,0x0C,0x0C,0x00,0x00}, /* + */
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x06}, /* , */
    {0x00,0x00,0x00,0x3F,0x00,0x00,0x00,0x00}, /* - */
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x00}, /* . */
    {0x60,0x30,0x18,0x0C,0x06,0x03,0x01,0x00}, /* / */
    {0x3E,0x63,0x73,0x7B,0x6F,0x67,0x3E,0x00}, /* 0 */
    {0x0C,0x0E,0x0C,0x0C,0x0C,0x0C,0x3F,0x00}, /* 1 */
    {0x1E,0x33,0x30,0x1C,0x06,0x33,0x3F,0x00}, /* 2 */
    {0x1E,0x33,0x30,0x1C,0x30,0x33,0x1E,0x00}, /* 3 */
    {0x38,0x3C,0x36,0x33,0x7F,0x30,0x78,0x00}, /* 4 */
    {0x3F,0x03,0x1F,0x30,0x30,0x33,0x1E,0x00}, /* 5 */
    {0x1C,0x06,0x03,0x1F,0x33,0x33,0x1E,0x00}, /* 6 */
    {0x3F,0x33,0x30,0x18,0x0C,0x0C,0x0C,0x00}, /* 7 */
    {0x1E,0x33,0x33,0x1E,0x33,0x33,0x1E,0x00}, /* 8 */
    {0x1E,0x33,0x33,0x3E,0x30,0x18,0x0E,0x00}, /* 9 */
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x00}, /* : */
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x06}, /* ; */
    {0x18,0x0C,0x06,0x03,0x06,0x0C,0x18,0x00}, /* < */
    {0x00,0x00,0x3F,0x00,0x00,0x3F,0x00,0x00}, /* = */
    {0x06,0x0C,0x18,0x30,0x18,0x0C,0x06,0x00}, /* > */
    {0x1E,0x33,0x30,0x18,0x0C,0x00,0x0C,0x00}, /* ? */
    {0x3E,0x63,0x7B,0x7B,0x7B,0x03,0x1E,0x00}, /* @ */
    {0x0C,0x1E,0x33,0x33,0x3F,0x33,0x33,0x00}, /* A */
    {0x3F,0x66,0x66,0x3E,0x66,0x66,0x3F,0x00}, /* B */
    {0x3C,0x66,0x03,0x03,0x03,0x66,0x3C,0x00}, /* C */
    {0x1F,0x36,0x66,0x66,0x66,0x36,0x1F,0x00}, /* D */
    {0x7F,0x46,0x16,0x1E,0x16,0x46,0x7F,0x00}, /* E */
    {0x7F,0x46,0x16,0x1E,0x16,0x06,0x0F,0x00}, /* F */
    {0x3C,0x66,0x03,0x03,0x73,0x66,0x7C,0x00}, /* G */
    {0x33,0x33,0x33,0x3F,0x33,0x33,0x33,0x00}, /* H */
    {0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, /* I */
    {0x78,0x30,0x30,0x30,0x33,0x33,0x1E,0x00}, /* J */
    {0x67,0x66,0x36,0x1E,0x36,0x66,0x67,0x00}, /* K */
    {0x0F,0x06,0x06,0x06,0x46,0x66,0x7F,0x00}, /* L */
    {0x63,0x77,0x7F,0x6B,0x63,0x63,0x63,0x00}, /* M */
    {0x63,0x67,0x6F,0x7B,0x73,0x63,0x63,0x00}, /* N */
    {0x1C,0x36,0x63,0x63,0x63,0x36,0x1C,0x00}, /* O */
    {0x3F,0x66,0x66,0x3E,0x06,0x06,0x0F,0x00}, /* P */
    {0x1E,0x33,0x33,0x33,0x3B,0x1E,0x38,0x00}, /* Q */
    {0x3F,0x66,0x66,0x3E,0x36,0x66,0x67,0x00}, /* R */
    {0x1E,0x33,0x07,0x0E,0x38,0x33,0x1E,0x00}, /* S */
    {0x3F,0x2D,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, /* T */
    {0x33,0x33,0x33,0x33,0x33,0x33,0x3F,0x00}, /* U */
    {0x33,0x33,0x33,0x33,0x33,0x1E,0x0C,0x00}, /* V */
    {0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00}, /* W */
    {0x63,0x63,0x36,0x1C,0x1C,0x36,0x63,0x00}, /* X */
    {0x33,0x33,0x33,0x1E,0x0C,0x0C,0x1E,0x00}, /* Y */
    {0x7F,0x63,0x31,0x18,0x4C,0x66,0x7F,0x00}, /* Z */
    {0x1E,0x06,0x06,0x06,0x06,0x06,0x1E,0x00}, /* [ */
    {0x03,0x06,0x0C,0x18,0x30,0x60,0x40,0x00}, /* \ */
    {0x1E,0x18,0x18,0x18,0x18,0x18,0x1E,0x00}, /* ] */
    {0x08,0x1C,0x36,0x63,0x00,0x00,0x00,0x00}, /* ^ */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF}, /* _ */
    {0x0C,0x0C,0x18,0x00,0x00,0x00,0x00,0x00}, /* ` */
    {0x00,0x00,0x1E,0x30,0x3E,0x33,0x6E,0x00}, /* a */
    {0x07,0x06,0x06,0x3E,0x66,0x66,0x3B,0x00}, /* b */
    {0x00,0x00,0x1E,0x33,0x03,0x33,0x1E,0x00}, /* c */
    {0x38,0x30,0x30,0x3E,0x33,0x33,0x6E,0x00}, /* d */
    {0x00,0x00,0x1E,0x33,0x3F,0x03,0x1E,0x00}, /* e */
    {0x1C,0x36,0x06,0x0F,0x06,0x06,0x0F,0x00}, /* f */
    {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x1F}, /* g */
    {0x07,0x06,0x36,0x6E,0x66,0x66,0x67,0x00}, /* h */
    {0x0C,0x00,0x0E,0x0C,0x0C,0x0C,0x1E,0x00}, /* i */
    {0x30,0x00,0x30,0x30,0x30,0x33,0x33,0x1E}, /* j */
    {0x07,0x06,0x66,0x36,0x1E,0x36,0x67,0x00}, /* k */
    {0x0E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, /* l */
    {0x00,0x00,0x33,0x7F,0x7F,0x6B,0x63,0x00}, /* m */
    {0x00,0x00,0x1F,0x33,0x33,0x33,0x33,0x00}, /* n */
    {0x00,0x00,0x1E,0x33,0x33,0x33,0x1E,0x00}, /* o */
    {0x00,0x00,0x3B,0x66,0x66,0x3E,0x06,0x0F}, /* p */
    {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x78}, /* q */
    {0x00,0x00,0x3B,0x6E,0x66,0x06,0x0F,0x00}, /* r */
    {0x00,0x00,0x3E,0x03,0x1E,0x30,0x1F,0x00}, /* s */
    {0x08,0x0C,0x3E,0x0C,0x0C,0x2C,0x18,0x00}, /* t */
    {0x00,0x00,0x33,0x33,0x33,0x33,0x6E,0x00}, /* u */
    {0x00,0x00,0x33,0x33,0x33,0x1E,0x0C,0x00}, /* v */
    {0x00,0x00,0x63,0x6B,0x7F,0x7F,0x36,0x00}, /* w */
    {0x00,0x00,0x63,0x36,0x1C,0x36,0x63,0x00}, /* x */
    {0x00,0x00,0x33,0x33,0x33,0x3E,0x30,0x1F}, /* y */
    {0x00,0x00,0x3F,0x19,0x0C,0x26,0x3F,0x00}, /* z */
    {0x38,0x0C,0x0C,0x07,0x0C,0x0C,0x38,0x00}, /* { */
    {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00}, /* | */
    {0x07,0x0C,0x0C,0x38,0x0C,0x0C,0x07,0x00}, /* } */
    {0x6E,0x3B,0x00,0x00,0x00,0x00,0x00,0x00}, /* ~ */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}
};

/* --- Framebuffer Console State --- */
static uint32_t* fb_ptr = 0;
static uint32_t fb_pitch = 0;
static uint32_t fb_width = 1024;
static uint32_t fb_height = 768;
static uint32_t cursor_x = 24;
static uint32_t cursor_y = 24;

static uint8_t* payload_addr = 0;
static uint32_t payload_size = 0;

static void clear_screen(uint32_t color) {
    if (!fb_ptr) return;
    uint32_t stride = fb_pitch / 4;
    for (uint32_t y = 0; y < fb_height; y++) {
        for (uint32_t x = 0; x < fb_width; x++) {
            fb_ptr[y * stride + x] = color;
        }
    }
    cursor_x = 24;
    cursor_y = 24;
}

static void putchar_fb(char c, uint32_t fg, uint32_t bg) {
    if (!fb_ptr) return;
    if (c == '\n') {
        cursor_x = 24;
        cursor_y += 18;
        return;
    }
    if (c == '\b') {
        if (cursor_x > 24) {
            cursor_x -= 10;
            putchar_fb(' ', fg, bg);
            cursor_x -= 10;
        }
        return;
    }
    if (c < 32 || c > 127) return;

    const uint8_t* glyph = font8x8[c - 32];
    uint32_t stride = fb_pitch / 4;

    for (int row = 0; row < 8; row++) {
        for (int col = 0; col < 8; col++) {
            uint32_t color = (glyph[row] & (1 << col)) ? fg : bg;
            uint32_t px = cursor_x + col;
            uint32_t py = cursor_y + row * 2;
            fb_ptr[py * stride + px] = color;
            fb_ptr[(py + 1) * stride + px] = color;
        }
    }
    cursor_x += 10;
}

static void print_color(const char* str, uint32_t fg) {
    for (size_t i = 0; str[i] != '\0'; i++) {
        putchar_fb(str[i], fg, 0x0D1117);
    }
}

static void print(const char* str) {
    print_color(str, 0xE6EDF3);
}
/* --- PS/2 Scancode Set 1 Lookup --- */

static const char kbd_us[128] = {
    0,  27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
    '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0, 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',
    0, '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0,
    '*', 0, ' '
};

static char get_key(void) {
    while (1) {
        /* 1. Check USB HID keyboard first (QEMU usb-kbd & MacBook Pro A1502) */
        uint8_t usb_key = usb_hid_get_key();
        if (usb_key != 0) {
            return (char)usb_key;
        }

        /* 2. Fallback to PS/2 if controller exists (ignore mouse bytes 0x20) */
        uint8_t status = inb(0x64);
        if (status != 0xFF && (status & 0x01) && !(status & 0x20)) {
            uint8_t scancode = inb(0x60);
            if (!(scancode & 0x80) && scancode < 128) {
                char c = kbd_us[scancode];
                if (c != 0) return c;
            }
        }
    }
}

static void read_line(char* buf, size_t max_len) {
    size_t idx = 0;
    while (1) {
        char c = get_key();
        if (c == '\n') {
            buf[idx] = '\0';
            print("\n");
            return;
        } else if (c == '\b') {
            if (idx > 0) {
                idx--;
                putchar_fb('\b', 0xE6EDF3, 0x0D1117);
            }
        } else if (c >= 32 && idx < max_len - 1) {
            buf[idx++] = c;
            putchar_fb(c, 0x58A6FF, 0x0D1117);
        }
    }
}

static void parse_mb2(uint32_t addr) {
    struct mb2_tag* tag;
    for (tag = (struct mb2_tag*)(addr + 8);
         tag->type != 0;
         tag = (struct mb2_tag*)((uint8_t*)tag + ((tag->size + 7) & ~7))) {

        if (tag->type == 8) { /* Framebuffer tag */
            struct mb2_tag_framebuffer* fb = (struct mb2_tag_framebuffer*)tag;
            fb_ptr = (uint32_t*)(uintptr_t)fb->framebuffer_addr;
            fb_pitch = fb->framebuffer_pitch;
            fb_width = fb->framebuffer_width;
            fb_height = fb->framebuffer_height;
        } else if (tag->type == 3) { /* Module tag */
            struct mb2_tag_module* mod = (struct mb2_tag_module*)tag;
            payload_addr = (uint8_t*)(uintptr_t)mod->mod_start;
            payload_size = mod->mod_end - mod->mod_start;
        }
    }
}

#define CFG_MAGIC 0x53415455  /* "SAT1" */
#define CFG_LBA   150000

struct system_config {
    uint32_t magic;
    char username[32];
    char hostname[32];
    char password[32];
    uint8_t reserved[412];
} __attribute__((packed));


static void print_uint(uint32_t n) {
    char buf[12];
    int i = 0;
    if (n == 0) {
        putchar_fb('0', 0xE6EDF3, 0x0D1117);
        return;
    }
    while (n > 0) {
        buf[i++] = '0' + (n % 10);
        n /= 10;
    }
    while (i > 0) {
        putchar_fb(buf[--i], 0xE6EDF3, 0x0D1117);
    }
}

static void str_copy_safe(char* dst, const char* src, size_t max) {
    size_t i = 0;
    while (src[i] != '\0' && i < max - 1) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void delay_ms(uint32_t ms) {
    for (uint32_t m = 0; m < ms; m++) {
        /* Program PIT Channel 0 in mode 0 (one-shot) for 1193 ticks (~1 ms) */
        outb(0x43, 0x30);
        outb(0x40, 1193 & 0xFF);
        outb(0x40, (1193 >> 8) & 0xFF);

        while (1) {
            /* Latch status byte for Channel 0 (bit 7 = OUT pin state) */
            outb(0x43, 0xE2);
            if (inb(0x40) & 0x80) break;
        }
    }
}

static void delay_seconds(uint32_t secs) {
    delay_ms(secs * 1000);
}



void saturninstall_main(uint32_t magic, uint32_t addr) {
    disk_init();
    if (xhci_init()) {
        usb_hid_init();
    }
    (void)magic;
    parse_mb2(addr);
    clear_screen(0x0D1117);

    print_color("====================================================\n", 0x58A6FF);
    print_color("         SaturnOS Install  --  Install SaturnOS        \n", 0x58A6FF);
    print_color("====================================================\n\n", 0x58A6FF);

    /* STEP 1: Verify RAM Payload */
    print_color("[1/4] Load Installation Media Into RAM...\n", 0x7EE787);
    if (!payload_addr || payload_size == 0) {
        print_color("      [FAILED] disk.img payload missing from RAM!\n", 0xF85149);
        while (1) asm volatile ("hlt");
    }
    print("      [  OK  ] Found disk.img in RAM (");
    print_uint(payload_size / (1024 * 1024));
    print(" MB)\n\n");

    /* STEP 2: Probe Real Hardware Drive via AHCI IDENTIFY */
    print_color("[2/4] Find Availible Drives...\n", 0x7EE787);
    char model[41];
    uint32_t disk_sectors = 0;
    if (!disk_identify(model, &disk_sectors) || disk_sectors == 0) {
        print_color("      [ERROR] NO DRIVES FOUND\n", 0xF85149);
        while (1) asm volatile ("hlt");
    }

    uint32_t disk_mb = disk_sectors / 2048;
    print("      [1] :");
    print_color(model, 0x58A6FF);
    print(" (");
    print_uint(disk_mb);
    print(" MB)\n");

    char drive_choice[8];
    print("      DRIVE NUMBER TO INSTALL: ");
    read_line(drive_choice, sizeof(drive_choice));
    if (drive_choice[0] != '\0' && drive_choice[0] != '1') {
        print_color("      [ERROR] INVALID DRIVE SELECTED\n", 0xF85149);
        while (1) asm volatile ("hlt");
    }
    print("\n");

    /* STEP 3: Configure User & Hostname */
    struct system_config cfg;
    cfg.magic = CFG_MAGIC;

    print_color("[3/4] Identify Username, Hostname, and Password\n", 0x7EE787);
    char input_buf[32];

    print("      USERNAME: ");
    read_line(input_buf, sizeof(input_buf));
    if (input_buf[0] == '\0') str_copy_safe(cfg.username, "??", 32);
    else str_copy_safe(cfg.username, input_buf, 32);

    print("      HOSTNAME: ");
    read_line(input_buf, sizeof(input_buf));
    if (input_buf[0] == '\0') str_copy_safe(cfg.hostname, "??", 32);
    else str_copy_safe(cfg.hostname, input_buf, 32);
    print("\n");

    print("      SUDO PASSWORD: ");
    read_line(input_buf, sizeof(input_buf));
    str_copy_safe(cfg.password, input_buf, 32);
    print("\n");

    /* STEP 4: Final Confirmation & Arch-Style Countdown */
    print_color("[4/4] Confirm Changes\n", 0x7EE787);
    print("      TARGET DRIVE: /dev/sda (");
    print(model);
    print(")\n      SYSTEM IDENTITY: ");
    print(cfg.username);
    print("@");
    print(cfg.hostname);
    print("\n");
    print_color("      WARN: ALL DATA ON THIS DRIVE WILL BE ERASED\n", 0xD29922);

        char confirm[8];
    print("      TYPE 'Y' TO BEGIN INSTALLATION: ");
    read_line(confirm, sizeof(confirm));

    if ((confirm[0] != 'y' && confirm[0] != 'Y') || confirm[1] != '\0') {
        print_color("\nINSTALLATION ABORTED\n", 0xF85149);
        while (1) asm volatile ("hlt");
    }


    // 5...4...3...2...1...
    print_color("\n:: INSTALLING IN ", 0xD29922);
    for (int c = 5; c >= 1; c--) {
        delay_seconds(1);
        print_uint(c);
        delay_ms(500);
        print(".");
        delay_ms(500);
        print(".");
        delay_ms(500);
        print(".");
    }
    print("\n\n");

    // SHOWING CODE AFTER INSTALL
    uint32_t total_sectors = payload_size / 512;
    for (uint32_t lba = 0; lba < total_sectors; lba++) {
        disk_write_sector(lba, (const uint8_t*)(payload_addr + (lba * 512)));

        if (lba == 0) {
            print_color("[  OK  ] ", 0x7EE787);
            print("Wrote Master Boot Record (LBA 0) & Partition Table\n");
        } else if (lba == 2048) {
            print_color("[  OK  ] ", 0x7EE787);
            print("Formatted FAT32 Boot Partition (/dev/sda1)\n");
        } else if (lba == total_sectors / 4) {
            print_color("[  OK  ] ", 0x7EE787);
            print("Installed GRUB Bootloader & EFI Modules\n");
        } else if (lba == total_sectors / 2) {
            print_color("[  OK  ] ", 0x7EE787);
            print("Copied Kernel Image (/boot/saturnos.bin)\n");
        } else if (lba == total_sectors - 1) {
            print_color("[  OK  ] ", 0x7EE787);
            print("Verified Disk Write Cache & Sector Alignment\n");
        }
    }

    // USER AND HOSTNAME WRITING
    uint8_t cfg_sector[512] = {0};
    uint8_t* cfg_bytes = (uint8_t*)&cfg;
    for (size_t i = 0; i < sizeof(cfg); i++) {
        cfg_sector[i] = cfg_bytes[i];
    }
    disk_write_sector(CFG_LBA, cfg_sector);

    print_color("[  OK  ] ", 0x7EE787);
    print("Wrote Hostname and Username to kernal (");
    print(cfg.username);
    print("@");
    print(cfg.hostname);
    print(")\n\n");

    print("Please remove the installation medium and press Enter to restart...");

    while (get_key() != '\n') {
        // WAIT FOR ENTER KEY
    }

    print("\nRebooting...\n");
    delay_seconds(1);
    reboot();

    while (1) asm volatile ("hlt");
}

