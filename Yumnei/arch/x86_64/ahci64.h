#ifndef YUMNEI_AHCI64_H
#define YUMNEI_AHCI64_H
#include <stdint.h>
#include <stddef.h>

/* AHCI (SATA) host-controller driver: polled, one command slot per port,
   DMA EXT read/write. Exposed through the same slot model the IDE driver
   uses (channel/drive pairs map onto the first four SATA ports present),
   so the rootfs and installer keep working unchanged on SATA machines. */
int yn_ahci_init(void); /* 0 = controller found and at least one SATA disk */
int yn_ahci_slot_for(int channel, int drive); /* slot index or -1 */
int yn_ahci_identify_slot(int slot, uint64_t *sectors_out, int *lba48_out,
                          char model_out[41]);
int yn_ahci_read(int slot, uint64_t lba, uint32_t count, void *buffer);
int yn_ahci_write(int slot, uint64_t lba, uint32_t count, const void *buffer);
/* ATAPI (SATA optical) ports, enumerated separately from ATA disks. */
int yn_ahci_atapi_count(void);
int yn_ahci_atapi_read_sectors(int index, uint32_t lba, uint32_t count, void *buf);
int yn_ahci_disk_count(void);
/* Per-port signature/link dump for cdchk diagnostics. */
int yn_ahci_diag(char *out, size_t cap);
#endif
