#include "ahci.h"

#define SATA_SIG_ATA         0x00000101
#define HBA_PORT_DET_PRESENT 3
#define HBA_PORT_IPM_ACTIVE  1

#define ATA_CMD_READ_DMA_EX  0x25
#define ATA_CMD_WRITE_DMA_EX 0x35
#define ATA_CMD_IDENTIFY     0xEC
#define FIS_TYPE_REG_H2D     0x27

typedef volatile struct {
    uint32_t clb;
    uint32_t clbu;
    uint32_t fb;
    uint32_t fbu;
    uint32_t is;
    uint32_t ie;
    uint32_t cmd;
    uint32_t rsv0;
    uint32_t tfd;
    uint32_t sig;
    uint32_t ssts;
    uint32_t sctl;
    uint32_t serr;
    uint32_t sact;
    uint32_t ci;
    uint32_t sntf;
    uint32_t fbs;
    uint32_t rsv1[11];
    uint32_t vendor[4];
} HBA_PORT;

typedef volatile struct {
    uint32_t cap;
    uint32_t ghc;
    uint32_t is;
    uint32_t pi;
    uint32_t vs;
    uint32_t ccc_ctl;
    uint32_t ccc_pts;
    uint32_t em_loc;
    uint32_t em_ctl;
    uint32_t cap2;
    uint32_t bohc;
    uint8_t  rsv[0xA0 - 0x2C];
    uint8_t  vendor[0x100 - 0xA0];
    HBA_PORT ports[32];
} HBA_MEM;

typedef struct {
    uint8_t  cfl:5;
    uint8_t  a:1;
    uint8_t  w:1;
    uint8_t  p:1;
    uint8_t  r:1;
    uint8_t  b:1;
    uint8_t  c:1;
    uint8_t  rsv0:1;
    uint8_t  pmp:4;
    uint16_t prdtl;
    volatile uint32_t prdbc;
    uint32_t ctba;
    uint32_t ctbau;
    uint32_t rsv1[4];
} HBA_CMD_HEADER;

typedef struct {
    uint32_t dba;
    uint32_t dbau;
    uint32_t rsv0;
    uint32_t dbc:22;
    uint32_t rsv1:9;
    uint32_t i:1;
} HBA_PRDT_ENTRY;

typedef struct {
    uint8_t  cfis[64];
    uint8_t  acmd[16];
    uint8_t  rsv[48];
    HBA_PRDT_ENTRY prdt_entry[1];
} HBA_CMD_TBL;

typedef struct {
    uint8_t  fis_type;
    uint8_t  pmport:4;
    uint8_t  rsv0:3;
    uint8_t  c:1;
    uint8_t  command;
    uint8_t  featurel;
    uint8_t  lba0;
    uint8_t  lba1;
    uint8_t  lba2;
    uint8_t  device;
    uint8_t  lba3;
    uint8_t  lba4;
    uint8_t  lba5;
    uint8_t  featureh;
    uint8_t  countl;
    uint8_t  counth;
    uint8_t  icc;
    uint8_t  control;
    uint8_t  rsv1[4];
} FIS_REG_H2D;

static uint8_t dma_clb[1024] __attribute__((aligned(1024)));
static uint8_t dma_fb[256]   __attribute__((aligned(256)));
static uint8_t dma_ctba[256] __attribute__((aligned(128)));
static uint8_t dma_buf[512]  __attribute__((aligned(16)));

static HBA_MEM* abar = 0;
static HBA_PORT* active_port = 0;
static inline void outl(uint16_t port, uint32_t val) {
    __asm__ volatile ("outl %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint32_t inl(uint16_t port) {
    uint32_t ret;
    __asm__ volatile ("inl %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static uint32_t pci_read(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t addr = (1U << 31) | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) |
                    ((uint32_t)func << 8) | (offset & 0xFC);
    outl(0xCF8, addr);
    return inl(0xCFC);
}

static void pci_write(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t val) {
    uint32_t addr = (1U << 31) | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) |
                    ((uint32_t)func << 8) | (offset & 0xFC);
    outl(0xCF8, addr);
    outl(0xCFC, val);
}

static void zero_mem(void* ptr, uint32_t len) {
    uint8_t* p = (uint8_t*)ptr;
    for (uint32_t i = 0; i < len; i++) p[i] = 0;
}

static void copy_mem(void* dst, const void* src, uint32_t len) {
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (uint32_t i = 0; i < len; i++) d[i] = s[i];
}

static void port_rebase(HBA_PORT* port) {
    port->cmd &= ~0x0001;
    port->cmd &= ~0x0010;
    while ((port->cmd & 0x8000) || (port->cmd & 0x4000));

    zero_mem(dma_clb, sizeof(dma_clb));
    zero_mem(dma_fb, sizeof(dma_fb));
    zero_mem(dma_ctba, sizeof(dma_ctba));

    port->clb = (uint32_t)(uintptr_t)dma_clb;
    port->clbu = 0;
    port->fb = (uint32_t)(uintptr_t)dma_fb;
    port->fbu = 0;

    HBA_CMD_HEADER* cmdheader = (HBA_CMD_HEADER*)dma_clb;
    cmdheader[0].ctba = (uint32_t)(uintptr_t)dma_ctba;
    cmdheader[0].ctbau = 0;

    while (port->cmd & 0x8000);
    port->cmd |= 0x0010;
    port->cmd |= 0x0001;
}

int ahci_init(void) {
    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t slot = 0; slot < 32; slot++) {
            for (uint8_t func = 0; func < 8; func++) {
                uint32_t id = pci_read(bus, slot, func, 0x00);
                if ((id & 0xFFFF) == 0xFFFF) continue;

                uint32_t class_reg = pci_read(bus, slot, func, 0x08);
                uint8_t base_class = (class_reg >> 24) & 0xFF;
                uint8_t sub_class  = (class_reg >> 16) & 0xFF;
                uint8_t prog_if    = (class_reg >> 8) & 0xFF;

                if (base_class == 0x01 && sub_class == 0x06 && prog_if == 0x01) {
                    uint32_t cmd = pci_read(bus, slot, func, 0x04);
                    pci_write(bus, slot, func, 0x04, cmd | 0x06);

                    uint32_t bar5 = pci_read(bus, slot, func, 0x24);
                    abar = (HBA_MEM*)(uintptr_t)(bar5 & ~0xF);
                    abar->ghc |= (1U << 31);

                    uint32_t pi = abar->pi;
                    for (int i = 0; i < 32; i++) {
                        if (pi & (1U << i)) {
                            uint32_t ssts = abar->ports[i].ssts;
                            uint8_t det = ssts & 0x0F;
                            uint8_t ipm = (ssts >> 8) & 0x0F;
                            if (det == HBA_PORT_DET_PRESENT && ipm == HBA_PORT_IPM_ACTIVE) {
                                if (abar->ports[i].sig == SATA_SIG_ATA) {
                                    active_port = &abar->ports[i];
                                    port_rebase(active_port);
                                    return 1;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return 0;
}

static int ahci_rw(uint32_t lba, void* buf, int write) {
    if (!active_port) return 0;

    active_port->is = (uint32_t)-1;
    if (write) copy_mem(dma_buf, buf, 512);

    HBA_CMD_HEADER* cmdheader = (HBA_CMD_HEADER*)dma_clb;
    cmdheader[0].cfl = sizeof(FIS_REG_H2D) / sizeof(uint32_t);
    cmdheader[0].w = write ? 1 : 0;
    cmdheader[0].prdtl = 1;

    HBA_CMD_TBL* cmdtbl = (HBA_CMD_TBL*)dma_ctba;
    zero_mem(cmdtbl, sizeof(HBA_CMD_TBL));

    cmdtbl->prdt_entry[0].dba = (uint32_t)(uintptr_t)dma_buf;
    cmdtbl->prdt_entry[0].dbau = 0;
    cmdtbl->prdt_entry[0].dbc = 511;
    cmdtbl->prdt_entry[0].i = 1;

    FIS_REG_H2D* cmdfis = (FIS_REG_H2D*)(&cmdtbl->cfis);
    cmdfis->fis_type = FIS_TYPE_REG_H2D;
    cmdfis->c = 1;
    cmdfis->command = write ? ATA_CMD_WRITE_DMA_EX : ATA_CMD_READ_DMA_EX;
    cmdfis->lba0 = (uint8_t)(lba & 0xFF);
    cmdfis->lba1 = (uint8_t)((lba >> 8) & 0xFF);
    cmdfis->lba2 = (uint8_t)((lba >> 16) & 0xFF);
    cmdfis->device = 1 << 6;
    cmdfis->lba3 = (uint8_t)((lba >> 24) & 0xFF);
    cmdfis->countl = 1;

    int spin = 0;
    while ((active_port->tfd & (0x80 | 0x08)) && spin < 1000000) spin++;
    if (spin == 1000000) return 0;

    active_port->ci = 1;
    while (1) {
        if ((active_port->ci & 1) == 0) break;
        if (active_port->is & (1U << 30)) return 0;
    }

    if (!write) copy_mem(buf, dma_buf, 512);
    return 1;
}

int ahci_read_sector(uint32_t lba, void* buf) {
    return ahci_rw(lba, buf, 0);
}

int ahci_write_sector(uint32_t lba, const void* buf) {
    return ahci_rw(lba, (void*)buf, 1);
}

int ahci_identify(char* model_out, uint32_t* sectors_out) {
    if (!active_port) return 0;

    active_port->is = (uint32_t)-1;

    HBA_CMD_HEADER* cmdheader = (HBA_CMD_HEADER*)dma_clb;
    cmdheader[0].cfl = sizeof(FIS_REG_H2D) / sizeof(uint32_t);
    cmdheader[0].w = 0;
    cmdheader[0].prdtl = 1;

    HBA_CMD_TBL* cmdtbl = (HBA_CMD_TBL*)dma_ctba;
    zero_mem(cmdtbl, sizeof(HBA_CMD_TBL));

    cmdtbl->prdt_entry[0].dba = (uint32_t)(uintptr_t)dma_buf;
    cmdtbl->prdt_entry[0].dbau = 0;
    cmdtbl->prdt_entry[0].dbc = 511;
    cmdtbl->prdt_entry[0].i = 1;

    FIS_REG_H2D* cmdfis = (FIS_REG_H2D*)(&cmdtbl->cfis);
    cmdfis->fis_type = FIS_TYPE_REG_H2D;
    cmdfis->c = 1;
    cmdfis->command = ATA_CMD_IDENTIFY;
    cmdfis->device = 0;

    int spin = 0;
    while ((active_port->tfd & (0x80 | 0x08)) && spin < 1000000) spin++;
    if (spin == 1000000) return 0;

    active_port->ci = 1;
    while (1) {
        if ((active_port->ci & 1) == 0) break;
        if (active_port->is & (1U << 30)) return 0;
    }

    uint16_t* id = (uint16_t*)dma_buf;
    for (int i = 0; i < 20; i++) {
        uint16_t w = id[27 + i];
        model_out[i * 2]     = (char)(w >> 8);
        model_out[i * 2 + 1] = (char)(w & 0xFF);
    }
    model_out[40] = '\0';

    for (int i = 39; i >= 0; i--) {
        if (model_out[i] == ' ') model_out[i] = '\0';
        else break;
    }

    uint32_t lba48_low = ((uint32_t)id[101] << 16) | id[100];
    uint32_t lba28     = ((uint32_t)id[61] << 16) | id[60];
    *sectors_out = (lba48_low > 0) ? lba48_low : lba28;

    return 1;
}
