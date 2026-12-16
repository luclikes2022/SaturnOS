#include <stdint.h>
#include <stddef.h>
#include "pci.h"
#include "rtl8139.h"
#include "net.h"
#include "font32.h"
#include "ata.h"
#include "disk.h"

#define FONT_W 16
#define FONT_H 32

#define CFG_MAGIC 0x53415455  /* Must match CFG_MAGIC in saturninstall.c */
#define CFG_LBA   150000

struct system_config {
    uint32_t magic;
    char username[32];
    char hostname[32];
    char password[32];
    uint8_t reserved[412];
} __attribute__((packed));

static struct system_config sys_cfg;

static void cfg_copy(char* dst, const char* src, size_t max_len) {
    size_t i = 0;
    while (i + 1 < max_len && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void load_system_config(void) {
    disk_read_sector(CFG_LBA, (uint8_t*)&sys_cfg);
    if (sys_cfg.magic != CFG_MAGIC || sys_cfg.username[0] == '\0') {
        cfg_copy(sys_cfg.username, "root", 32);
        cfg_copy(sys_cfg.hostname, "host", 32);
        sys_cfg.password[0] = '\0';
    }
}

// MULTIBOOT 2 GRAPHICS??
#define MULTIBOOT2_BOOTLOADER_MAGIC  0x36D76289
#define MULTIBOOT_TAG_TYPE_END       0
#define MULTIBOOT_TAG_TYPE_FRAMEBUFFER 8

struct multiboot_tag {
    uint32_t type;
    uint32_t size;
};

struct multiboot_tag_framebuffer {
    uint32_t type;
    uint32_t size;
    uint64_t framebuffer_addr;
    uint32_t framebuffer_pitch;
    uint32_t framebuffer_width;
    uint32_t framebuffer_height;
    uint8_t  framebuffer_bpp;
    uint8_t  framebuffer_type;
    uint16_t reserved;
};


#define COLOR_DEFAULT 0xB58731000000ULL
#define COLOR_RED     0xB587318B0000ULL   // #b58731 bg, dark red text
#define COLOR_DIR     0xB58731004D4DULL   // #b58731 bg, deep teal text
#define COLOR_FILE    0xB58731222222ULL   // #b58731 bg, charcoal text
#define COLOR_EXE     0xB58731005500ULL   // #b58731 bg, dark green text
#define COLOR_MISC    0xB58731000080ULL   // #b58731 bg, navy blue text

#define KEY_LEFT      0x80
#define KEY_RIGHT     0x81

uint8_t* fb_addr   = 0;
uint32_t fb_pitch  = 0;
uint32_t fb_width  = 0;
uint32_t fb_height = 0;
uint8_t  fb_bpp    = 0;

size_t term_cols = 80;
size_t term_rows = 25;

size_t cursor_row = 0;
size_t cursor_col = 0;
uint64_t terminal_color = COLOR_DEFAULT;


// FOR CHANGING COLOR: BACKGROUND, TEXT in "0x??"
//0	Black	8	Dark Gray
//1	Blue	9	Light Blue
//2	Green	A	Light Green
//3	Cyan	B	Light Cyan
//4	Red	C	Light Red
//5	Magenta	D	Light Magenta
//6	Brown	E	Yellow
//7	Light Gray	F	Bright White


//BASIC PORT IO
static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    __asm__ volatile ("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static inline void outb(uint16_t port, uint8_t val) {
    __asm__ volatile ("outb %0, %1" : : "a"(val), "Nd"(port));
}

// FREESTANDING STRING HELPERS
int str_eq(const char* a, const char* b) {
    while (*a && *b) {
        if (*a != *b) return 0;
        a++; b++;
    }
    return *a == *b;
}

int starts_with(const char* str, const char* prefix) {
    while (*prefix) {
        if (*str != *prefix) return 0;
        str++; prefix++;
    }
    return 1;
}

void str_copy(char* dest, const char* src, size_t max_len) {
    size_t i = 0;
    while (i < max_len - 1 && src[i] != '\0') {
        dest[i] = src[i];
        i++;
    }
    dest[i] = '\0';
}

// SCREEN OUTPUT


static const uint8_t font8x8[128][8] = {
    [0x20] = {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // ' '
    [0x21] = {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, // '!'
    [0x22] = {0x36,0x36,0x00,0x00,0x00,0x00,0x00,0x00}, // '"'
    [0x23] = {0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00}, // '#'
    [0x24] = {0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00}, // '$'
    [0x25] = {0x00,0x63,0x33,0x18,0x0C,0x66,0x63,0x00}, // '%'
    [0x26] = {0x1C,0x36,0x1C,0x6E,0x3B,0x33,0x6E,0x00}, // '&'
    [0x27] = {0x06,0x06,0x03,0x00,0x00,0x00,0x00,0x00}, // '''
    [0x28] = {0x18,0x0C,0x06,0x06,0x06,0x0C,0x18,0x00}, // '('
    [0x29] = {0x06,0x0C,0x18,0x18,0x18,0x0C,0x06,0x00}, // ')'
    [0x2A] = {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, // '*'
    [0x2B] = {0x00,0x0C,0x0C,0x3F,0x0C,0x0C,0x00,0x00}, // '+'
    [0x2C] = {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x06}, // ','
    [0x2D] = {0x00,0x00,0x00,0x3F,0x00,0x00,0x00,0x00}, // '-'
    [0x2E] = {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x00}, // '.'
    [0x2F] = {0x60,0x30,0x18,0x0C,0x06,0x03,0x01,0x00}, // '/'
    [0x30] = {0x3E,0x63,0x73,0x7B,0x6F,0x67,0x3E,0x00}, // '0'
    [0x31] = {0x0C,0x0E,0x0C,0x0C,0x0C,0x0C,0x3F,0x00}, // '1'
    [0x32] = {0x1E,0x33,0x30,0x1C,0x06,0x33,0x3F,0x00}, // '2'
    [0x33] = {0x1E,0x33,0x30,0x1C,0x30,0x33,0x1E,0x00}, // '3'
    [0x34] = {0x38,0x3C,0x36,0x33,0x7F,0x30,0x78,0x00}, // '4'
    [0x35] = {0x3F,0x03,0x1F,0x30,0x30,0x33,0x1E,0x00}, // '5'
    [0x36] = {0x1C,0x06,0x03,0x1F,0x33,0x33,0x1E,0x00}, // '6'
    [0x37] = {0x3F,0x33,0x30,0x18,0x0C,0x0C,0x0C,0x00}, // '7'
    [0x38] = {0x1E,0x33,0x33,0x1E,0x33,0x33,0x1E,0x00}, // '8'
    [0x39] = {0x1E,0x33,0x33,0x3E,0x30,0x18,0x0E,0x00}, // '9'
    [0x3A] = {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x00}, // ':'
    [0x3B] = {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x06}, // ';'
    [0x3C] = {0x18,0x0C,0x06,0x03,0x06,0x0C,0x18,0x00}, // '<'
    [0x3D] = {0x00,0x00,0x3F,0x00,0x00,0x3F,0x00,0x00}, // '='
    [0x3E] = {0x06,0x0C,0x18,0x30,0x18,0x0C,0x06,0x00}, // '>'
    [0x3F] = {0x1E,0x33,0x30,0x18,0x0C,0x00,0x0C,0x00}, // '?'
    [0x40] = {0x3E,0x63,0x7B,0x7B,0x7B,0x03,0x1E,0x00}, // '@'
    [0x41] = {0x0C,0x1E,0x33,0x33,0x3F,0x33,0x33,0x00}, // 'A'
    [0x42] = {0x3F,0x66,0x66,0x3E,0x66,0x66,0x3F,0x00}, // 'B'
    [0x43] = {0x3C,0x66,0x03,0x03,0x03,0x66,0x3C,0x00}, // 'C'
    [0x44] = {0x1F,0x36,0x66,0x66,0x66,0x36,0x1F,0x00}, // 'D'
    [0x45] = {0x7F,0x46,0x16,0x1E,0x16,0x46,0x7F,0x00}, // 'E'
    [0x46] = {0x7F,0x46,0x16,0x1E,0x16,0x06,0x0F,0x00}, // 'F'
    [0x47] = {0x3C,0x66,0x03,0x03,0x73,0x66,0x7C,0x00}, // 'G'
    [0x48] = {0x33,0x33,0x33,0x3F,0x33,0x33,0x33,0x00}, // 'H'
    [0x49] = {0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // 'I'
    [0x4A] = {0x78,0x30,0x30,0x30,0x33,0x33,0x1E,0x00}, // 'J'
    [0x4B] = {0x67,0x66,0x36,0x1E,0x36,0x66,0x67,0x00}, // 'K'
    [0x4C] = {0x0F,0x06,0x06,0x06,0x46,0x66,0x7F,0x00}, // 'L'
    [0x4D] = {0x63,0x77,0x7F,0x7F,0x6B,0x63,0x63,0x00}, // 'M'
    [0x4E] = {0x63,0x67,0x6F,0x7B,0x73,0x63,0x63,0x00}, // 'N'
    [0x4F] = {0x1C,0x36,0x63,0x63,0x63,0x36,0x1C,0x00}, // 'O'
    [0x50] = {0x3F,0x66,0x66,0x3E,0x06,0x06,0x0F,0x00}, // 'P'
    [0x51] = {0x1E,0x33,0x33,0x33,0x3B,0x1E,0x38,0x00}, // 'Q'
    [0x52] = {0x3F,0x66,0x66,0x3E,0x36,0x66,0x67,0x00}, // 'R'
    [0x53] = {0x1E,0x33,0x07,0x0E,0x38,0x33,0x1E,0x00}, // 'S'
    [0x54] = {0x3F,0x2D,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // 'T'
    [0x55] = {0x33,0x33,0x33,0x33,0x33,0x33,0x3F,0x00}, // 'U'
    [0x56] = {0x33,0x33,0x33,0x33,0x33,0x1E,0x0C,0x00}, // 'V'
    [0x57] = {0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00}, // 'W'
    [0x58] = {0x63,0x63,0x36,0x1C,0x1C,0x36,0x63,0x00}, // 'X'
    [0x59] = {0x33,0x33,0x33,0x1E,0x0C,0x0C,0x1E,0x00}, // 'Y'
    [0x5A] = {0x7F,0x63,0x31,0x18,0x4C,0x66,0x7F,0x00}, // 'Z'
    [0x5B] = {0x1E,0x06,0x06,0x06,0x06,0x06,0x1E,0x00}, // '['
    [0x5C] = {0x03,0x06,0x0C,0x18,0x30,0x60,0x40,0x00}, // '\'
    [0x5D] = {0x1E,0x18,0x18,0x18,0x18,0x18,0x1E,0x00}, // ']'
    [0x5E] = {0x08,0x1C,0x36,0x63,0x00,0x00,0x00,0x00}, // '^'
    [0x5F] = {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF}, // '_'
    [0x60] = {0x0C,0x0C,0x18,0x00,0x00,0x00,0x00,0x00}, // '`'
    [0x61] = {0x00,0x00,0x1E,0x30,0x3E,0x33,0x6E,0x00}, // 'a'
    [0x62] = {0x07,0x06,0x06,0x3E,0x66,0x66,0x3B,0x00}, // 'b'
    [0x63] = {0x00,0x00,0x1E,0x33,0x03,0x33,0x1E,0x00}, // 'c'
    [0x64] = {0x38,0x30,0x30,0x3e,0x33,0x33,0x6E,0x00}, // 'd'
    [0x65] = {0x00,0x00,0x1E,0x33,0x3f,0x03,0x1E,0x00}, // 'e'
    [0x66] = {0x1C,0x36,0x06,0x0f,0x06,0x06,0x0F,0x00}, // 'f'
    [0x67] = {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x1F}, // 'g'
    [0x68] = {0x07,0x06,0x36,0x6E,0x66,0x66,0x67,0x00}, // 'h'
    [0x69] = {0x0C,0x00,0x0E,0x0C,0x0C,0x0C,0x1E,0x00}, // 'i'
    [0x6A] = {0x30,0x00,0x30,0x30,0x30,0x33,0x33,0x1E}, // 'j'
    [0x6B] = {0x07,0x06,0x66,0x36,0x1E,0x36,0x67,0x00}, // 'k'
    [0x6C] = {0x0E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // 'l'
    [0x6D] = {0x00,0x00,0x33,0x7F,0x7F,0x6B,0x63,0x00}, // 'm'
    [0x6E] = {0x00,0x00,0x1F,0x33,0x33,0x33,0x33,0x00}, // 'n'
    [0x6F] = {0x00,0x00,0x1E,0x33,0x33,0x33,0x1E,0x00}, // 'o'
    [0x70] = {0x00,0x00,0x3B,0x66,0x66,0x3E,0x06,0x0F}, // 'p'
    [0x71] = {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x78}, // 'q'
    [0x72] = {0x00,0x00,0x3B,0x6E,0x66,0x06,0x0F,0x00}, // 'r'
    [0x73] = {0x00,0x00,0x3E,0x03,0x1E,0x30,0x1F,0x00}, // 's'
    [0x74] = {0x08,0x0C,0x3E,0x0C,0x0C,0x2C,0x18,0x00}, // 't'
    [0x75] = {0x00,0x00,0x33,0x33,0x33,0x33,0x6E,0x00}, // 'u'
    [0x76] = {0x00,0x00,0x33,0x33,0x33,0x1E,0x0C,0x00}, // 'v'
    [0x77] = {0x00,0x00,0x63,0x6B,0x7F,0x7F,0x36,0x00}, // 'w'
    [0x78] = {0x00,0x00,0x63,0x36,0x1C,0x36,0x63,0x00}, // 'x'
    [0x79] = {0x00,0x00,0x33,0x33,0x33,0x3E,0x30,0x1F}, // 'y'
    [0x7A] = {0x00,0x00,0x3F,0x19,0x0C,0x26,0x3F,0x00}, // 'z'
    [0x7B] = {0x38,0x0C,0x0C,0x07,0x0C,0x0C,0x38,0x00}, // '{'
    [0x7C] = {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00}, // '|'
    [0x7D] = {0x07,0x0C,0x0C,0x38,0x0C,0x0C,0x07,0x00}, // '}'
    [0x7E] = {0x6E,0x3B,0x00,0x00,0x00,0x00,0x00,0x00}  // '~'
};

void init_mb2_fb(uint32_t addr) {
    struct multiboot_tag *tag;
    for (tag = (struct multiboot_tag *)(addr + 8);
         tag->type != MULTIBOOT_TAG_TYPE_END;
         tag = (struct multiboot_tag *)((uint8_t *)tag + ((tag->size + 7) & ~7))) {

        if (tag->type == MULTIBOOT_TAG_TYPE_FRAMEBUFFER) {
            struct multiboot_tag_framebuffer *fb = (struct multiboot_tag_framebuffer *)tag;
            fb_addr   = (uint8_t*)(uintptr_t)fb->framebuffer_addr;
            fb_pitch  = fb->framebuffer_pitch;
            fb_width  = fb->framebuffer_width;
            fb_height = fb->framebuffer_height;
            fb_bpp    = fb->framebuffer_bpp;

            term_cols = fb_width / FONT_W;
            term_rows = fb_height / FONT_H;
            break;
        }
    }
}



void putPixel(uint32_t x, uint32_t y, uint32_t color) {
    if (x >= fb_width || y >= fb_height || fb_addr == 0) return;
    uint32_t bytes_per_pixel = fb_bpp / 8;
    uint8_t* pixel = fb_addr + (y * fb_pitch) + (x * bytes_per_pixel);

    pixel[0] = color & 0xFF;         // Blue
    pixel[1] = (color >> 8) & 0xFF;  // Green
    pixel[2] = (color >> 16) & 0xFF; // Red
    if (bytes_per_pixel == 4) {
        pixel[3] = 0x00;
    }
}





void drawCharAt(char c, uint64_t color, size_t col, size_t row) {
    uint32_t bg = (uint32_t)(color >> 24) & 0xFFFFFF;
    uint32_t fg = (uint32_t)(color & 0xFFFFFF);

    // PSF2 header is 32 bytes; each 16x32 glyph is 64 bytes (2 bytes per row)
    uint32_t header_size = *(uint32_t*)&font32_psf[8];
    uint32_t bytes_per_glyph = *(uint32_t*)&font32_psf[20];
    const uint8_t* glyph = &font32_psf[header_size + ((uint8_t)c * bytes_per_glyph)];

    uint32_t start_x = col * FONT_W;
    uint32_t start_y = row * FONT_H;

    for (size_t y = 0; y < FONT_H; y++) {
        // Combine the 2 bytes for this 16-pixel-wide row
        uint16_t row_bits = (glyph[y * 2] << 8) | glyph[y * 2 + 1];
        for (size_t x = 0; x < FONT_W; x++) {
            uint32_t pixel = (row_bits & (0x8000 >> x)) ? fg : bg;
            putPixel(start_x + x, start_y + y, pixel);
        }
    }
}


void disableCursor(void) {}

void clearScreen(void) {
    uint32_t bg = (uint32_t)(terminal_color >> 24) & 0xFFFFFF;
    for (uint32_t y = 0; y < fb_height; y++) {
        for (uint32_t x = 0; x < fb_width; x++) {
            putPixel(x, y, bg);
        }
    }
    cursor_row = 0;
    cursor_col = 0;
}


void scrollSreen(void) {
    uint32_t row_bytes = fb_width * (fb_bpp / 8);
    for (uint32_t y = FONT_H; y < fb_height; y++) {
        uint8_t* dst = fb_addr + (y - FONT_H) * fb_pitch;
        uint8_t* src = fb_addr + y * fb_pitch;
        for (uint32_t i = 0; i < row_bytes; i++) {
            dst[i] = src[i];
        }
    }
    uint32_t bg = (uint32_t)(terminal_color >> 24) & 0xFFFFFF;
    for (uint32_t y = fb_height - FONT_H; y < fb_height; y++) {
        for (uint32_t x = 0; x < fb_width; x++) {
            putPixel(x, y, bg);
        }
    }
    cursor_row = term_rows - 1;
}


void putChar(char character) {
    if (character == '\n') {
        cursor_col = 0;
        cursor_row++;
    } else if (character == '\b') {
        if (cursor_col > 0) {
            cursor_col--;
            drawCharAt(' ', terminal_color, cursor_col, cursor_row);
        }
    } else {
        drawCharAt(character, terminal_color, cursor_col, cursor_row);
        cursor_col++;
        if (cursor_col >= term_cols) {
            cursor_col = 0;
            cursor_row++;
        }
    }

    if (cursor_row >= term_rows) {
        scrollSreen();
    }
}

void print(const char* str) {
    for (size_t i = 0; str[i] != '\0'; i++) {
        putChar(str[i]);
    }
}

void print_color(const char* str, uint64_t color) {
    uint64_t old = terminal_color;
    terminal_color = color;
    print(str);
    terminal_color = old;
}


//PS2 KEYBOARD
const char scancodeLower[128] = {
    0,  27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
    '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0, 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',
    0, '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0,
    '*', 0, ' '
};

const char scancodeUpper[128] = {
    0,  27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
    '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n',
    0, 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~',
    0, '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0,
    '*', 0, ' '
};

int shiftPressed = 0;

uint8_t usb_keyboard_poll(void) {
    return 0; // Placeholder until we connect your PCI xHCI USB driver
}

uint8_t keyboardPoll(void) {
    // 1. Check USB keyboard first (for MacBook Pro A1502)
    uint8_t usb_key = usb_keyboard_poll();
    if (usb_key != 0) return usb_key;

    // 2. Fallback to PS/2 (for QEMU) - exit immediately if no PS/2 chip (0xFF)
    uint8_t status = inb(0x64);
    if (status == 0xFF || !(status & 1)) return 0;

    uint8_t scancode = inb(0x60);

    if (scancode == 0xE0) {
        int timeout = 10000;
        while (!(inb(0x64) & 1) && --timeout > 0) { }
        if (timeout <= 0) return 0;
        uint8_t ext = inb(0x60);
        if (ext == 0x4B) return KEY_LEFT;
        if (ext == 0x4D) return KEY_RIGHT;
        return 0;
    }

    if (scancode == 0x2A || scancode == 0x36) { shiftPressed = 1; return 0; }
    if (scancode == 0xAA || scancode == 0xB6) { shiftPressed = 0; return 0; }
    if (scancode & 0x80) return 0;

    if (scancode < 128) {
        return (uint8_t)(shiftPressed ? scancodeUpper[scancode] : scancodeLower[scancode]);
    }
    return 0;
}

//BASIC FILESYSTEM (IN MEMORY)
#define MAX_NODES 64
#define MAX_NAME  24
#define MAX_DATA  256

typedef struct {
    int used;
    int is_folder;
    int parent;
    char name[MAX_NAME];
    char data[MAX_DATA];
} Node;

Node fs[MAX_NODES];
int current_dir = 0;
int is_sudoted = 0;

void fs_init(void) {
    for (int i = 0; i < MAX_NODES; i++) fs[i].used = 0;

    fs[0].used = 1; fs[0].is_folder = 1; fs[0].parent = 0;
    str_copy(fs[0].name, "/", MAX_NAME);

    fs[1].used = 1; fs[1].is_folder = 1; fs[1].parent = 0;
    str_copy(fs[1].name, "system", MAX_NAME);

    fs[2].used = 1; fs[2].is_folder = 1; fs[2].parent = 0;
    str_copy(fs[2].name, "home", MAX_NAME);
}

int fs_find(const char* name, int dir) {
    for (int i = 1; i < MAX_NODES; i++) {
        if (fs[i].used && fs[i].parent == dir && str_eq(fs[i].name, name)) return i;
    }
    return -1;
}

int fs_alloc(void) {
    for (int i = 1; i < MAX_NODES; i++) {
        if (!fs[i].used) return i;
    }
    return -1;
}

int fs_has_children(int dir) {
    for (int i = 1; i < MAX_NODES; i++) {
        if (fs[i].used && fs[i].parent == dir) return 1;
    }
    return 0;
}

//TERMINAL OUTLINE
void cmd_mkdir(const char* name) {
    if (*name == '\0') { print_color("E: NO FILE OR DIRECTORY NAME CHOSEN\n", COLOR_RED); return; }
    if (fs_find(name, current_dir) != -1) { print_color("Error: Already exists.\n", COLOR_RED); return; }
    int idx = fs_alloc();
    if (idx == -1) { print_color("E: STORAGE FULL\n", COLOR_RED); return; }

    fs[idx].used = 1; fs[idx].is_folder = 1; fs[idx].parent = current_dir;
    str_copy(fs[idx].name, name, MAX_NAME);
    fs[idx].data[0] = '\0';
}

void cmd_rmdir(const char* name) {
    if (*name == '\0') { print("E: NO DIRECTORY CHOSEN\n"); return; }
    int idx = fs_find(name, current_dir);
    if (idx == -1 || !fs[idx].is_folder) { print_color("Error: Folder not found.\n", COLOR_RED); return; }
    if (idx == 1 && !is_sudoted) {
        print_color("Permission denied. Use: sudo Rmdir system\n", COLOR_RED);
        return;
    }
    if (fs_has_children(idx)) { print_color("Error: Folder is not empty.\n", COLOR_RED); return; }
    fs[idx].used = 0;
}

void cmd_file(const char* name) {
    if (*name == '\0') { print("E: NO FILE NAME CHOSEN\n"); return; }
    if (fs_find(name, current_dir) != -1) { print_color("Error: Already exists.\n", COLOR_RED); return; }
    int idx = fs_alloc();
    if (idx == -1) { print_color("Error: Storage full.\n", COLOR_RED); return; }

    fs[idx].used = 1; fs[idx].is_folder = 0; fs[idx].parent = current_dir;
    str_copy(fs[idx].name, name, MAX_NAME);
    str_copy(fs[idx].data, "AG199-OS File Data", MAX_DATA);
}

void cmd_rmfile(const char* name) {
    if (*name == '\0') { print("E: NO FILE SELECTED\n"); return; }
    int idx = fs_find(name, current_dir);
    if (idx == -1 || fs[idx].is_folder) { print_color("Error: File not found.\n", COLOR_RED); return; }
    if (current_dir == 1 && !is_sudoted) {
        print_color("Permission denied. Use: sudo Rmfile <filename>\n", COLOR_MISC);
        return;
    }
    fs[idx].used = 0;
}

void cmd_cd(const char* name) {
    while (*name == ' ' || *name == '"') name++;
    if (*name == '\0') {
        print("E: EXPECTED COMMAND (CD <DESTINATION>)\n");
        return;
    }

    char clean[MAX_NAME * 2];
    size_t len = 0;
    while (name[len] != '\0' && len < sizeof(clean) - 1) {
        clean[len] = name[len];
        len++;
    }
    while (len > 0 && (clean[len - 1] == ' ' || clean[len - 1] == '"')) {
        len--;
    }
    clean[len] = '\0';

    if (clean[0] == '\0') return;
    if (str_eq(clean, "/")) { current_dir = 0; return; }
    if (str_eq(clean, "..")) { current_dir = fs[current_dir].parent; return; }

    int target_dir = current_dir;
    size_t i = 0;
    if (clean[0] == '/') {
        target_dir = 0;
        i = 1;
    }

    char part[MAX_NAME];
    while (clean[i] != '\0') {
        size_t j = 0;
        while (clean[i] != '\0' && clean[i] != '/' && j < MAX_NAME - 1) {
            if (clean[i] != '"') part[j++] = clean[i];
            i++;
        }
        part[j] = '\0';
        if (clean[i] == '/') i++;

        if (part[0] == '\0') continue;
        if (str_eq(part, "..")) {
            target_dir = fs[target_dir].parent;
        } else {
            int idx = fs_find(part, target_dir);
            if (idx == -1 || !fs[idx].is_folder) {
                print_color("Error: Directory not found.\n", COLOR_RED);
                return;
            }
            target_dir = idx;
        }
    }
    current_dir = target_dir;
}



void cmd_ls(void) {
    int count = 0;
    for (int i = 1; i < MAX_NODES; i++) {
        if (fs[i].used && fs[i].parent == current_dir) {
            print_color(fs[i].is_folder ? "[DIR]  " : "[FILE] ", fs[i].is_folder ? COLOR_DIR : COLOR_FILE);
            print(fs[i].name);
            putChar('\n');
            count++;
        }
    }
    if (count == 0) print("(empty)\n");
}

void cmd_cp(const char* args) {
    char src[MAX_NAME], dest[MAX_NAME];
    size_t i = 0, j = 0;

    while (args[i] && args[i] != ' ' && j < MAX_NAME - 1) src[j++] = args[i++];
    src[j] = '\0';
    while (args[i] == ' ') i++;
    j = 0;
    while (args[i] && args[i] != ' ' && j < MAX_NAME - 1) dest[j++] = args[i++];
    dest[j] = '\0';

    if (!src[0] || !dest[0]) { print_color("E: UNKNOWN COMMAND: (SUDO CP <START> <END>\n", COLOR_RED); return; }
    int src_idx = fs_find(src, current_dir);
    if (src_idx == -1 || fs[src_idx].is_folder) { print_color("Error: Source file not found.\n", COLOR_RED); return; }
    if (fs_find(dest, current_dir) != -1) { print_color("Error: Destination already exists.\n", COLOR_RED); return; }

    int new_idx = fs_alloc();
    if (new_idx == -1) { print_color("Error: Storage full.\n", COLOR_RED); return; }

    fs[new_idx].used = 1; fs[new_idx].is_folder = 0; fs[new_idx].parent = current_dir;
    str_copy(fs[new_idx].name, dest, MAX_NAME);
    str_copy(fs[new_idx].data, fs[src_idx].data, MAX_DATA);
}

void cmd_pkg(const char* pkg_name) {
    if (!is_sudoted) {
        print_color("Permission denied. Use: sudo Pkg <package>\n", COLOR_MISC);
        return;
    }
    if (*pkg_name == '\0') { print_color("E: UNKNOWN COMMAND (SUDO PKG ___)\n", COLOR_RED); return; }
    if (str_eq(pkg_name, "calc") || str_eq(pkg_name, "notes") || str_eq(pkg_name, "net")) {
        print("Grabbing package: ");
        print(pkg_name);
        print("...\n");

        if (fs_find(pkg_name, 1) == -1) {
            int idx = fs_alloc();
            if (idx != -1) {
                fs[idx].used = 1; fs[idx].is_folder = 0; fs[idx].parent = 1;
                str_copy(fs[idx].name, pkg_name, MAX_NAME);
                str_copy(fs[idx].data, "Installed Package Binary", MAX_DATA);
            }
        }
        print_color("Installed into /system!\n", COLOR_MISC);
    } else {
        print_color("Package not found. Available: calc, notes, net\n", COLOR_MISC);
    }
}

static int parse_ipv4(const char *str, uint8_t out_ip[4]) {
    int part = 0;
    uint32_t val = 0;
    int has_digit = 0;

    for (int i = 0; str[i] != '\0'; i++) {
        char c = str[i];
        if (c >= '0' && c <= '9') {
            val = val * 10 + (uint32_t)(c - '0');
            if (val > 255) return 0;
            has_digit = 1;
        } else if (c == '.') {
            if (!has_digit || part >= 3) return 0;
            out_ip[part++] = (uint8_t)val;
            val = 0;
            has_digit = 0;
        } else {
            return 0;
        }
    }
    if (!has_digit || part != 3) return 0;
    out_ip[3] = (uint8_t)val;
    return 1;
}

static void print_u8(uint8_t n) {
    char buf[4];
    int i = 0;
    if (n == 0) {
        putChar('0');
        return;
    }
    while (n > 0) {
        buf[i++] = '0' + (n % 10);
        n /= 10;
    }
    while (i > 0) {
        putChar(buf[--i]);
    }
}

static void print_ip(const uint8_t ip[4]) {
    for (int i = 0; i < 4; i++) {
        print_u8(ip[i]);
        if (i < 3) putChar('.');
    }
}

void cmd_ping(const char *arg) {
    while (*arg == ' ') arg++;
    if (*arg == '\0') {
        print_color("E: NO WEB ADRESS SELECTED\n", COLOR_RED);
        return;
    }

    uint8_t target_ip[4];
    if (!parse_ipv4(arg, target_ip)) {
        print("Finding: ");
        print(arg);
        print("...\n");
        if (!net_dns_resolve(arg, target_ip)) {
            print_color("ping: Could not connect to host:", COLOR_RED);
            print_color(arg, COLOR_RED);
            print("\n");
            return;
        }
    }

    print("Pinging IP: ");
    print_ip(target_ip);
    print("...\n");

    for (int i = 0; i < 4; i++) {
        if (net_ping(target_ip)) {
            print("Reply from ");
            print_ip(target_ip);
            print(": bytes=16 TTL=64\n");
        } else {
            print_color("E: Connection timed out\n", COLOR_RED);
            break;
        }
    }
}

// COMMAND_ROUTING
void execute_command(const char* input) {
    while (*input == ' ') input++;
    if (*input == '\0') return;

    if (starts_with(input, "sudo ")) {
        is_sudoted = 1;
        execute_command(input + 5);
        is_sudoted = 0;
    } else if (str_eq(input, "sudo"))  { print_color("sudo: Error Line 1:6: Expected Operation. (/help for command list)\n", COLOR_RED); }
    else if (starts_with(input, "pkg ")) { cmd_pkg(input + 4); }
    else if (str_eq(input, "pkg"))       { cmd_pkg(""); }
    else if (starts_with(input, "mkdir ")) { cmd_mkdir(input + 6); }
    else if (str_eq(input, "mkdir"))     { cmd_mkdir(""); }
    else if (starts_with(input, "rmdir ")) { cmd_rmdir(input + 6); }
    else if (str_eq(input, "rmdir"))     { cmd_rmdir(""); }
    else if (starts_with(input, "file "))  { cmd_file(input + 5); }
    else if (str_eq(input, "file"))      { cmd_file(""); }
    else if (starts_with(input, "rmfile ")) { cmd_rmfile(input + 7); }
    else if (str_eq(input, "rmfile"))    { cmd_rmfile(""); }
    else if (starts_with(input, "cd "))  { cmd_cd(input + 3); }
    else if (str_eq(input, "cd"))      { cmd_cd(""); }
    else if (str_eq(input, "ls"))       { cmd_ls(); }
    else if (starts_with(input, "ping ")) { cmd_ping(input + 5); }
    else if (str_eq(input, "ping"))       { cmd_ping(""); }
    else if (str_eq(input, "/help")) {
        print("Commands:\n");
        print("  sudo <cmd>     - Run command with permission\n");
        print("  pkg <name>     - Grab package (calc, notes, net)\n");
        print("  mkdir <dir>    - Create a folder\n");
        print("  rmdir <dir>    - Remove an empty folder\n");
        print("  file <name>    - Create a file\n");
        print("  rmfile <name>  - Remove a file\n");
        print("  cd <path>      - Go to folder (e.g. /system, .., /)\n");
        print("  ls             - List files and folders here\n");
        print("  cp <src> <dst> - Copy a file\n");
        print("  ping <host>    - Ping an IP or website\n");
    }
    else if (starts_with(input, "cp "))    { cmd_cp(input + 3); }
    else if (str_eq(input, "cp"))        { cmd_cp(""); }
    else {
        print_color("Sudo: Unknown command ", COLOR_RED);
        print(input);
        putChar('\n');
    }
}


void print_prompt(void) {
    const char* user = (sys_cfg.username[0] != '\0') ? sys_cfg.username : "root";
    const char* host = (sys_cfg.hostname[0] != '\0') ? sys_cfg.hostname : "host";

    print(user);
    print("@");
    print(host);
    if (current_dir != 0 && fs[current_dir].name[0] != '/') {
        print(":");
        print(fs[current_dir].name);
    }
    print("# ");
}



void hide_cursor(const char* line_buffer, size_t cursor_index, size_t line_len) {
    char under_cursor = (cursor_index < line_len) ? line_buffer[cursor_index] : ' ';
    drawCharAt(under_cursor, terminal_color, cursor_col, cursor_row);
}

// DRAW _ CURSOR
void draw_cursor_char(char ch) {
    drawCharAt(ch, terminal_color, cursor_col, cursor_row);
}

void redraw_line(size_t start_row, size_t start_col, const char* buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (start_col + i < term_cols) {
            drawCharAt(buf[i], terminal_color, start_col + i, start_row);
        }
    }
    // Clear the trailing character after backspace
    if (start_col + len < term_cols) {
        drawCharAt(' ', terminal_color, start_col + len, start_row);
    }
}


//KERNAL ENTRY POINT
#include "disk.h"

// Ensure load_system_config() uses disk_read_sector() instead of ata_read_sector()
// void load_system_config(void) {
//     uint8_t buf[512];
//     if (!disk_read_sector(CFG_LBA, buf)) {
//         return;
//     }

//     struct system_config* cfg = (struct system_config*)buf;
//     if (cfg->magic == CFG_MAGIC) {
//         for (int i = 0; i < 32; i++) {
//             current_user[i] = cfg->username[i];
//             current_host[i] = cfg->hostname[i];
//             sudo_password[i] = cfg->password[i];
//         }
//         current_user[31] = '\0';
//         current_host[31] = '\0';
//         sudo_password[31] = '\0';
//     }
// }

void kernel_main(uint32_t magic, uint32_t mb2_addr) {
    // 1. Initialize graphics framebuffer first so boot logs are visible
    if (magic == MULTIBOOT2_BOOTLOADER_MAGIC) {
        init_mb2_fb(mb2_addr);
    }

    disableCursor();
    clearScreen();

    // 2. Initialize AHCI SATA controller and load saved user/hostname/password config
    disk_init();
    if (disk_is_ahci()) {
        print_color("AHCI SATA Controller Initialized!\n", COLOR_MISC);
    } else {
        print_color("W: No AHCI SATA drive detected.\n", COLOR_RED);
    }

    fs_init();
    load_system_config();

    // 3. Initialize RTL8139 NIC and test network connectivity
    uint32_t nic_io_base = pci_find_rtl8139();
    if (nic_io_base != 0) {
        rtl8139_init(nic_io_base);
        print_color("RTL8139 Initialized!\n", COLOR_MISC);

        uint8_t gw[4] = {8, 8, 8, 8};
        if (net_ping(gw)) {
            print_color("PING TEST: 8.8.8.8 (google.com): SUCCESS\n", COLOR_MISC);
        } else {
            print_color("PING TEST: 8.8.8.8 (google.com): TIMEOUT\n", COLOR_RED);
        }
    } else {
        print_color("E: NO RTL8139 NIC FOUND.\n", COLOR_RED);
    }

    // 4. Start interactive shell loop
    print("Saturn OS FONT DONE\n");
    print("Commands: Sudo, Pkg, Mkdir, Rmdir, File, Rmfile, cd, ls, Cp\n\n");
    print_prompt();

    char line_buffer[64];
    size_t line_len = 0;
    size_t cursor_index = 0;
    size_t prompt_start_col = cursor_col;

    uint32_t blink_counter = 0;
    int cursor_visible = 1;
    draw_cursor_char('|');

    while (1) {
        blink_counter++;
        if (blink_counter >= 3000000) {
            blink_counter = 0;
            cursor_visible = !cursor_visible;
            if (cursor_visible) {
                draw_cursor_char('|');
            } else {
                hide_cursor(line_buffer, cursor_index, line_len);
            }
        }

        uint8_t key = keyboardPoll();
        if (key == 0) continue;

        hide_cursor(line_buffer, cursor_index, line_len);

        if (key == KEY_LEFT) {
            if (cursor_index > 0) {
                cursor_index--;
                cursor_col--;
            }
        } else if (key == KEY_RIGHT) {
            if (cursor_index < line_len) {
                cursor_index++;
                cursor_col++;
            }
        } else if (key == '\n') {
            putChar('\n');
            line_buffer[line_len] = '\0';
            execute_command(line_buffer);

            line_len = 0;
            cursor_index = 0;
            print_prompt();
            prompt_start_col = cursor_col;
        } else if (key == '\b') {
            if (cursor_index > 0) {
                for (size_t i = cursor_index - 1; i < line_len - 1; i++) {
                    line_buffer[i] = line_buffer[i + 1];
                }
                line_len--;
                cursor_index--;
                cursor_col--;
                redraw_line(cursor_row, prompt_start_col, line_buffer, line_len);
            }
        } else if (line_len < sizeof(line_buffer) - 1) {
            for (size_t i = line_len; i > cursor_index; i--) {
                line_buffer[i] = line_buffer[i - 1];
            }
            line_buffer[cursor_index] = (char)key;
            line_len++;
            cursor_index++;
            cursor_col++;
            redraw_line(cursor_row, prompt_start_col, line_buffer, line_len);
        }

        blink_counter = 0;
        cursor_visible = 1;
        draw_cursor_char('|');
    }
}
