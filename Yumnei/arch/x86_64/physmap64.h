#ifndef YUMNEI_PHYSMAP64_H
#define YUMNEI_PHYSMAP64_H
#include <stddef.h>
#include <stdint.h>
/* Map a physical range for kernel/MMIO access. Identity-mapped below 1 GiB
   (the boot PD) is returned unchanged; higher physical pages are mapped
   once, 2 MiB at a time, through scratch PDs installed in PDPT slots 4..11
   (virtual 4 GiB..12 GiB) at VA = phys + 4 GiB for phys in [1 GiB, 8 GiB),
   or VA = phys for phys >= 4 GiB. Returns NULL on a bogus range. */
void *yn_map_phys(uint64_t phys, size_t length, int write);
#endif
