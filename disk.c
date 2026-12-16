#include "disk.h"
#include "ahci.h"

static int use_ahci = 0;

void disk_init(void) {
    use_ahci = ahci_init();
}

int disk_is_ahci(void) {
    return use_ahci;
}

int disk_identify(char* model_out, uint32_t* sectors_out) {
    if (!use_ahci) return 0;
    return ahci_identify(model_out, sectors_out);
}

int disk_read_sector(uint32_t lba, uint8_t* buf) {
    if (!use_ahci) return 0;
    return ahci_read_sector(lba, buf);
}

int disk_write_sector(uint32_t lba, const uint8_t* buf) {
    if (!use_ahci) return 0;
    return ahci_write_sector(lba, buf);
}
