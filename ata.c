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

static void ata_wait_bsy(void) {
    while (inb(0x1F7) & 0x80);
}

static void ata_wait_drq(void) {
    while (!(inb(0x1F7) & 0x08));
}

void ata_write_sector(uint32_t lba, const uint8_t* buffer) {
    ata_wait_bsy();
    outb(0x1F6, 0xE0 | ((lba >> 24) & 0x0F)); // Primary Master + top 4 bits of LBA
    outb(0x1F2, 1);                           // Write 1 sector
    outb(0x1F3, (uint8_t)lba);
    outb(0x1F4, (uint8_t)(lba >> 8));
    outb(0x1F5, (uint8_t)(lba >> 16));
    outb(0x1F7, 0x30);                        // WRITE SECTORS command

    ata_wait_bsy();
    ata_wait_drq();

    const uint16_t* ptr = (const uint16_t*)buffer;
    for (int i = 0; i < 256; i++) {
        outw(0x1F0, ptr[i]);
    }

    // Flush drive write cache
    outb(0x1F7, 0xE7);
    ata_wait_bsy();
}
