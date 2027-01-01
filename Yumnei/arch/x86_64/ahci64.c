/* AHCI (Serial ATA) host controller: polled DMA EXT transfers.
   One command slot (slot 0) is used per port, issued strictly
   sequentially, which keeps this small enough for a hobby kernel while
   real drives (VBox AHCI, Intel ICH/PCH AHCI, QEMU) work through the
   standard command-list / FIS / PRDT machinery. */
#include "ahci64.h"
#include "physmap64.h"
#include <stddef.h>
#include <string.h>

static inline void a_outl(uint16_t p, uint32_t v) { __asm__ volatile("outl %0,%1" ::"a"(v), "Nd"(p)); }
static inline uint32_t a_inl(uint16_t p) { uint32_t v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void a_pause(void) { __asm__ volatile("pause"); }

#define AHCI_MAX_PORTS 8
#define AHCI_BATCH_SECTORS 128u

/* HBA registers */
#define HBA_CAP   0x00u
#define HBA_GHC   0x04u
#define HBA_IS    0x08u
#define HBA_PI    0x0cu
#define PORT_REGS(n) (0x100u + (uint32_t)(n) * 0x80u)
#define PxCLB     0x00u
#define PxCLBU    0x04u
#define PxFB      0x08u
#define PxFBU     0x0cu
#define PxIS      0x10u
#define PxIE      0x14u
#define PxCMD     0x18u
#define PxTFD     0x1cu
#define PxSIG     0x20u
#define PxSSTS    0x28u
#define PxSERR    0x30u
#define PxCI      0x40u

#define GHC_AE (1u << 31)
#define GHC_HR (1u << 0)
#define CMD_ST (1u << 0)
#define CMD_SUD (1u << 1)
#define CMD_POD (1u << 2)
#define CMD_FRE (1u << 4)
#define TFD_DRQ (1u << 3)
#define TFD_ERR (1u << 4)
#define TFD_BSY (1u << 7)
#define IS_TFES (1u << 30)
#define SIG_SATA 0x00000101u
#define SIG_ATAPI 0xeb140101u
#define ATA_CMD_PACKET 0xa0u

#define FIS_TYPE_REG_H2D 0x27u
#define ATA_CMD_READ_DMA_EXT 0x25u
#define ATA_CMD_WRITE_DMA_EXT 0x35u
#define ATA_CMD_FLUSH_EXT 0xEAu
#define ATA_CMD_IDENTIFY 0xECu

struct ahci_port_mem {
    uint32_t cmd_list[32][8] __attribute__((aligned(1024)));
    uint8_t fis[256] __attribute__((aligned(256)));
    uint8_t cmd_table[4096] __attribute__((aligned(1024)));
};
struct ahci_disk_info {
    int hba_port;
    uint64_t sectors;
    int lba48;
    char model[41];
};

static volatile uint8_t *ahci_mmio;
static struct ahci_port_mem ahci_mem[AHCI_MAX_PORTS];
static struct ahci_disk_info ahci_disks[AHCI_MAX_PORTS];
static int ahci_disk_count;
static struct ahci_port_mem ahci_atapi_mem[AHCI_MAX_PORTS];
static int ahci_atapi_port[AHCI_MAX_PORTS];
static int ahci_atapi_count;
static int ahci_init_done;
static int ahci_init_rc = -1;

static uint32_t ahci_rd(uint32_t off) { return *(volatile uint32_t *)(ahci_mmio + off); }
static void ahci_wr(uint32_t off, uint32_t v) { *(volatile uint32_t *)(ahci_mmio + off) = v; }
static uint64_t phys_of(const void *p) { return (uint64_t)(uintptr_t)p; }
static void ahci_barrier(void) { __asm__ volatile("" ::: "memory"); }

static uint32_t ahci_pci_read32(uint32_t addr)
{
    a_outl(0xcf8u, addr);
    return a_inl(0xcfcu);
}
static void ahci_pci_write32(uint32_t addr, uint32_t v)
{
    a_outl(0xcf8u, addr);
    a_outl(0xcfcu, v);
}
static int ahci_find_controller(uint64_t *bar_out)
{
    for (uint32_t bus = 0; bus < 256u; ++bus)
        for (uint32_t slot = 0; slot < 32u; ++slot)
            for (uint32_t func = 0; func < 8u; ++func) {
                uint32_t addr = 0x80000000u | (bus << 16) | (slot << 11) | (func << 8);
                uint32_t id = ahci_pci_read32(addr);
                if ((id & 0xffffu) == 0xffffu) { if (!func) break; else continue; }
                uint32_t cls = ahci_pci_read32(addr + 8u);
                uint8_t base = (uint8_t)(cls >> 24), sub = (uint8_t)(cls >> 16),
                        prog = (uint8_t)(cls >> 8);
                if (base != 0x01u || sub != 0x06u || prog != 0x01u) continue;
                uint32_t bar_lo = ahci_pci_read32(addr + 0x24u); /* BAR5 = ABAR */
                if (!bar_lo || (bar_lo & 1u)) continue;
                uint64_t phys = bar_lo & ~0xfu;
                if (bar_lo & 6u)
                    phys |= (uint64_t)ahci_pci_read32(addr + 0x28u) << 32;
                if (!phys) continue;
                uint32_t cmd = ahci_pci_read32(addr + 4u);
                ahci_pci_write32(addr + 4u, cmd | 6u); /* memory + bus master */
                *bar_out = phys;
                return 0;
            }
    return -2;
}
static int ahci_spin_until(uint32_t off, uint32_t mask, uint32_t value)
{
    for (uint64_t i = 0; i < 100000000ull; ++i) {
        if ((ahci_rd(off) & mask) == value) return 0;
        a_pause();
    }
    return -1;
}

/* Issue one command on slot 0 of a port. Buffer must be a physically
   contiguous identity-mapped kernel buffer (true for all callers here). */
static int ahci_issue(int slot, uint8_t cmd, uint64_t lba, uint32_t sec_count,
                      void *buf, uint32_t buf_len, int is_write)
{
    /* Per-slot memory (programmed into PxCLB at init), per-HBA-port regs. */
    struct ahci_port_mem *mem = &ahci_mem[slot];
    uint32_t base = PORT_REGS(ahci_disks[slot].hba_port);
    uint32_t prdtl = 0;
    if (buf_len) {
        prdtl = (buf_len + 65535u) / 65536u;
        if (prdtl > 64u) return -1;
    }
    uint32_t *hdr = mem->cmd_list[0];
    memset(hdr, 0, 32);
    hdr[0] = 5u | (is_write ? (1u << 6) : 0u) | (1u << 10) | (prdtl << 16);
    hdr[2] = (uint32_t)phys_of(mem->cmd_table);
    hdr[3] = (uint32_t)(phys_of(mem->cmd_table) >> 32);

    memset(mem->cmd_table, 0, 0x80u + prdtl * 16u);
    uint8_t *fis = mem->cmd_table;
    fis[0] = FIS_TYPE_REG_H2D;
    fis[1] = 0x80u; /* C = command */
    fis[2] = cmd;
    if (cmd == ATA_CMD_READ_DMA_EXT || cmd == ATA_CMD_WRITE_DMA_EXT) {
        fis[4] = (uint8_t)lba;
        fis[5] = (uint8_t)(lba >> 8);
        fis[6] = (uint8_t)(lba >> 16);
        fis[8] = (uint8_t)(lba >> 24);
        fis[9] = (uint8_t)(lba >> 32);
        fis[10] = (uint8_t)(lba >> 40);
        fis[12] = (uint8_t)sec_count;
        fis[13] = (uint8_t)(sec_count >> 8);
    }
    uint8_t *prdt = mem->cmd_table + 0x80;
    for (uint32_t i = 0; i < prdtl; ++i) {
        uint32_t chunk = buf_len - i * 65536u;
        if (chunk > 65536u) chunk = 65536u;
        uint32_t *e = (uint32_t *)(prdt + i * 16u);
        uint64_t addr = phys_of((uint8_t *)buf + i * 65536u);
        e[0] = (uint32_t)addr;
        e[1] = (uint32_t)(addr >> 32);
        e[2] = 0;
        e[3] = (chunk - 1u) | (i + 1u == prdtl ? (1u << 31) : 0u);
    }
    ahci_barrier();
    ahci_wr(base + PxIS, 0xffffffffu);
    ahci_wr(base + PxCI, 1u);
    for (uint64_t i = 0; i < 100000000ull; ++i) {
        if (!(ahci_rd(base + PxCI) & 1u)) break;
        if ((ahci_rd(base + PxTFD) & (TFD_ERR | TFD_BSY)) == TFD_ERR ||
            (ahci_rd(base + PxIS) & IS_TFES)) {
            ahci_wr(base + PxSERR, 0xffffffffu);
            ahci_wr(base + PxIS, 0xffffffffu);
            return -1;
        }
        if (i + 1u == 100000000ull) return -1;
        a_pause();
    }
    if ((ahci_rd(base + PxTFD) & TFD_ERR) || (ahci_rd(base + PxIS) & IS_TFES)) {
        ahci_wr(base + PxSERR, 0xffffffffu);
        ahci_wr(base + PxIS, 0xffffffffu);
        return -1;
    }
    if (buf_len && hdr[1] != buf_len) return -1; /* PRDBC short transfer */
    return 0;
}

static int ahci_identify_port(int slot, uint16_t identify[256])
{
    static uint16_t buf_data[256] __attribute__((aligned(16)));
    memset(buf_data, 0, sizeof(buf_data));
    if (ahci_issue(slot, ATA_CMD_IDENTIFY, 0, 0, buf_data, 512, 0) != 0)
        return -1;
    memcpy(identify, buf_data, 512);
    return 0;
}

/* Issue one 12/16-byte ATAPI packet (device->host data) on an ATAPI port. */
static int ahci_atapi_issue(int index, const uint8_t cdb[16],
                            void *buf, uint32_t buf_len)
{
    if (index < 0 || index >= ahci_atapi_count) return -1;
    int hba_port = ahci_atapi_port[index];
    struct ahci_port_mem *mem = &ahci_atapi_mem[index];
    uint32_t base = PORT_REGS(hba_port);
    uint32_t prdtl = buf_len ? (buf_len + 65535u) / 65536u : 0;
    if (prdtl > 1u) return -1; /* CD reads are one 2048-byte sector here */

    uint32_t *hdr = mem->cmd_list[0];
    memset(hdr, 0, 32);
    /* CFL=5 dwords, A=1 (ATAPI), C=1, PRDTL. W=0 (device to host). */
    hdr[0] = 5u | (1u << 5) | (1u << 10) | (prdtl << 16);
    hdr[2] = (uint32_t)phys_of(mem->cmd_table);
    hdr[3] = (uint32_t)(phys_of(mem->cmd_table) >> 32);

    memset(mem->cmd_table, 0, 0x80u + prdtl * 16u);
    uint8_t *fis = mem->cmd_table;
    fis[0] = FIS_TYPE_REG_H2D;
    fis[1] = 0x80u;          /* C = command */
    fis[2] = ATA_CMD_PACKET;  /* 0xA0 */
    fis[3] = 0x01u;           /* Features: DMA */
    /* ATAPI packet command block lives at command-table offset 0x40. */
    memcpy(mem->cmd_table + 0x40, cdb, 16);
    if (prdtl) {
        uint8_t *prdt = mem->cmd_table + 0x80;
        uint32_t *e = (uint32_t *)prdt;
        uint64_t addr = phys_of(buf);
        e[0] = (uint32_t)addr;
        e[1] = (uint32_t)(addr >> 32);
        e[2] = 0;
        e[3] = (buf_len - 1u) | (1u << 31);
    }
    ahci_barrier();
    ahci_wr(base + PxIS, 0xffffffffu);
    ahci_wr(base + PxCI, 1u);
    for (uint64_t i = 0; i < 100000000ull; ++i) {
        if (!(ahci_rd(base + PxCI) & 1u)) break;
        if ((ahci_rd(base + PxTFD) & TFD_ERR) ||
            (ahci_rd(base + PxIS) & IS_TFES)) {
            ahci_wr(base + PxSERR, 0xffffffffu);
            ahci_wr(base + PxIS, 0xffffffffu);
            return -1;
        }
        if (i + 1u == 100000000ull) return -1;
        a_pause();
    }
    if ((ahci_rd(base + PxTFD) & TFD_ERR) || (ahci_rd(base + PxIS) & IS_TFES))
        return -1;
    return 0;
}
int yn_ahci_atapi_read_sectors(int index, uint32_t lba, uint32_t count, void *buf)
{
    if (index < 0 || index >= ahci_atapi_count || !buf || !count) return -1;
    uint8_t *out = buf;
    while (count) {
        uint32_t batch = count > 16u ? 16u : count; /* <=32 KiB per packet */
        uint8_t cdb[16] = {0};
        cdb[0] = 0x28; /* READ(10) */
        cdb[2] = (uint8_t)(lba >> 24);
        cdb[3] = (uint8_t)(lba >> 16);
        cdb[4] = (uint8_t)(lba >> 8);
        cdb[5] = (uint8_t)lba;
        cdb[7] = (uint8_t)(batch >> 8);
        cdb[8] = (uint8_t)batch;
        if (ahci_atapi_issue(index, cdb, out, batch * 2048u) != 0) return -1;
        out += batch * 2048u;
        lba += batch;
        count -= batch;
    }
    return 0;
}
int yn_ahci_atapi_count(void)
{
    (void)yn_ahci_init();
    return ahci_atapi_count;
}
int yn_ahci_disk_count(void)
{
    (void)yn_ahci_init();
    return ahci_disk_count;
}

int yn_ahci_init(void)
{
    if (ahci_init_done) return ahci_init_rc;
    ahci_init_done = 1;
    uint64_t bar = 0;
    if (ahci_find_controller(&bar) != 0) return ahci_init_rc;
    void *map = yn_map_phys(bar, 0x10000u, 1);
    if (!map) return ahci_init_rc;
    ahci_mmio = map;

    ahci_wr(HBA_GHC, ahci_rd(HBA_GHC) | GHC_AE);
    ahci_wr(HBA_GHC, ahci_rd(HBA_GHC) | GHC_HR);
    if (ahci_spin_until(HBA_GHC, GHC_HR, 0) != 0) return ahci_init_rc;
    ahci_wr(HBA_GHC, ahci_rd(HBA_GHC) | GHC_AE);
    ahci_wr(HBA_IS, 0xffffffffu);

    uint32_t implemented = ahci_rd(HBA_PI);
    uint32_t cap = ahci_rd(HBA_CAP);
    int staggered = (cap & (1u << 27)) != 0;
    ahci_disk_count = 0;
    ahci_atapi_count = 0;
    for (uint32_t port = 0; port < 32u; ++port) {
        if (!(implemented & (1u << port))) continue;
        uint32_t base = PORT_REGS(port);
        if ((ahci_rd(base + PxSSTS) & 0xfu) != 3u) continue;
        uint32_t sig = ahci_rd(base + PxSIG);
        /* SATA optical (ATAPI) port: start it with its own command memory. */
        if (sig == SIG_ATAPI && ahci_atapi_count < AHCI_MAX_PORTS) {
            int ai = ahci_atapi_count;
            struct ahci_port_mem *amem = &ahci_atapi_mem[ai];
            memset(amem, 0, sizeof(*amem));
            ahci_atapi_port[ai] = (int)port;
            ahci_wr(base + PxCMD, ahci_rd(base + PxCMD) & ~CMD_ST);
            ahci_wr(base + PxCLB, (uint32_t)phys_of(amem->cmd_list));
            ahci_wr(base + PxCLBU, (uint32_t)(phys_of(amem->cmd_list) >> 32));
            ahci_wr(base + PxFB, (uint32_t)phys_of(amem->fis));
            ahci_wr(base + PxFBU, (uint32_t)(phys_of(amem->fis) >> 32));
            ahci_wr(base + PxIE, 0);
            ahci_wr(base + PxSERR, 0xffffffffu);
            ahci_wr(base + PxIS, 0xffffffffu);
            uint32_t acmd = ahci_rd(base + PxCMD) | CMD_FRE | CMD_POD;
            if (staggered) acmd |= CMD_SUD;
            ahci_wr(base + PxCMD, acmd | CMD_ST);
            (void)ahci_spin_until(base + PxTFD, TFD_BSY, 0);
            ahci_atapi_count++;
            continue;
        }
        /* ATA hard disk: signature 0x00000101. */
        if (sig != SIG_SATA) continue;
        if (ahci_disk_count >= AHCI_MAX_PORTS) continue;
        struct ahci_port_mem *mem = &ahci_mem[ahci_disk_count];
        memset(mem, 0, sizeof(*mem));
        ahci_disks[ahci_disk_count].hba_port = (int)port;
        ahci_wr(base + PxCMD, ahci_rd(base + PxCMD) & ~CMD_ST);
        ahci_wr(base + PxCLB, (uint32_t)phys_of(mem->cmd_list));
        ahci_wr(base + PxCLBU, (uint32_t)(phys_of(mem->cmd_list) >> 32));
        ahci_wr(base + PxFB, (uint32_t)phys_of(mem->fis));
        ahci_wr(base + PxFBU, (uint32_t)(phys_of(mem->fis) >> 32));
        ahci_wr(base + PxIE, 0);
        ahci_wr(base + PxSERR, 0xffffffffu);
        ahci_wr(base + PxIS, 0xffffffffu);
        uint32_t cmd = ahci_rd(base + PxCMD) | CMD_FRE | CMD_POD;
        if (staggered) cmd |= CMD_SUD;
        ahci_wr(base + PxCMD, cmd | CMD_ST);
        if (ahci_spin_until(base + PxTFD, TFD_BSY, 0) != 0) continue;

        uint16_t identify[256];
        int slot = ahci_disk_count;
        if (ahci_identify_port(slot, identify) != 0) continue;
        if (!(identify[49] & (1u << 9))) continue; /* LBA required */
        uint64_t sectors = (uint64_t)identify[60] | ((uint64_t)identify[61] << 16);
        int lba48 = (identify[83] & (1u << 10)) != 0;
        if (lba48) {
            uint64_t ext = (uint64_t)identify[100] | ((uint64_t)identify[101] << 16) |
                           ((uint64_t)identify[102] << 32) | ((uint64_t)identify[103] << 48);
            if (ext) sectors = ext;
        }
        if (!sectors) continue;
        struct ahci_disk_info *info = &ahci_disks[slot];
        info->sectors = sectors;
        info->lba48 = lba48;
        for (unsigned i = 0; i < 20; ++i) {
            uint16_t w = identify[27 + i];
            char hi = (char)(w >> 8), lo = (char)w;
            info->model[i * 2] = (hi >= 32 && hi < 127) ? hi : ' ';
            info->model[i * 2 + 1] = (lo >= 32 && lo < 127) ? lo : ' ';
        }
        info->model[40] = 0;
        for (int i = 39; i >= 0 && info->model[i] == ' '; --i) info->model[i] = 0;
        ahci_disk_count++;
    }
    ahci_init_rc = ahci_disk_count ? 0 : -1;
    return ahci_init_rc;
}

int yn_ahci_slot_for(int channel, int drive)
{
    if (channel < 0 || channel > 1 || drive < 0 || drive > 1) return -1;
    if (yn_ahci_init() != 0) return -1;
    int slot = channel * 2 + drive;
    return slot < ahci_disk_count ? slot : -1;
}
int yn_ahci_identify_slot(int slot, uint64_t *sectors_out, int *lba48_out,
                          char model_out[41])
{
    if (slot < 0 || slot >= ahci_disk_count) return -1;
    if (sectors_out) *sectors_out = ahci_disks[slot].sectors;
    if (lba48_out) *lba48_out = ahci_disks[slot].lba48;
    if (model_out) memcpy(model_out, ahci_disks[slot].model, 41);
    return 0;
}
static int ahci_transfer(int slot, uint64_t lba, uint32_t count, void *buf, int is_write)
{
    if (slot < 0 || slot >= ahci_disk_count || !buf || !count) return -1;
    if (lba + count < lba || lba + count > ahci_disks[slot].sectors) return -1;
    uint8_t *p = buf;
    while (count) {
        uint32_t batch = count > AHCI_BATCH_SECTORS ? AHCI_BATCH_SECTORS : count;
        uint8_t cmd = is_write ? ATA_CMD_WRITE_DMA_EXT : ATA_CMD_READ_DMA_EXT;
        if (ahci_issue(slot, cmd, lba, batch, p, batch * 512u, is_write) != 0)
            return -1;
        p += batch * 512u;
        lba += batch;
        count -= batch;
    }
    if (is_write) {
        if (ahci_issue(slot, ATA_CMD_FLUSH_EXT, 0, 0, NULL, 0, 0) != 0)
            return -1;
    }
    return 0;
}
int yn_ahci_read(int slot, uint64_t lba, uint32_t count, void *buffer)
{
    return ahci_transfer(slot, lba, count, buffer, 0);
}
int yn_ahci_write(int slot, uint64_t lba, uint32_t count, const void *buffer)
{
    return ahci_transfer(slot, lba, count, (void *)buffer, 1);
}
static void ahci_diag_puts(char **p, char *end, const char *s)
{
    while (*s && *p < end - 1) { **p = *s++; (*p)++; }
}
static void ahci_diag_hex32(char **p, char *end, uint32_t v)
{
    static const char hexd[] = "0123456789abcdef";
    for (int shift = 28; shift >= 0; shift -= 4) {
        if (*p < end - 1) { **p = hexd[(v >> shift) & 15u]; (*p)++; }
    }
}
int yn_ahci_diag(char *out, size_t cap)
{
    if (!out || cap < 32u) return -1;
    char *p = out;
    char *end = out + cap;
    if (yn_ahci_init() != 0 && !ahci_mmio) {
        ahci_diag_puts(&p, end, "ahci: none\n");
        *p = 0;
        return (int)(p - out);
    }
    uint32_t implemented = ahci_rd(HBA_PI);
    for (uint32_t port = 0; port < 32u; ++port) {
        if (!(implemented & (1u << port))) continue;
        uint32_t base = PORT_REGS(port);
        ahci_diag_puts(&p, end, "ahci");
        /* port number in decimal (single/double digit) */
        if (port >= 10u && p < end - 1) *p++ = (char)('0' + port / 10u);
        if (p < end - 1) *p++ = (char)('0' + port % 10u);
        ahci_diag_puts(&p, end, " sig=");
        ahci_diag_hex32(&p, end, ahci_rd(base + PxSIG));
        ahci_diag_puts(&p, end, " ssts=");
        ahci_diag_hex32(&p, end, ahci_rd(base + PxSSTS));
        ahci_diag_puts(&p, end, "\n");
    }
    *p = 0;
    return (int)(p - out);
}
