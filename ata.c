#include <stdint.h>
#include "ata.h"

static inline void outb(uint16_t port, uint8_t val) {
    asm volatile ("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    asm volatile ("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static inline void outw(uint16_t port, uint16_t val) {
    asm volatile ("outw %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint16_t inw(uint16_t port) {
    uint16_t ret;
    asm volatile ("inw %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static void ata_wait_bsy(void) {
    while (inb(0x1F7) & 0x80);
}

static void ata_wait_drq(void) {
    while (!(inb(0x1F7) & 0x08));
}

int ata_identify(char* model_out, uint32_t* sectors_out) {
    outb(0x1F6, 0xA0);
    outb(0x1F2, 0);
    outb(0x1F3, 0);
    outb(0x1F4, 0);
    outb(0x1F5, 0);
    outb(0x1F7, 0xEC);

    uint8_t status = inb(0x1F7);
    if (status == 0 || status == 0xFF) return 0;

    while (inb(0x1F7) & 0x80);
    if (inb(0x1F4) != 0 || inb(0x1F5) != 0) return 0;

    while (!(inb(0x1F7) & 0x08)) {
        if (inb(0x1F7) & 0x01) return 0;
    }

    uint16_t info[256];
    for (int i = 0; i < 256; i++) {
        info[i] = inw(0x1F0);
    }

    int pos = 0;
    for (int w = 27; w <= 46; w++) {
        model_out[pos++] = (char)(info[w] >> 8);
        model_out[pos++] = (char)(info[w] & 0xFF);
    }
    model_out[40] = '\0';
    for (int i = 39; i >= 0 && model_out[i] == ' '; i--) {
        model_out[i] = '\0';
    }

    *sectors_out = ((uint32_t)info[61] << 16) | info[60];
    return 1;
}

void ata_write_sector(uint32_t lba, const uint8_t* buffer) {
    ata_wait_bsy();
    outb(0x1F6, 0xE0 | ((lba >> 24) & 0x0F));
    outb(0x1F2, 1);
    outb(0x1F3, (uint8_t)lba);
    outb(0x1F4, (uint8_t)(lba >> 8));
    outb(0x1F5, (uint8_t)(lba >> 16));
    outb(0x1F7, 0x30);

    ata_wait_bsy();
    ata_wait_drq();

    const uint16_t* ptr = (const uint16_t*)buffer;
    for (int i = 0; i < 256; i++) {
        outw(0x1F0, ptr[i]);
    }

    outb(0x1F7, 0xE7);
    ata_wait_bsy();
}

void ata_read_sector(uint32_t lba, uint8_t* buffer) {
    ata_wait_bsy();
    outb(0x1F6, 0xE0 | ((lba >> 24) & 0x0F));
    outb(0x1F2, 1);
    outb(0x1F3, (uint8_t)lba);
    outb(0x1F4, (uint8_t)(lba >> 8));
    outb(0x1F5, (uint8_t)(lba >> 16));
    outb(0x1F7, 0x20);

    ata_wait_bsy();
    ata_wait_drq();

    uint16_t* ptr = (uint16_t*)buffer;
    for (int i = 0; i < 256; i++) {
        ptr[i] = inw(0x1F0);
    }
}
