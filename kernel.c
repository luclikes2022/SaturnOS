#include <stdint.h>
#include <stddef.h>
#include "pci.h"
#include "rtl8139.h"
#include "net.h"
#include "font32.h"
#include "ata.h"
#include "disk.h"
#include "xhci.h"
#include "usb_hid.h"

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
static uint32_t back_buf[1920 * 1080];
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
    if (x >= fb_width || y >= fb_height || x >= 1920 || y >= 1080) return;
    back_buf[y * fb_width + x] = color & 0xFFFFFF;
}

void fb_present_rect(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!fb_addr || w <= 0 || h <= 0) return;

    int32_t x1 = (x < 0) ? 0 : x;
    int32_t y1 = (y < 0) ? 0 : y;
    int32_t x2 = x + w;
    int32_t y2 = y + h;

    if (x2 > (int32_t)fb_width)  x2 = (int32_t)fb_width;
    if (y2 > (int32_t)fb_height) y2 = (int32_t)fb_height;

    if (x1 >= x2 || y1 >= y2) return;

    uint32_t ux = (uint32_t)x1;
    uint32_t uy = (uint32_t)y1;
    uint32_t uw = (uint32_t)(x2 - x1);
    uint32_t uh = (uint32_t)(y2 - y1);

    if (fb_bpp == 32) {
        for (uint32_t row = uy; row < uy + uh; row++) {
            uint32_t *dst = (uint32_t *)(fb_addr + row * fb_pitch) + ux;
            const uint32_t *src = &back_buf[row * fb_width + ux];
            for (uint32_t col = 0; col < uw; col++) {
                dst[col] = src[col];
            }
        }
    } else {
        uint32_t bpp = fb_bpp / 8;
        for (uint32_t row = uy; row < uy + uh; row++) {
            uint8_t *dst_row = fb_addr + row * fb_pitch;
            const uint32_t *src = &back_buf[row * fb_width + ux];
            for (uint32_t col = 0; col < uw; col++) {
                uint32_t c = src[col];
                uint8_t *p = dst_row + (ux + col) * bpp;
                p[0] = c & 0xFF;
                p[1] = (c >> 8) & 0xFF;
                p[2] = (c >> 16) & 0xFF;
            }
        }
    }
}


void fb_present(void) {
    if (!fb_addr) return;
    if (fb_bpp == 32) {
        for (uint32_t y = 0; y < fb_height; y++) {
            uint32_t *dst = (uint32_t *)(fb_addr + y * fb_pitch);
            const uint32_t *src = &back_buf[y * fb_width];
            for (uint32_t x = 0; x < fb_width; x++) {
                dst[x] = src[x];
            }
        }
    } else {
        uint32_t bpp = fb_bpp / 8;
        for (uint32_t y = 0; y < fb_height; y++) {
            uint8_t *row = fb_addr + y * fb_pitch;
            const uint32_t *src = &back_buf[y * fb_width];
            for (uint32_t x = 0; x < fb_width; x++) {
                uint32_t c = src[x];
                uint8_t *p = row + x * bpp;
                p[0] = c & 0xFF;
                p[1] = (c >> 8) & 0xFF;
                p[2] = (c >> 16) & 0xFF;
            }
        }
    }
}




void drawCharAt(char c, uint64_t color, size_t px, size_t py) {
    uint32_t bg = (uint32_t)(color >> 24) & 0xFFFFFF;
    uint32_t fg = (uint32_t)(color & 0xFFFFFF);

    uint32_t header_size = *(uint32_t*)&font32_psf[8];
    uint32_t bytes_per_glyph = *(uint32_t*)&font32_psf[20];
    const uint8_t* glyph = &font32_psf[header_size + ((uint8_t)c * bytes_per_glyph)];

    for (size_t y = 0; y < FONT_H; y++) {
        uint16_t row_bits = (glyph[y * 2] << 8) | glyph[y * 2 + 1];
        for (size_t x = 0; x < FONT_W; x++) {
            uint32_t pixel = (row_bits & (0x8000 >> x)) ? fg : bg;
            putPixel(px + x, py + y, pixel);
        }
    }
}



void disableCursor(void) {}

#define TERM_W 8
#define TERM_H 16

static int win_open = 1;
static int term_mode = 0;
static uint32_t win_x = 128, win_y = 64, win_w = 560, win_h = 384;
static size_t win_col_start = 18, win_row_start = 7;

static uint32_t blend_color(uint32_t bg, uint32_t fg, uint32_t alpha) {
    // alpha is 0..4
    uint32_t r = (((bg >> 16) & 0xFF) * (4 - alpha) + ((fg >> 16) & 0xFF) * alpha) / 4;
    uint32_t g = (((bg >> 8)  & 0xFF) * (4 - alpha) + ((fg >> 8)  & 0xFF) * alpha) / 4;
    uint32_t b = ((bg & 0xFF) * (4 - alpha) + (fg & 0xFF) * alpha) / 4;
    return (r << 16) | (g << 8) | b;
}

void drawTermCharAt(char c, uint64_t color, size_t col, size_t row) {
    if (!win_open) return;

    uint32_t sx = win_x + 12 + (col * TERM_W);
    uint32_t sy = win_y + 36 + (row * TERM_H);

    // Clip to window's inner right and bottom edges when scaling small
    if (sx + TERM_W > win_x + win_w - 12) return;
    if (sy + TERM_H > win_y + win_h - 12) return;

    uint32_t bg = (uint32_t)(color >> 24) & 0xFFFFFF;
    uint32_t fg = (uint32_t)(color & 0xFFFFFF);

    uint32_t header_size = *(uint32_t*)&font32_psf[8];
    uint32_t bytes_per_glyph = *(uint32_t*)&font32_psf[20];
    const uint8_t* glyph = &font32_psf[header_size + ((uint8_t)c * bytes_per_glyph)];

    for (size_t y = 0; y < TERM_H; y++) {
        size_t sy0 = y * 2;
        uint16_t r0 = (glyph[sy0 * 2] << 8) | glyph[sy0 * 2 + 1];
        uint16_t r1 = (glyph[(sy0 + 1) * 2] << 8) | glyph[(sy0 + 1) * 2 + 1];

        for (size_t x = 0; x < TERM_W; x++) {
            uint16_t m0 = 0x8000 >> (x * 2);
            uint16_t m1 = 0x4000 >> (x * 2);
            uint32_t lit = ((r0 & m0) ? 1 : 0) + ((r0 & m1) ? 1 : 0) +
                           ((r1 & m0) ? 1 : 0) + ((r1 & m1) ? 1 : 0);
            putPixel(sx + x, sy + y, blend_color(bg, fg, lit));
        }
    }
}



#define HIST_ROWS 48
#define HIST_COLS 120
static char hist_buf[HIST_ROWS][HIST_COLS];
static uint64_t hist_col_buf[HIST_ROWS][HIST_COLS];
static size_t hist_r = 0, hist_c = 0;

static void term_reset_history(void) {
    for (size_t r = 0; r < HIST_ROWS; r++) {
        for (size_t c = 0; c < HIST_COLS; c++) {
            hist_buf[r][c] = ' ';
            hist_col_buf[r][c] = COLOR_DEFAULT;
        }
    }
    hist_r = 0;
    hist_c = 0;
}

static void term_redraw_history(void) {
    uint32_t bg = (uint32_t)(terminal_color >> 24) & 0xFFFFFF;
    uint32_t body_y = win_y + 38;
    uint32_t body_h = (win_h > 40) ? (win_h - 40) : 0;
    for (uint32_t y = body_y; y < body_y + body_h; y++) {
        for (uint32_t x = win_x + 2; x < win_x + win_w - 2; x++) {
            putPixel(x, y, bg);
        }
    }

    size_t vis_cols = (win_w > 24) ? ((win_w - 24) / TERM_W) : 1;
    size_t vis_rows = (win_h > 44) ? ((win_h - 44) / TERM_H) : 1;

    // Count how many visual rows each history line takes at the current window width
    size_t total_vis_rows = 0;
    for (size_t r = 0; r <= hist_r && r < HIST_ROWS; r++) {
        size_t line_len = (r == hist_r) ? hist_c : 0;
        if (r < hist_r) {
            for (size_t c = HIST_COLS; c > 0; c--) {
                if (hist_buf[r][c - 1] != ' ') { line_len = c; break; }
            }
        }
        size_t wrapped = (line_len == 0) ? 1 : ((line_len + vis_cols - 1) / vis_cols);
        total_vis_rows += wrapped;
    }

    size_t skip_rows = (total_vis_rows > vis_rows) ? (total_vis_rows - vis_rows) : 0;
    size_t cur_vis_row = 0;
    size_t scr_r = 0;

    for (size_t r = 0; r <= hist_r && r < HIST_ROWS; r++) {
        size_t line_len = (r == hist_r) ? hist_c : 0;
        if (r < hist_r) {
            for (size_t c = HIST_COLS; c > 0; c--) {
                if (hist_buf[r][c - 1] != ' ') { line_len = c; break; }
            }
        }
        size_t chunks = (line_len == 0) ? 1 : ((line_len + vis_cols - 1) / vis_cols);

        for (size_t ch = 0; ch < chunks; ch++) {
            if (cur_vis_row >= skip_rows && scr_r < vis_rows) {
                for (size_t c = 0; c < vis_cols; c++) {
                    size_t idx = ch * vis_cols + c;
                    if (idx < line_len && idx < HIST_COLS && hist_buf[r][idx] != ' ') {
                        drawTermCharAt(hist_buf[r][idx], hist_col_buf[r][idx], c, scr_r);
                    }
                }
                if (r == hist_r && ch == chunks - 1) {
                    cursor_row = scr_r;
                    cursor_col = hist_c % vis_cols;
                }
                scr_r++;
            }
            cur_vis_row++;
        }
    }
}



void clearScreen(void) {
    term_reset_history();
    term_redraw_history();
}

void scrollSreen(void) {
    if (hist_r + 1 >= HIST_ROWS) {
        for (size_t r = 1; r < HIST_ROWS; r++) {
            for (size_t c = 0; c < HIST_COLS; c++) {
                hist_buf[r - 1][c] = hist_buf[r][c];
                hist_col_buf[r - 1][c] = hist_col_buf[r][c];
            }
        }
        for (size_t c = 0; c < HIST_COLS; c++) {
            hist_buf[HIST_ROWS - 1][c] = ' ';
            hist_col_buf[HIST_ROWS - 1][c] = terminal_color;
        }
        hist_r = HIST_ROWS - 1;
    }
    term_redraw_history();
}

void putChar(char character) {
    if (!win_open) return;

    size_t vis_cols = (win_w > 24) ? ((win_w - 24) / TERM_W) : 1;
    size_t vis_rows = (win_h > 44) ? ((win_h - 44) / TERM_H) : 1;

    if (character == '\n') {
        hist_c = 0;
        hist_r++;
        if (hist_r >= HIST_ROWS) {
            scrollSreen();
        } else {
            term_redraw_history();
        }
        return;
    }

    if (character == '\b') {
        if (hist_c > 0) {
            hist_c--;
            if (hist_r < HIST_ROWS && hist_c < HIST_COLS) {
                hist_buf[hist_r][hist_c] = ' ';
            }
            term_redraw_history();
        }
        return;
    }

    if (hist_r < HIST_ROWS && hist_c < HIST_COLS) {
        hist_buf[hist_r][hist_c] = character;
        hist_col_buf[hist_r][hist_c] = terminal_color;
    }
    hist_c++;

    // Only start a new history row when the physical buffer is completely full
    if (hist_c >= HIST_COLS) {
        hist_c = 0;
        hist_r++;
        if (hist_r >= HIST_ROWS) {
            scrollSreen();
            return;
        }
    }

    // Re-render wrapped history & update cursor_col / cursor_row cleanly
    term_redraw_history();
    (void)vis_cols;
    (void)vis_rows;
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


//PS2 / USB KEYBOARD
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
    return usb_hid_get_key();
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

static void draw_mouse(void);
static void mouse_poll(void);

static void net_ui_pump(void) {
    mouse_poll();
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
        draw_mouse();
        fb_present();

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
    draw_mouse();
    fb_present();

    for (int i = 0; i < 4; i++) {
        if (net_ping(target_ip)) {
            print("Reply from ");
            print_ip(target_ip);
            print(": bytes=16 TTL=64\n");
            draw_mouse();
            fb_present();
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
    drawTermCharAt(under_cursor, terminal_color, cursor_col, cursor_row);
}

void draw_cursor_char(char ch) {
    drawTermCharAt(ch, terminal_color, cursor_col, cursor_row);
}

void redraw_line(size_t start_row, size_t start_col, const char* buf, size_t len) {
    size_t vis_cols = (win_w > 24) ? ((win_w - 24) / TERM_W) : 1;

    for (size_t i = 0; i < len; i++) {
        if (start_col + i < vis_cols) {
            drawTermCharAt(buf[i], terminal_color, start_col + i, start_row);
        }
    }
    if (start_col + len < vis_cols) {
        drawTermCharAt(' ', terminal_color, start_col + len, start_row);
    }
}


//PS/2 MOUSE

static int mouse_x = 512;
static int mouse_y = 384;
static uint32_t mouse_under[12 * 12];
static int mouse_drawn = 0;

static const uint8_t cursor_bmp[12][12] = {
    {1,0,0,0,0,0,0,0,0,0,0,0},
    {1,1,0,0,0,0,0,0,0,0,0,0},
    {1,2,1,0,0,0,0,0,0,0,0,0},
    {1,2,2,1,0,0,0,0,0,0,0,0},
    {1,2,2,2,1,0,0,0,0,0,0,0},
    {1,2,2,2,2,1,0,0,0,0,0,0},
    {1,2,2,2,2,2,1,0,0,0,0,0},
    {1,2,2,2,2,2,2,1,0,0,0,0},
    {1,2,2,2,2,1,1,1,1,0,0,0},
    {1,2,1,1,2,1,0,0,0,0,0,0},
    {1,1,0,0,1,2,1,0,0,0,0,0},
    {0,0,0,0,0,1,1,0,0,0,0,0}
};

static uint32_t get_pixel(uint32_t x, uint32_t y) {
    if (x >= fb_width || y >= fb_height || x >= 1920 || y >= 1080) return 0;
    return back_buf[y * fb_width + x];
}

static void mouse_init(void) {
    mouse_x = fb_width / 2;
    mouse_y = fb_height / 2;
    mouse_drawn = 0;
}

static void draw_mouse(void) {
    if (mouse_drawn) return;
    for (int y = 0; y < 12; y++) {
        for (int x = 0; x < 12; x++) {
            mouse_under[y * 12 + x] = get_pixel(mouse_x + x, mouse_y + y);
            if (cursor_bmp[y][x] == 1) putPixel(mouse_x + x, mouse_y + y, 0x000000);
            if (cursor_bmp[y][x] == 2) putPixel(mouse_x + x, mouse_y + y, 0xFFFFFF);
        }
    }
    mouse_drawn = 1;
}

static void erase_mouse(void) {
    if (!mouse_drawn) return;
    for (int y = 0; y < 12; y++) {
        for (int x = 0; x < 12; x++) {
            putPixel(mouse_x + x, mouse_y + y, mouse_under[y * 12 + x]);
        }
    }
    mouse_drawn = 0;
}


// SHAPE & TEXT DRAWING

void fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    for (uint32_t dy = 0; dy < h; dy++) {
        for (uint32_t dx = 0; dx < w; dx++) {
            putPixel(x + dx, y + dy, color);
        }
    }
}

void draw_box(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    fill_rect(x, y, w, 2, color);
    fill_rect(x, y + h - 2, w, 2, color);
    fill_rect(x, y, 2, h, color);
    fill_rect(x + w - 2, y, 2, h, color);
}

void draw_circle(int cx, int cy, int r, uint32_t color) {
    for (int y = -r; y <= r; y++) {
        for (int x = -r; x <= r; x++) {
            if (x * x + y * y <= r * r) {
                putPixel((uint32_t)(cx + x), (uint32_t)(cy + y), color);
            }
        }
    }
}

// 1. Welcome Icon: Orange circle with white inner ring
void draw_icon_welcome(uint32_t x, uint32_t y, uint32_t size) {
    int r = (int)(size / 2);
    int cx = (int)x + r;
    int cy = (int)y + r;

    draw_circle(cx, cy, r, 0xE95420);          // Ubuntu-style orange outer circle
    draw_circle(cx, cy, r - 6, 0xFFFFFF);      // White inner ring
    draw_circle(cx, cy, r - 9, 0xE95420);      // Orange center cutout
}

// 2. Terminal Icon: Dark tile with crisp ">_" prompt
// 2. Terminal Icon: Dark tile with crisp ">_" prompt
void draw_icon_terminal(uint32_t x, uint32_t y, uint32_t size) {
    fill_rect(x, y, size, size, 0x242424);     // Dark terminal background
    draw_box(x, y, size, size, 0x555555);      // Subtle border

    uint32_t s  = size / 12;
    if (s < 2) s = 2;
    uint32_t px = x + (size / 6);
    uint32_t py = y + ((size - (7 * s)) / 2);

    // Draw '>' chevron
    for (uint32_t i = 0; i < 4; i++) {
        fill_rect(px + i * s, py + i * s, s, s, 0xFFFFFF);
        fill_rect(px + i * s, py + (6 - i) * s, s, s, 0xFFFFFF);
    }
    // Draw '_' underscore cursor
    fill_rect(px + 5 * s, py + 6 * s, 4 * s, s, 0x4AF626);
}


// 3. Super / Launcher Icon: Golden Saturn with tilted 3D ring
void draw_icon_saturn(uint32_t x, uint32_t y, uint32_t size) {
    int r = (int)(size / 2);
    if (r < 4) return;
    int cx = (int)x + r;
    int cy = (int)y + r;
    int planet_r = (r * 55) / 100;
    int rx2 = r * r;
    int ry = (r * 34) / 100;
    if (ry < 1) ry = 1;
    int ry2 = ry * ry;

    // Back half of tilted ring (drawn behind planet)
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int u = (dx * 7 + dy * 7) / 10;
            int v = (-dx * 7 + dy * 7) / 10;
            int dist = (u * u * 100) / rx2 + (v * v * 100) / ry2;
            if (dist >= 55 && dist <= 100 && v < 0) {
                putPixel((uint32_t)(cx + dx), (uint32_t)(cy + dy), 0xE5C168);
            }
        }
    }

    // Planet body (#B58731 golden-amber)
    draw_circle(cx, cy, planet_r, 0xB58731);

    // Front half of tilted ring (drawn over planet)
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int u = (dx * 7 + dy * 7) / 10;
            int v = (-dx * 7 + dy * 7) / 10;
            int dist = (u * u * 100) / rx2 + (v * v * 100) / ry2;
            if (dist >= 55 && dist <= 100 && v >= 0) {
                putPixel((uint32_t)(cx + dx), (uint32_t)(cy + dy), 0xF5D77F);
            }
        }
    }
}



void draw_text(uint32_t x, uint32_t y, const char *str, uint32_t fg, uint32_t bg) {
    uint64_t color = ((uint64_t)(bg & 0xFFFFFF) << 24) | (fg & 0xFFFFFF);
    uint32_t cur_x = x;
    uint32_t cur_y = y;

    int in_win = win_open &&
                 x >= win_x && x < (win_x + win_w) &&
                 y >= win_y && y < (win_y + win_h);

    uint32_t max_right  = in_win ? (win_x + win_w - 6) : fb_width;
    uint32_t max_bottom = in_win ? (win_y + win_h - 4) : fb_height;

    for (size_t i = 0; str[i] != '\0'; i++) {
        if (str[i] == '\n') {
            cur_x = x;
            cur_y += FONT_H;
            continue;
        }
        if (cur_x > x && (cur_x + FONT_W > max_right)) {
            cur_x = x;
            cur_y += FONT_H;
        }
        if (cur_y + FONT_H > max_bottom) break;

        drawCharAt(str[i], color, cur_x, cur_y);
        cur_x += FONT_W;
    }
}






// WINDOW MANAGER & MOUSE CLICKS

static uint8_t prev_btn = 0;
static char term_buf[64];
static size_t term_len = 0;
static size_t term_idx = 0;
static size_t prompt_col = 0;

// Drag/Resize state: 0=none, 1=move, 2=resize_right, 4=resize_bottom
static int drag_mode = 0;
static int drag_off_x = 0, drag_off_y = 0;

static void draw_desktop_bg(void) {
    fill_rect(0, 0, fb_width, fb_height, 0x241F31);

    fill_rect(0, 0, fb_width, 32, 0x131316);
    draw_text(16, 0, "Activities", 0xFFFFFF, 0x131316);
    draw_text((fb_width / 2) - 40, 0, "11:46", 0xFFFFFF, 0x131316);
    draw_text(fb_width - 144, 0, sys_cfg.username, 0xCCCCCC, 0x131316);

    fill_rect(0, 32, 56, fb_height - 32, 0x1A1A1F);
    fill_rect(55, 32, 1, fb_height - 32, 0x2E2E36);

    if (win_open) {
        fill_rect(4, term_mode ? 100 : 54, 4, 16, 0xE95420);
    }

    draw_icon_welcome(12, 46, 32);
    draw_icon_terminal(12, 92, 32);
    fill_rect(12, 138, 32, 32, 0xE66100);
    draw_icon_saturn(12, fb_height - 46, 32);
}


static void render_window_frame(int reset_term) {
    win_open = 1;
    draw_desktop_bg();

    fill_rect(win_x, win_y, win_w, win_h, 0x242424);
    fill_rect(win_x, win_y, win_w, 36, 0x303030);
    fill_rect(win_x, win_y + 36, win_w, 1, 0x1C1C1C);
    draw_box(win_x, win_y, win_w, win_h, 0x3D3D3D);
    draw_circle(win_x + win_w - 20, win_y + 18, 9, 0xE01B24);

    // Subtle resize grip in bottom-right corner
    fill_rect(win_x + win_w - 8, win_y + win_h - 4, 4, 2, 0x888888);
    fill_rect(win_x + win_w - 4, win_y + win_h - 8, 2, 4, 0x888888);

    if (term_mode) {
        char title_buf[96];
const char *u = (sys_cfg.username[0] != '\0') ? sys_cfg.username : "root";
const char *h = (sys_cfg.hostname[0] != '\0') ? sys_cfg.hostname : "host";
size_t tp = 0;
for (size_t i = 0; u[i] && tp < sizeof(title_buf) - 1; i++) title_buf[tp++] = u[i];
if (tp < sizeof(title_buf) - 1) title_buf[tp++] = '@';
for (size_t i = 0; h[i] && tp < sizeof(title_buf) - 1; i++) title_buf[tp++] = h[i];
const char *suffix = " Terminal";
for (size_t i = 0; suffix[i] && tp < sizeof(title_buf) - 1; i++) title_buf[tp++] = suffix[i];
title_buf[tp] = '\0';

draw_text(win_x + 16, win_y, title_buf, 0xFFFFFF, 0x303030);

        terminal_color = COLOR_DEFAULT;
        if (reset_term) {
            clearScreen();
            print("SaturnOS Terminal (/help for commands)\n");
            print_prompt();
            prompt_col = cursor_col;
            term_len = 0;
            term_idx = 0;
        } else {
            term_redraw_history();
            prompt_col = cursor_col - term_idx;
        }
        draw_cursor_char('|');
    } else {
        draw_text(win_x + 16, win_y, "Welcome", 0xFFFFFF, 0x303030);
        if (win_w >= 240 && win_h >= 160) {
            draw_text(win_x + 32, win_y + 64, "SaturnOS basic display manager. USER: ", 0x9A9996, 0x242424);
            draw_text(win_x + 32, win_y + 96, sys_cfg.username, 0xFFFFFF, 0x242424);
        }
        if (win_w >= 540 && win_h >= 192) {
            draw_text(win_x + 32, win_y + 128, "Click >_ Icon for a terminal", 0x2EC27E, 0x242424);
        }
    }
}

static void open_window(int as_terminal) {
    term_mode = as_terminal;
    render_window_frame(1);
}

static void handle_mouse_down(int x, int y) {
    // 1. Red close button on open window
    if (win_open && x >= (int)(win_x + win_w - 32) && x <= (int)(win_x + win_w - 8) &&
        y >= (int)(win_y + 6) && y <= (int)(win_y + 30)) {
        win_open = 0;
        term_mode = 0;
        drag_mode = 0;
        draw_desktop_bg();
        return;
    }

    // 2. Check window edges for resizing (8px grab zone on right and bottom edges)
    if (win_open) {
        int on_right  = (x >= (int)(win_x + win_w - 8) && x <= (int)(win_x + win_w + 4) &&
                         y >= (int)win_y && y <= (int)(win_y + win_h + 4));
        int on_bottom = (y >= (int)(win_y + win_h - 8) && y <= (int)(win_y + win_h + 4) &&
                         x >= (int)win_x && x <= (int)(win_x + win_w + 4));
        if (on_right || on_bottom) {
            drag_mode = (on_right ? 2 : 0) | (on_bottom ? 4 : 0);
            drag_off_x = (int)(win_x + win_w) - x;
            drag_off_y = (int)(win_y + win_h) - y;
            return;
        }

        // 3. Check titlebar (top 36px of window) for dragging/moving
        if (x >= (int)win_x && x <= (int)(win_x + win_w) &&
            y >= (int)win_y && y <= (int)(win_y + 36)) {
            drag_mode = 1;
            drag_off_x = x - (int)win_x;
            drag_off_y = y - (int)win_y;
            return;
        }
    }

    // 4. Blue dock icon (Welcome app)
    if (x >= 12 && x <= 44 && y >= 46 && y <= 78) {
        open_window(0);
        return;
    }

    // 5. Green dock icon (Terminal app)
    if (x >= 12 && x <= 44 && y >= 92 && y <= 124) {
        open_window(1);
        return;
    }
}

static void handle_mouse_drag(int x, int y) {
    if (!win_open || drag_mode == 0) return;

    uint32_t old_x = win_x, old_y = win_y, old_w = win_w, old_h = win_h;

    if (drag_mode == 1) {
        int nx = x - drag_off_x;
        int ny = y - drag_off_y;
        if (nx < 58) nx = 58;
        if (ny < 34) ny = 34;
        if (nx + (int)win_w > (int)fb_width)  nx = (int)fb_width - (int)win_w;
        if (ny + (int)win_h > (int)fb_height) ny = (int)fb_height - (int)win_h;
        win_x = (uint32_t)nx;
        win_y = (uint32_t)ny;
    } else {
        if (drag_mode & 2) {
            int nw = (x + drag_off_x) - (int)win_x;
            if (nw < 260) nw = 260;
            if (win_x + (uint32_t)nw > fb_width) nw = (int)(fb_width - win_x);
            win_w = (uint32_t)nw;
        }
        if (drag_mode & 4) {
            int nh = (y + drag_off_y) - (int)win_y;
            if (nh < 180) nh = 180;
            if (win_y + (uint32_t)nh > fb_height) nh = (int)(fb_height - win_y);
            win_h = (uint32_t)nh;
        }
    }

    render_window_frame(0);
    draw_mouse();

    // Only copy the combined bounding box of the old and new window positions
    uint32_t min_x = (old_x < win_x) ? old_x : win_x;
    uint32_t min_y = (old_y < win_y) ? old_y : win_y;
    uint32_t max_x = ((old_x + old_w) > (win_x + win_w)) ? (old_x + old_w) : (win_x + win_w);
    uint32_t max_y = ((old_y + old_h) > (win_y + win_h)) ? (old_y + old_h) : (win_y + win_h);
    fb_present_rect((int32_t)min_x - 4, (int32_t)min_y - 4, (int32_t)(max_x - min_x) + 8, (int32_t)(max_y - min_y) + 8);

}

static void mouse_poll(void) {
    int dx = 0, dy = 0, moved = 0;
    uint8_t btns = prev_btn;

    // Drain all queued USB HID mouse packets
    int udx = 0, udy = 0;
    uint8_t ubtns = 0;
    while (usb_hid_get_mouse(&udx, &udy, &ubtns)) {
        dx += udx * 2;
        dy += udy * 2;
        btns = ubtns;
        moved = 1;
    }

    int left_down     = (btns & 1) != 0;
    int left_pressed  = left_down && !(prev_btn & 1);
    int left_released = !left_down && (prev_btn & 1);
    prev_btn = btns;

    if (left_released) {
        drag_mode = 0;
    }

    if (moved || left_pressed) {
        int old_mx = mouse_x, old_my = mouse_y;
        erase_mouse();
        mouse_x += dx;
        mouse_y += dy;
        if (mouse_x < 0) mouse_x = 0;
        if (mouse_y < 0) mouse_y = 0;
        if (mouse_x > (int)fb_width - 12) mouse_x = fb_width - 12;
        if (mouse_y > (int)fb_height - 12) mouse_y = fb_height - 12;

        if (left_pressed) {
            handle_mouse_down(mouse_x, mouse_y);
            draw_mouse();
            fb_present();
        } else if (left_down && moved && drag_mode != 0) {
            handle_mouse_drag(mouse_x, mouse_y);
            draw_mouse();
            fb_present_rect((int32_t)old_mx - 2, (int32_t)old_my - 2, 24, 24);
            fb_present_rect((int32_t)mouse_x - 2, (int32_t)mouse_y - 2, 24, 24);
        } else {
            draw_mouse();
            fb_present_rect((int32_t)old_mx - 2, (int32_t)old_my - 2, 24, 24);
            fb_present_rect((int32_t)mouse_x - 2, (int32_t)mouse_y - 2, 24, 24);
        }
    }
}


static size_t prompt_hist_c = 0;

static void sync_term_input(void) {
    // Restore hist_c back to the end of the prompt and rewrite term_buf into hist_buf
    hist_c = prompt_hist_c;
    for (size_t i = 0; i < term_len && hist_c < HIST_COLS; i++) {
        hist_buf[hist_r][hist_c] = term_buf[i];
        hist_col_buf[hist_r][hist_c] = terminal_color;
        hist_c++;
    }
    // Clear any leftover characters after term_len on this history row
    for (size_t c = hist_c; c < HIST_COLS; c++) {
        hist_buf[hist_r][c] = ' ';
    }
    term_redraw_history();

    // Position the blinking cursor at term_idx (accounting for soft-wrap)
    size_t vis_cols = (win_w > 24) ? ((win_w - 24) / TERM_W) : 1;
    size_t vis_rows = (win_h > 44) ? ((win_h - 44) / TERM_H) : 1;
    size_t total_end_rows = (hist_c == 0) ? 1 : ((hist_c + vis_cols - 1) / vis_cols);
    size_t cur_offset = prompt_hist_c + term_idx;
    size_t cur_sub_row = cur_offset / vis_cols;
    size_t rows_from_bottom = (total_end_rows > 0) ? (total_end_rows - 1 - cur_sub_row) : 0;

    cursor_col = cur_offset % vis_cols;
    cursor_row = (cursor_row >= rows_from_bottom) ? (cursor_row - rows_from_bottom) : 0;
    if (cursor_row >= vis_rows) cursor_row = vis_rows - 1;
}

static void terminal_tick(void) {
    if (!win_open || !term_mode) return;

    uint8_t key = keyboardPoll();
    if (key == 0) return;

    erase_mouse();

    // Sync prompt_hist_c if this is the first key after print_prompt()
    if (term_len == 0 && prompt_hist_c != hist_c) {
        prompt_hist_c = hist_c;
    }

    if (key == KEY_LEFT) {
        if (term_idx > 0) {
            term_idx--;
            sync_term_input();
        }
    } else if (key == KEY_RIGHT) {
        if (term_idx < term_len) {
            term_idx++;
            sync_term_input();
        }
    } else if (key == '\n') {
        putChar('\n');
        term_buf[term_len] = '\0';
        execute_command(term_buf);
        term_len = 0;
        term_idx = 0;
        print_prompt();
        prompt_col = cursor_col;
        prompt_hist_c = hist_c;
    } else if (key == '\b') {
        if (term_idx > 0 && term_len > 0) {
            for (size_t i = term_idx - 1; i < term_len - 1; i++) {
                term_buf[i] = term_buf[i + 1];
            }
            term_len--;
            term_idx--;
            sync_term_input();
        }
    } else if (key >= 32 && key < 127 && term_len < sizeof(term_buf) - 1 && (prompt_hist_c + term_len) < HIST_COLS) {
        for (size_t i = term_len; i > term_idx; i--) {
            term_buf[i] = term_buf[i - 1];
        }
        term_buf[term_idx] = (char)key;
        term_len++;
        term_idx++;
        sync_term_input();
    }

    draw_cursor_char('|');
    draw_mouse();
    fb_present();
}


// KERNEL ENTRY POINT

void kernel_main(uint32_t magic, uint32_t mb2_addr) {
    if (magic == MULTIBOOT2_BOOTLOADER_MAGIC) {
        init_mb2_fb(mb2_addr);
    }

    disk_init();
    fs_init();
    load_system_config();

    uint32_t nic_io_base = pci_find_rtl8139();
    if (nic_io_base != 0) {
        rtl8139_init(nic_io_base);
    }

    open_window(0);

    if (xhci_init()) {
        usb_hid_init();
    }
    mouse_init();
    draw_mouse();
    fb_present();

    while (1) {
        mouse_poll();
        terminal_tick();
    }
}


