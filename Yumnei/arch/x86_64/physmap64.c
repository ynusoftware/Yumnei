/* On-demand physical mapping for PCI MMIO (xHCI BARs are often above the
   1 GiB boot identity map) and ACPI tables. Single-threaded kernel, so a
   small static set of scratch page directories is enough: PDPT slots
   4..11 each cover 1 GiB of virtual space and are populated lazily with
   2 MiB pages. Slots 0-3 are owned by boot/user/net code and never touched. */
#include "physmap64.h"
#include <string.h>

extern uint64_t boot_pdpt[];
static uint64_t scratch_pd[8][512] __attribute__((aligned(4096)));

static void reload_cr3(void)
{
    uint64_t cr3;
    __asm__ volatile("mov %%cr3,%0" : "=r"(cr3));
    __asm__ volatile("mov %0,%%cr3" ::"r"(cr3) : "memory");
}

void *yn_map_phys(uint64_t phys, size_t length, int write)
{
    (void)write; /* scratch mappings are always supervisor read/write */
    if (!length || phys + length < phys) return NULL;
    if (phys + length <= (1ull << 30)) return (void *)(uintptr_t)phys;

    uint64_t first_chunk = phys >> 21, last_chunk = (phys + length - 1) >> 21;
    if (last_chunk - first_chunk > 4095) return NULL;
    for (uint64_t chunk = first_chunk; chunk <= last_chunk; ++chunk) {
        uint64_t p = chunk << 21;
        uint64_t giB = p >> 30;              /* which 1 GiB physical chunk */
        uint64_t slot, va_base;
        if (p >= (4ull << 30) && giB < 12) { slot = giB; va_base = giB << 30; }
        else if (giB >= 1 && giB < 8)      { slot = 4 + giB; va_base = (4 + giB) << 30; }
        else return NULL;
        uint64_t *pd = scratch_pd[slot - 4];
        if (!(boot_pdpt[slot] & 1u)) {
            memset(pd, 0, sizeof(scratch_pd[0]));
            boot_pdpt[slot] = (uint64_t)(uintptr_t)pd | 1u | 2u;
        }
        (void)va_base;
        pd[(p >> 21) & 511u] = p | 0x83u; /* present, writable, 2 MiB page */
    }
    reload_cr3();
    if (phys >= (4ull << 30)) return (void *)(uintptr_t)phys;
    return (void *)(uintptr_t)(phys + (4ull << 30));
}
