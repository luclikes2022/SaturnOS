#ifndef ATA_H
#define ATA_H

#include <stdint.h>

int ata_identify(char* model_out, uint32_t* sectors_out);
void ata_write_sector(uint32_t lba, const uint8_t* buffer);
void ata_read_sector(uint32_t lba, uint8_t* buffer);

#endif
