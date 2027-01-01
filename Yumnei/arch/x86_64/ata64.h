#ifndef YUMNEI_ATA64_H
#define YUMNEI_ATA64_H
#include <stdint.h>
int yn_ata64_init(void);
int yn_ata64_init_device(uint8_t channel,uint8_t drive);
uint64_t yn_ata64_sector_count(void);
int yn_ata64_has_lba48(void);
int yn_ata64_read(uint64_t lba,uint32_t sectors,void *buffer);
int yn_ata64_write(uint64_t lba,uint32_t sectors,const void *buffer);
/* 1 when the active "ATA" device is actually an AHCI/SATA disk. */
int yn_ata64_using_ahci(void);
#endif
