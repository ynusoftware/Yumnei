/* ATAPI CD/DVD (PIO, packet READ(10)) and xHCI USB mass storage
   (Bulk-Only Transport over SCSI READ(10)) behind one byte-reader API.
   This file owns its IDE port IO directly so probing a CD drive never
   disturbs the ata64 primary-master HDD driver used for the rootfs. */
#include "media64.h"
#include "physmap64.h"
#include "ahci64.h"
#include <string.h>

static inline void m_outb(uint16_t p, uint8_t v) { __asm__ volatile("outb %0,%1" ::"a"(v), "Nd"(p)); }
static inline uint8_t m_inb(uint16_t p) { uint8_t v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline uint16_t m_inw(uint16_t p) { uint16_t v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline uint32_t m_inl(uint16_t p) { uint32_t v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline void m_outl(uint16_t p, uint32_t v) { __asm__ volatile("outl %0,%1" ::"a"(v), "Nd"(p)); }


/* ================= ATAPI ================= */
#define ATAPI_SECTOR 2048u
static struct {
    uint16_t io, ctrl;
    uint8_t drive;
    int present;
    int ready;
    uint32_t cached_lba;
    int cache_valid;
    uint8_t sector[ATAPI_SECTOR];
} cd_dev;

static void atapi_delay400(uint16_t ctrl)
{
    for (int i = 0; i < 4; ++i) (void)m_inb(ctrl);
}
static int atapi_wait_not_busy(uint16_t io)
{
    for (uint32_t i = 0; i < 1000000u; ++i) {
        uint8_t s = m_inb(io + 7u);
        if (!s || s == 0xffu) return -1;
        if (!(s & 0x80u)) return 0;
        __asm__ volatile("pause");
    }
    return -1;
}
static int atapi_wait_drq(uint16_t io)
{
    for (uint32_t i = 0; i < 1000000u; ++i) {
        uint8_t s = m_inb(io + 7u);
        if (!s || s == 0xffu || (s & 0x21u)) return -1; /* ERR|DF */
        if (!(s & 0x80u) && (s & 0x08u)) return 0;
        __asm__ volatile("pause");
    }
    return -1;
}
static int atapi_wait_done(uint16_t io)
{
    for (uint32_t i = 0; i < 1000000u; ++i) {
        uint8_t s = m_inb(io + 7u);
        if (!s || s == 0xffu) return -1;
        if ((s & 0x21u)) return -1;
        if (!(s & 0x80u) && !(s & 0x08u)) return 0;
        __asm__ volatile("pause");
    }
    return -1;
}
/* Send a PACKET command; data_len bytes are moved in (direction is always
   device->host for the commands used here, except len==0). */
static int atapi_packet(const uint8_t cdb[12], void *buffer, uint32_t data_len)
{
    uint16_t io = cd_dev.io;
    if (atapi_wait_not_busy(io) != 0) return -1;
    m_outb(io + 6u, (uint8_t)(0xa0u | (cd_dev.drive << 4)));
    atapi_delay400(cd_dev.ctrl);
    if (atapi_wait_not_busy(io) != 0) return -1;
    m_outb(io + 1u, 0);                          /* features */
    m_outb(io + 2u, (uint8_t)data_len);          /* sector count lo */
    m_outb(io + 3u, (uint8_t)(data_len >> 8));   /* sector count hi (LBA lo) */
    m_outb(io + 4u, 0);
    m_outb(io + 5u, 0);
    m_outb(io + 7u, 0xa0u); /* PACKET */
    if (atapi_wait_drq(io) != 0) return -1;
    /* The 12-byte CDB goes out as 6 words on the data port once DRQ sets. */
    uint16_t *words = (uint16_t *)buffer;
    for (int i = 0; i < 6; ++i) {
        uint16_t w = (uint16_t)cdb[i * 2] | ((uint16_t)cdb[i * 2 + 1] << 8);
        __asm__ volatile("outw %0,%1" ::"a"(w), "Nd"(io));
    }
    if (!data_len) {
        if (atapi_wait_done(io) != 0) return -1;
        return 0;
    }
    uint32_t remaining = data_len;
    while (remaining) {
        if (atapi_wait_drq(io) != 0) return -1;
        uint32_t chunk = remaining > ATAPI_SECTOR ? ATAPI_SECTOR : remaining;
        for (uint32_t i = 0; i < chunk / 2u; ++i) *words++ = m_inw(io);
        if (chunk & 1u) { uint8_t last = (uint8_t)m_inw(io); *(uint8_t *)words = last; words = (uint16_t *)((uint8_t *)words + 1); }
        remaining -= chunk;
    }
    return atapi_wait_done(io);
}
static int atapi_tur(void)
{
    static const uint8_t cdb[12] = {0};
    cd_dev.cache_valid = 0;
    return atapi_packet(cdb, NULL, 0);
}
static int atapi_request_sense(void)
{
    uint8_t buffer[18];
    static const uint8_t cdb[12] = {0x03,0,0,0,18,0};
    return atapi_packet(cdb, buffer, sizeof(buffer));
}
static int atapi_read_sector(uint32_t lba)
{
    if (cd_dev.cache_valid && cd_dev.cached_lba == lba) return 0;
    uint8_t cdb[12] = {0x28,0,0,0,0,0,0,0,1,0,0,0};
    cdb[2] = (uint8_t)(lba >> 24); cdb[3] = (uint8_t)(lba >> 16);
    cdb[4] = (uint8_t)(lba >> 8);  cdb[5] = (uint8_t)lba;
    if (atapi_packet(cdb, cd_dev.sector, ATAPI_SECTOR) != 0) return -1;
    cd_dev.cached_lba = lba; cd_dev.cache_valid = 1;
    return 0;
}
/* Select a drive and pulse software reset on its channel, after which the
   device posts its signature (ATAPI 0x14/0xEB) in the LBA mid/high
   registers. Without SRST, VirtualBox's IDE slave presents stale values
   (observed: the master's 0x11/0x00), so detection must reset first. */
static unsigned atapi_slot_signature(uint16_t io, uint16_t ctrl, uint8_t drive,
                                     unsigned *status_out)
{
    m_outb(io + 6u, (uint8_t)(0xa0u | (drive << 4)));
    atapi_delay400(ctrl);
    (void)atapi_wait_not_busy(io);
    m_outb(ctrl, 0x04u); /* SRST assert */
    for (unsigned i = 0; i < 20000u; ++i) __asm__ volatile("pause");
    m_outb(ctrl, 0x00u); /* SRST deassert */
    atapi_delay400(ctrl);
    (void)atapi_wait_not_busy(io);
    atapi_delay400(ctrl);
    if (status_out) *status_out = m_inb(io + 7u);
    return ((unsigned)m_inb(io + 4u) << 8) | m_inb(io + 5u);
}
static int atapi_probe(void)
{
    static const uint8_t order[4][2] = {{1,0},{1,1},{0,1},{0,0}};
    cd_dev.present = 0; cd_dev.ready = 0; cd_dev.cache_valid = 0;
    for (unsigned k = 0; k < 4; ++k) {
        uint16_t io = order[k][0] ? 0x170u : 0x1f0u;
        uint16_t ctrl = order[k][0] ? 0x376u : 0x3f6u;
        uint8_t drive = order[k][1];
        unsigned status = 0;
        unsigned sig = atapi_slot_signature(io, ctrl, drive, &status);
        if (sig != 0x14ebu) continue; /* not ATAPI */
        if (!status || status == 0xffu) continue;
        /* The ATAPI signature alone is sufficient to bind the device; the
           IDENTIFY PACKET PIO read is optional (we never use its data) and
           treating it as fatal made a working slave CD on the shared primary
           channel report "no drive" when that one read timed out. */
        cd_dev.io = io; cd_dev.ctrl = ctrl; cd_dev.drive = drive;
        cd_dev.present = 1;
        cd_dev.ready = 1;
        /* Best-effort media readiness; a failure here must not block open:
           the first real READ surfaces "no disc" if the tray is empty. */
        if (atapi_tur() != 0) (void)atapi_request_sense();
        return 0;
    }
    return cd_dev.present ? -2 : -2;
}
static int cd_read_bytes(uint32_t offset, void *buffer, size_t length)
{
    uint8_t *out = buffer;
    while (length) {
        uint32_t sector = offset / ATAPI_SECTOR;
        uint32_t within = offset % ATAPI_SECTOR;
        if (atapi_read_sector(sector) != 0) return -1;
        uint32_t chunk = ATAPI_SECTOR - within;
        if (chunk > length) chunk = (uint32_t)length;
        memcpy(out, cd_dev.sector + within, chunk);
        out += chunk; offset += chunk; length -= chunk;
    }
    return 0;
}

/* ================= xHCI USB mass storage =================
   Minimal polled xHCI driver (no interrupts): find the first xHCI host
   controller by PCI class, enumerate the first mass-storage device, then
   speak Bulk-Only Transport (SCSI READ(10)/TEST UNIT READY/READ CAPACITY)
   to it. One slot, one device, control + bulk in/out endpoints. */
struct xhci_trb { uint32_t dw[4]; };

#define XHCI_RING 64
#define XHCI_EVENT_RING 256
static volatile uint8_t *xhci_mmio;
static uint32_t xhci_caplen, xhci_db_off, xhci_run_off, xhci_op_off;
static uint32_t xhci_ctx_size;
static int xhci_max_ports;
static int xhci_inited;
static int xhci_slot = 1;
static int xhci_port_speed;
static uint8_t xhci_ep0_maxpkt;
static uint8_t xhci_bulk_in_ep, xhci_bulk_out_ep;
static uint16_t xhci_bulk_in_mps, xhci_bulk_out_mps;
static uint32_t xhci_block_size, xhci_total_blocks;
static int usb_ready;

static uint64_t xhci_dcbaa[64] __attribute__((aligned(64)));
static uint8_t xhci_slot_ctx_mem[2048] __attribute__((aligned(64)));
static uint8_t xhci_input_ctx[4096] __attribute__((aligned(64)));
static struct xhci_trb xhci_cmd_ring[XHCI_RING] __attribute__((aligned(64)));
static struct xhci_trb xhci_event_ring[XHCI_EVENT_RING] __attribute__((aligned(64)));
static struct xhci_trb xhci_ep0_ring[XHCI_RING] __attribute__((aligned(64)));
static struct xhci_trb xhci_bulkin_ring[XHCI_RING] __attribute__((aligned(64)));
static struct xhci_trb xhci_bulkout_ring[XHCI_RING] __attribute__((aligned(64)));
static uint64_t xhci_erst[2] __attribute__((aligned(64))); /* segment base + size */
static uint8_t xhci_desc_buf[1024] __attribute__((aligned(64)));
static uint8_t xhci_cbw[31] __attribute__((aligned(64)));
static uint8_t xhci_csw[13] __attribute__((aligned(64)));
static uint32_t xhci_bot_tag = 1;

struct xhci_ring_state {
    struct xhci_trb *base;
    int prod;
    int cycle;
};
static struct xhci_ring_state cmd_ring_st, ep0_st, bulkin_st, bulkout_st;
static int xhci_ev_prod, xhci_ev_cycle = 1;

static uint32_t xhci_rd(uint32_t off) { return *(volatile uint32_t *)(xhci_mmio + off); }
static void xhci_wr(uint32_t off, uint32_t v) { *(volatile uint32_t *)(xhci_mmio + off) = v; }
static uint64_t phys_of(const void *p) { return (uint64_t)(uintptr_t)p; } /* identity-mapped kernel */
static void xhci_barrier(void) { __asm__ volatile("" ::: "memory"); }

struct xhci_trb xhci_make_trb(uint64_t ptr, uint32_t dw2, uint32_t type,
                              uint32_t slot, uint32_t epid, int cycle, uint32_t extra)
{
    struct xhci_trb t;
    t.dw[0] = (uint32_t)ptr;
    t.dw[1] = (uint32_t)(ptr >> 32);
    t.dw[2] = dw2;
    t.dw[3] = (uint32_t)cycle | (type << 10) | (slot << 24) | (epid << 16) | extra;
    return t;
}
static void xhci_ring_init(struct xhci_ring_state *r, struct xhci_trb *base)
{
    r->base = base; r->prod = 0; r->cycle = 1;
    struct xhci_trb link = xhci_make_trb(phys_of(base), 0, 6, 0, 0, 1, (1u << 1)); /* TC */
    base[XHCI_RING - 1] = link;
}
/* Enqueue one TRB; caller rings the doorbell after a batch. */
static void xhci_enqueue(struct xhci_ring_state *r, uint64_t ptr, uint32_t dw2,
                         uint32_t type, uint32_t slot, uint32_t epid, uint32_t extra)
{
    if (r->prod >= XHCI_RING - 1) { /* next slot is the Link TRB: wrap */
        struct xhci_trb link = xhci_make_trb(phys_of(r->base), 0, 6, 0, 0, r->cycle, (1u << 1));
        r->base[XHCI_RING - 1] = link;
        r->prod = 0;
        r->cycle ^= 1;
    }
    r->base[r->prod] = xhci_make_trb(ptr, dw2, type, slot, epid, r->cycle, extra);
    r->prod++;
    xhci_barrier();
}
static void xhci_doorbell(int slot, int epid)
{
    xhci_barrier();
    xhci_wr(xhci_db_off + (uint32_t)slot * 4u, (uint32_t)epid);
}
/* Poll one event TRB. Returns 1 and fills *ev, or 0 on timeout. */
static int xhci_poll_event(struct xhci_trb *ev)
{
    for (uint64_t spin = 0; spin < 100000000ull; ++spin) {
        struct xhci_trb *e = &xhci_event_ring[xhci_ev_prod];
        if ((e->dw[3] & 1u) == (uint32_t)xhci_ev_cycle) {
            *ev = *e;
            xhci_ev_prod++;
            if (xhci_ev_prod >= XHCI_EVENT_RING) { xhci_ev_prod = 0; xhci_ev_cycle ^= 1; }
            uint32_t intr = xhci_run_off + 0x20u;
            uint64_t erdp = phys_of(&xhci_event_ring[xhci_ev_prod]) | 8u; /* EHB */
            xhci_wr(intr + 0x18u, (uint32_t)erdp);
            xhci_wr(intr + 0x1cu, (uint32_t)(erdp >> 32));
            return 1;
        }
        __asm__ volatile("pause");
    }
    return 0;
}
static uint32_t trb_type_of(const struct xhci_trb *t) { return (t->dw[3] >> 10) & 0x3fu; }
static uint32_t trb_code_of(const struct xhci_trb *t) { return (t->dw[2] >> 24) & 0xffu; }
/* Events for different endpoints can interleave, so completions are
   counted per endpoint ID and consumed by whoever waits for them. */
static int xhci_pend_count[32];
static int xhci_pend_code[32];
static int xhci_cmd_code = -1;
static int xhci_pump_event(void) /* 1 = got an event, 0 = timeout */
{
    struct xhci_trb ev;
    if (!xhci_poll_event(&ev)) return 0;
    uint32_t type = trb_type_of(&ev);
    if (type == 33u) xhci_cmd_code = (int)trb_code_of(&ev);
    else if (type == 32u && (int)((ev.dw[3] >> 24) & 0xffu) == xhci_slot) {
        int epid = (int)((ev.dw[3] >> 16) & 0x1fu);
        if (epid < 32) { xhci_pend_count[epid]++; xhci_pend_code[epid] = (int)trb_code_of(&ev); }
    }
    return 1;
}
/* Wait for a command completion event. Returns completion code or -1. */
static int xhci_wait_cmd(void)
{
    xhci_cmd_code = -1;
    for (int tries = 0; tries < 100000; ++tries) {
        if (xhci_cmd_code >= 0) return xhci_cmd_code;
        if (!xhci_pump_event()) return -1;
    }
    return -1;
}
/* Wait for `count` transfer completions for an endpoint. 0 = ok. */
static int xhci_wait_transfer(int count, int epid)
{
    for (int tries = 0; tries < 100000; ++tries) {
        while (count > 0 && xhci_pend_count[epid] > 0) {
            int code = xhci_pend_code[epid];
            xhci_pend_count[epid]--;
            count--;
            if (code != 1 && code != 4) return -1; /* success / short packet */
        }
        if (!count) return 0;
        if (!xhci_pump_event()) return -1;
    }
    return -1;
}
static int xhci_spin_until(uint32_t off, uint32_t mask, uint32_t value)
{
    for (uint64_t spin = 0; spin < 100000000ull; ++spin) {
        if ((xhci_rd(off) & mask) == value) return 0;
        __asm__ volatile("pause");
    }
    return -1;
}

static uint32_t pci_read32(uint32_t addr)
{
    m_outl(0xcf8u, addr);
    return m_inl(0xcfcu);
}
static void pci_write32(uint32_t addr, uint32_t v)
{
    m_outl(0xcf8u, addr);
    m_outl(0xcfcu, v);
}
static int xhci_find_controller(void)
{
    for (uint32_t bus = 0; bus < 256u; ++bus)
        for (uint32_t slot = 0; slot < 32u; ++slot)
            for (uint32_t func = 0; func < 8u; ++func) {
                uint32_t addr = 0x80000000u | (bus << 16) | (slot << 11) | (func << 8);
                uint32_t id = pci_read32(addr);
                if ((id & 0xffffu) == 0xffffu) { if (!func) break; else continue; }
                uint32_t cls = pci_read32(addr + 8u);
                uint8_t base = (uint8_t)(cls >> 24), sub = (uint8_t)(cls >> 16),
                        prog = (uint8_t)(cls >> 8);
                if (base != 0x0cu || sub != 0x03u || prog != 0x30u) continue;
                uint32_t bar = pci_read32(addr + 0x10u);
                uint64_t phys;
                if (bar & 6u) { /* 64-bit BAR */
                    phys = (bar & ~0xfu) | ((uint64_t)pci_read32(addr + 0x14u) << 32);
                } else phys = bar & ~0xfu;
                if (!phys) continue;
                uint32_t cmd = pci_read32(addr + 4u);
                pci_write32(addr + 4u, cmd | 6u); /* memory + bus master */
                void *map = yn_map_phys(phys, 0x10000u, 1);
                if (!map) return -1;
                xhci_mmio = map;
                return 0;
            }
    return -2;
}

static int xhci_reset_controller(void)
{
    xhci_caplen = xhci_rd(0) & 0xffu;
    uint32_t hcs1 = xhci_rd(4);
    int max_slots = (int)(hcs1 & 0xffu);
    xhci_max_ports = (int)((hcs1 >> 24) & 0xffu);
    uint32_t hcc1 = xhci_rd(0x10);
    xhci_ctx_size = (hcc1 & (1u << 2)) ? 64u : 32u;
    xhci_db_off = xhci_rd(0x14) & ~3u;
    xhci_run_off = xhci_rd(0x18) & ~31u;
    xhci_op_off = xhci_caplen;
    if (max_slots > 64) max_slots = 64;

    /* Halt, then reset. */
    xhci_wr(xhci_op_off + 0x00u, xhci_rd(xhci_op_off + 0x00u) & ~1u);
    if (xhci_spin_until(xhci_op_off + 0x04u, 1u, 1u) != 0) return -1;
    xhci_wr(xhci_op_off + 0x00u, xhci_rd(xhci_op_off + 0x00u) | 2u);
    if (xhci_spin_until(xhci_op_off + 0x00u, 2u, 0) != 0) return -1;
    if (xhci_spin_until(xhci_op_off + 0x04u, 1u << 11, 0) != 0) return -1; /* !CNR */

    memset(xhci_dcbaa, 0, sizeof(xhci_dcbaa));
    memset(xhci_slot_ctx_mem, 0, sizeof(xhci_slot_ctx_mem));
    memset(xhci_input_ctx, 0, sizeof(xhci_input_ctx));
    memset(xhci_cmd_ring, 0, sizeof(xhci_cmd_ring));
    memset(xhci_event_ring, 0, sizeof(xhci_event_ring));
    memset(xhci_ep0_ring, 0, sizeof(xhci_ep0_ring));
    memset(xhci_bulkin_ring, 0, sizeof(xhci_bulkin_ring));
    memset(xhci_bulkout_ring, 0, sizeof(xhci_bulkout_ring));
    xhci_dcbaa[xhci_slot] = phys_of(xhci_slot_ctx_mem);
    xhci_ring_init(&cmd_ring_st, xhci_cmd_ring);
    xhci_ring_init(&ep0_st, xhci_ep0_ring);
    xhci_ring_init(&bulkin_st, xhci_bulkin_ring);
    xhci_ring_init(&bulkout_st, xhci_bulkout_ring);
    xhci_ev_prod = 0; xhci_ev_cycle = 1;

    xhci_wr(xhci_op_off + 0x08u, 1u << 12); /* 4K pages */
    xhci_wr(xhci_op_off + 0x38u, (uint32_t)(max_slots < 8 ? max_slots : 8)); /* CONFIG */
    xhci_wr(xhci_op_off + 0x30u, (uint32_t)phys_of(xhci_dcbaa));
    xhci_wr(xhci_op_off + 0x34u, (uint32_t)(phys_of(xhci_dcbaa) >> 32));
    xhci_wr(xhci_op_off + 0x18u, (uint32_t)phys_of(xhci_cmd_ring) | 1u); /* CRCR, RCS */
    xhci_wr(xhci_op_off + 0x1cu, (uint32_t)(phys_of(xhci_cmd_ring) >> 32));

    /* Event ring via interrupter 0 (polled: IMAN.IE stays clear). */
    xhci_erst[0] = phys_of(xhci_event_ring);
    xhci_erst[1] = XHCI_EVENT_RING;
    uint32_t intr = xhci_run_off + 0x20u;
    xhci_wr(intr + 0x00u, 0); /* IMAN: IP bit0 + IE bit1 clear */
    xhci_wr(intr + 0x08u, 1); /* ERSTSZ */
    xhci_wr(intr + 0x10u, (uint32_t)phys_of(xhci_erst));
    xhci_wr(intr + 0x14u, (uint32_t)(phys_of(xhci_erst) >> 32));
    uint64_t erdp = phys_of(xhci_event_ring) | 8u;
    xhci_wr(intr + 0x18u, (uint32_t)erdp);
    xhci_wr(intr + 0x1cu, (uint32_t)(erdp >> 32));

    xhci_wr(xhci_op_off + 0x00u, xhci_rd(xhci_op_off + 0x00u) | 1u); /* RUN */
    if (xhci_spin_until(xhci_op_off + 0x04u, 1u, 0) != 0) return -1;
    xhci_inited = 1;
    return 0;
}

/* Set up one endpoint context inside an input/device context at byte off. */
static void xhci_fill_ep_ctx(uint8_t *ctx, uint32_t type, uint32_t maxpkt,
                             struct xhci_trb *ring)
{
    uint32_t *dw = (uint32_t *)ctx;
    dw[0] = (type << 3);                    /* EP type, state 0, mult/streams 0 */
    dw[1] = (maxpkt << 16) | 8u;            /* max packet size | avg TRB length */
    uint64_t deq = phys_of(ring) | 1u;      /* dequeue cycle state = 1 */
    dw[2] = (uint32_t)deq;
    dw[3] = (uint32_t)(deq >> 32);
    dw[4] = 0;
    dw[5] = 0;
    dw[6] = 0;
    dw[7] = 0;
}
static int xhci_enable_slot_and_address(int port)
{
    /* Enable Slot */
    xhci_enqueue(&cmd_ring_st, 0, 0, 9, 0, 0, 0);
    xhci_doorbell(0, 0);
    int code = xhci_wait_cmd();
    if (code != 1) return -1;

    uint8_t *in = xhci_input_ctx;
    memset(in, 0, 4096);
    uint32_t *ctrl = (uint32_t *)in;
    ctrl[0] = 1u | (1u << 1) | (1u << 2); /* A0 slot, A1 ep0-out, A2 ep0-in */
    uint8_t *slot = in + xhci_ctx_size;
    uint32_t *sdw = (uint32_t *)slot;
    sdw[0] = ((uint32_t)port << 8) | (2u << 16); /* route 0, port, ctx entries 2 */
    sdw[1] = ((uint32_t)xhci_port_speed << 20);  /* speed, interrupter target 0 */

    xhci_fill_ep_ctx(in + xhci_ctx_size + 1u * xhci_ctx_size, 4, xhci_ep0_maxpkt, xhci_ep0_ring);
    xhci_fill_ep_ctx(in + xhci_ctx_size + 2u * xhci_ctx_size, 4, xhci_ep0_maxpkt, xhci_ep0_ring);

    xhci_enqueue(&cmd_ring_st, phys_of(in), 0, 11, (uint32_t)xhci_slot, 0, 0);
    xhci_doorbell(0, 0);
    code = xhci_wait_cmd();
    return code == 1 ? 0 : -1;
}

/* One control transfer on ep0. dir_in: data phase device->host. */
static int xhci_control(uint8_t reqtype, uint8_t req, uint16_t value,
                        uint16_t index, uint16_t length, void *data, int dir_in)
{
    uint64_t setup = ((uint64_t)reqtype) | ((uint64_t)req << 8) |
                     ((uint64_t)value << 16) | ((uint64_t)index << 32) |
                     ((uint64_t)length << 48);
    uint32_t epid0out = 1, epid0in = 2;
    /* Setup TRB carries the 8-byte setup packet inline (IDT, bit6).
       Transfer Type in bits16-17: 2 = data OUT, 3 = data IN, 0 = no data. */
    uint32_t setup_extra = (1u << 6) | (length ? ((dir_in ? 3u : 2u) << 16) : 0);
    xhci_enqueue(&ep0_st, setup, length, 2, (uint32_t)xhci_slot, epid0out, setup_extra);
    if (length) {
        uint32_t dextra = dir_in ? (1u << 16) : 0; /* TRB_DIR_IN on Data TRB */
        xhci_enqueue(&ep0_st, phys_of(data), length, 3, (uint32_t)xhci_slot,
                     dir_in ? epid0in : epid0out, dextra);
    }
    /* Status TRB is OUT after an IN data phase, IN otherwise; it alone
       carries IOC so exactly one transfer event completes the request. */
    uint32_t status_epid = (length && dir_in) ? epid0out : epid0in;
    uint32_t sextra = (length && dir_in) ? 0 : (1u << 16);
    xhci_enqueue(&ep0_st, 0, 0, 4, (uint32_t)xhci_slot, status_epid, sextra | (1u << 5));
    /* Doorbell target value is ep_index+1; the control endpoint is index 0. */
    xhci_doorbell(xhci_slot, 1);
    return xhci_wait_transfer(1, (int)status_epid);
}

static int xhci_find_device(void)
{
    for (int port = 1; port <= xhci_max_ports; ++port) {
        uint32_t psc_off = xhci_op_off + 0x400u + (uint32_t)(port - 1) * 16u;
        uint32_t sc = xhci_rd(psc_off);
        if (!(sc & 1u)) continue; /* CCS */
        uint32_t val = sc | (1u << 9); /* PP */
        val &= ~(0x1fu << 16);         /* clear RW1C change bits */
        val &= ~(0xfu << 5);           /* PLS = U0 */
        xhci_wr(psc_off, val);
        for (volatile int i = 0; i < 200000; ++i) {}
        sc = xhci_rd(psc_off);
        /* Port reset */
        xhci_wr(psc_off, (sc | (1u << 4) | (1u << 9)) & ~(0x1fu << 16));
        int ok = 0;
        for (uint64_t spin = 0; spin < 100000000ull; ++spin) {
            sc = xhci_rd(psc_off);
            if (!(sc & (1u << 4)) && (sc & 2u)) { ok = 1; break; }
            __asm__ volatile("pause");
        }
        if (!ok) continue;
        xhci_port_speed = (int)((sc >> 10) & 0xfu);
        static const uint16_t maxpkt[6] = {64, 64, 8, 512, 512, 512};
        xhci_ep0_maxpkt = xhci_port_speed < 6 ? maxpkt[xhci_port_speed] : 64;
        if (xhci_enable_slot_and_address(port) != 0) return -1;
        return port;
    }
    return -2;
}

static int xhci_enumerate_mass_storage(void)
{
    int port = xhci_find_device();
    if (port < 0) return port;
    /* SET_ADDRESS already done; fetch device descriptor. */
    if (xhci_control(0x80, 6, 0x0100, 0, 18, xhci_desc_buf, 1) != 0) return -1;
    if (xhci_desc_buf[7]) xhci_ep0_maxpkt = xhci_desc_buf[7];
    /* Config header, then full config. */
    if (xhci_control(0x80, 6, 0x0200, 0, 9, xhci_desc_buf, 1) != 0) return -1;
    uint32_t total = xhci_desc_buf[2] | ((uint32_t)xhci_desc_buf[3] << 8);
    if (!total || total > sizeof(xhci_desc_buf)) return -1;
    if (xhci_control(0x80, 6, 0x0200, 0, (uint16_t)total, xhci_desc_buf, 1) != 0) return -1;
    uint8_t config_value = xhci_desc_buf[5];
    int found = 0;
    for (uint32_t at = 0; at + 2u < total;) {
        uint8_t len = xhci_desc_buf[at], type = xhci_desc_buf[at + 1u];
        if (!len) break;
        if (type == 4u && at + 9u <= total) {
            uint8_t cls = xhci_desc_buf[at + 5u], sub = xhci_desc_buf[at + 6u],
                    proto = xhci_desc_buf[at + 7u];
            if (cls == 8u && (sub == 5u || sub == 6u) && proto == 0x50u) found = 1;
            if (cls == 8u && proto == 0x62u) return -2; /* UAS unsupported */
        }
        if (found && type == 5u && at + 6u <= total) {
            uint8_t addr = xhci_desc_buf[at + 2u];
            uint16_t mps = (uint16_t)(xhci_desc_buf[at + 4u] | (xhci_desc_buf[at + 5u] << 8));
            if (addr & 0x80u) { xhci_bulk_in_ep = addr; xhci_bulk_in_mps = mps; }
            else { xhci_bulk_out_ep = addr; xhci_bulk_out_mps = mps; }
        }
        at += len;
    }
    if (!found || !xhci_bulk_in_ep || !xhci_bulk_out_ep ||
        !xhci_bulk_in_mps || !xhci_bulk_out_mps) return -2;
    /* Configure Endpoint first (adds the bulk endpoints), then
       SET_CONFIGURATION moves the device to the Configured state. */
    uint8_t *in = xhci_input_ctx;
    memset(in, 0, 4096);
    uint32_t in_ep = (uint32_t)xhci_bulk_in_ep << 1 | 1u;
    uint32_t out_ep = (uint32_t)xhci_bulk_out_ep << 1;
    ((uint32_t *)in)[0] = (1u << in_ep) | (1u << out_ep);
    xhci_fill_ep_ctx(in + xhci_ctx_size + out_ep * xhci_ctx_size, 2,
                     xhci_bulk_out_mps, xhci_bulkout_ring);
    xhci_fill_ep_ctx(in + xhci_ctx_size + in_ep * xhci_ctx_size, 6,
                     xhci_bulk_in_mps, xhci_bulkin_ring);
    xhci_enqueue(&cmd_ring_st, phys_of(in), 0, 12, (uint32_t)xhci_slot, 0, 0);
    xhci_doorbell(0, 0);
    if (xhci_wait_cmd() != 1) return -1;
    if (xhci_control(0x00, 9, config_value, 0, 0, NULL, 0) != 0) return -1;
    return 0;
}

/* Bulk-Only Transport exchange. Returns 0 on CSW status 0. */
static int xhci_bot(const uint8_t *cdb, uint32_t cdb_len, void *data,
                    uint32_t data_len, int dir_in)
{
    memset(xhci_cbw, 0, sizeof(xhci_cbw));
    uint32_t *sig = (uint32_t *)xhci_cbw;
    *sig = 0x43425355u; /* USBC */
    uint32_t *tag = (uint32_t *)(xhci_cbw + 4);
    *tag = xhci_bot_tag++;
    uint32_t *xlen = (uint32_t *)(xhci_cbw + 8);
    *xlen = data_len;
    xhci_cbw[12] = dir_in ? 0x80u : 0u;
    xhci_cbw[13] = 0;
    xhci_cbw[14] = (uint8_t)cdb_len;
    memcpy(xhci_cbw + 15, cdb, cdb_len > 16u ? 16u : cdb_len);
    memset(xhci_csw, 0, sizeof(xhci_csw));

    uint32_t out_epid = ((uint32_t)xhci_bulk_out_ep << 1);
    uint32_t in_epid = ((uint32_t)xhci_bulk_in_ep << 1) | 1u;
    xhci_enqueue(&bulkout_st, phys_of(xhci_cbw), 31, 1, (uint32_t)xhci_slot, out_epid, (1u << 5));
    int expect_out = 1;
    if (data_len && !dir_in) {
        xhci_enqueue(&bulkout_st, phys_of(data), data_len, 1, (uint32_t)xhci_slot, out_epid, (1u << 5));
        expect_out++;
    }
    xhci_doorbell(xhci_slot, (int)out_epid);
    if (data_len && dir_in) {
        xhci_enqueue(&bulkin_st, phys_of(data), data_len, 1, (uint32_t)xhci_slot, in_epid,
                     (1u << 5)); /* IOC; direction is implicit (IN endpoint) */
        xhci_doorbell(xhci_slot, (int)in_epid);
    }
    xhci_enqueue(&bulkin_st, phys_of(xhci_csw), 13, 1, (uint32_t)xhci_slot, in_epid, (1u << 5));
    xhci_doorbell(xhci_slot, (int)in_epid);

    if (xhci_wait_transfer(expect_out, (int)out_epid) != 0) return -1;
    if (xhci_wait_transfer(data_len && dir_in ? 2 : 1, (int)in_epid) != 0) return -1;
    uint32_t *csig = (uint32_t *)xhci_csw;
    uint32_t *ctag = (uint32_t *)(xhci_csw + 4);
    if (*csig != 0x53425355u || *ctag != *tag) return -1; /* USBS */
    return xhci_csw[12] == 0 ? 0 : -1;
}

static int usb_open(void)
{
    if (usb_ready) return 0;
    if (!xhci_inited) {
        int rc = xhci_find_controller();
        if (rc != 0) return rc;
        rc = xhci_reset_controller();
        if (rc != 0) return rc;
    }
    int rc = xhci_enumerate_mass_storage();
    if (rc != 0) return rc;
    static const uint8_t tur[6] = {0,0,0,0,0,0};
    if (xhci_bot(tur, 6, NULL, 0, 1) != 0) {
        static const uint8_t sense[6] = {0x03,0,0,0,18,0};
        uint8_t buf[18];
        (void)xhci_bot(sense, 6, buf, sizeof(buf), 1);
        if (xhci_bot(tur, 6, NULL, 0, 1) != 0) return -2;
    }
    uint8_t cap[8];
    static const uint8_t readcap[10] = {0x25,0,0,0,0,0,0,0,0,0};
    if (xhci_bot(readcap, 10, cap, 8, 1) != 0) { xhci_block_size = 512; xhci_total_blocks = 0xffffffffu; }
    else {
        xhci_total_blocks = ((uint32_t)cap[0] << 24) | ((uint32_t)cap[1] << 16) |
                            ((uint32_t)cap[2] << 8) | cap[3];
        xhci_block_size = ((uint32_t)cap[4] << 24) | ((uint32_t)cap[5] << 16) |
                          ((uint32_t)cap[6] << 8) | cap[7];
        if (!xhci_block_size || xhci_block_size > 4096u) xhci_block_size = 512;
    }
    usb_ready = 1;
    return 0;
}

static uint8_t usb_sector_buf[4096] __attribute__((aligned(64)));
static int usb_read_sector(uint32_t lba)
{
    if (xhci_total_blocks != 0xffffffffu && lba > xhci_total_blocks) return -1;
    uint8_t cdb[10] = {0x28,0,0,0,0,0,0,0,0,0};
    cdb[2] = (uint8_t)(lba >> 24); cdb[3] = (uint8_t)(lba >> 16);
    cdb[4] = (uint8_t)(lba >> 8);  cdb[5] = (uint8_t)lba;
    cdb[7] = 0; cdb[8] = 1;
    return xhci_bot(cdb, 10, usb_sector_buf, xhci_block_size, 1);
}
static int usb_read_bytes(uint32_t offset, void *buffer, size_t length)
{
    if (!usb_ready) return -1;
    uint8_t *out = buffer;
    while (length) {
        uint32_t lba = offset / xhci_block_size;
        uint32_t within = offset % xhci_block_size;
        if (usb_read_sector(lba) != 0) return -1;
        uint32_t chunk = xhci_block_size - within;
        if (chunk > length) chunk = (uint32_t)length;
        memcpy(out, usb_sector_buf + within, chunk);
        out += chunk; offset += chunk; length -= chunk;
    }
    return 0;
}

/* ---- AHCI/SATA optical byte reader (one cached 2048-byte sector) ---- */
#define CD_AHCI_CTX 0x100u
static uint8_t ahci_cd_sector[2048];
static uint32_t ahci_cd_cached = 0xffffffffu;
static int ahci_cd_index = -1;
static int ahci_cd_read_bytes(int index, uint32_t offset, void *buffer, size_t length)
{
    uint8_t *out = buffer;
    while (length) {
        uint32_t lba = offset / 2048u;
        uint32_t within = offset % 2048u;
        if (index != ahci_cd_index || lba != ahci_cd_cached) {
            if (yn_ahci_atapi_read_sectors(index, lba, 1, ahci_cd_sector) != 0)
                return -1;
            ahci_cd_index = index;
            ahci_cd_cached = lba;
        }
        uint32_t chunk = 2048u - within;
        if (chunk > length) chunk = (uint32_t)length;
        memcpy(out, ahci_cd_sector + within, chunk);
        out += chunk;
        offset += chunk;
        length -= chunk;
    }
    return 0;
}

/* ================= dispatch ================= */
int yn_media_read(void *context, uint32_t offset, void *buffer, size_t length)
{
    uintptr_t ctx = (uintptr_t)context;
    if (ctx == (uintptr_t)YN_MEDIA_CD) return cd_read_bytes(offset, buffer, length);
    if (ctx == (uintptr_t)YN_MEDIA_USB) return usb_read_bytes(offset, buffer, length);
    if (ctx >= CD_AHCI_CTX)
        return ahci_cd_read_bytes((int)(ctx - CD_AHCI_CTX), offset, buffer, length);
    return -1;
}
/* ---- cdchk diagnostics: raw IDE signatures + AHCI port dump ---- */
static void cdchk_puts(char **p, char *end, const char *s)
{
    while (*s && *p < end - 1) { **p = *s++; (*p)++; }
}
static void cdchk_hex8(char **p, char *end, unsigned v)
{
    static const char hexd[] = "0123456789abcdef";
    if (*p < end - 1) *(*p)++ = hexd[(v >> 4) & 15u];
    if (*p < end - 1) *(*p)++ = hexd[v & 15u];
}
int yn_cdchk(char *out, size_t cap)
{
    if (!out || cap < 64u) return -1;
    char *p = out;
    char *end = out + cap;
    static const char *const names[4] = {"ide1m", "ide1s", "ide2m", "ide2s"};
    static const uint16_t ios[2] = {0x1f0u, 0x170u};
    static const uint16_t ctrls[2] = {0x3f6u, 0x376u};
    for (unsigned ch = 0; ch < 2u; ch++) {
        for (unsigned dr = 0; dr < 2u; dr++) {
            uint16_t io = ios[ch];
            unsigned status = 0;
            unsigned sig = atapi_slot_signature(io, ctrls[ch], (uint8_t)dr, &status);
            unsigned mid = sig >> 8, high = sig & 0xffu;
            cdchk_puts(&p, end, names[ch * 2u + dr]);
            cdchk_puts(&p, end, " sig=");
            cdchk_hex8(&p, end, mid);
            cdchk_hex8(&p, end, high);
            cdchk_puts(&p, end, " st=");
            cdchk_hex8(&p, end, status);
            cdchk_puts(&p, end, "\n");
        }
    }
    cdchk_puts(&p, end, "atapi=");
    {
        int ok = atapi_probe() == 0;
        if (ok) cdchk_puts(&p, end, "yes");
        else cdchk_puts(&p, end, "no");
    }
    cdchk_puts(&p, end, " ahci_atapi=");
    {
        int n = yn_ahci_atapi_count();
        if (n > 0 && p < end - 1) *p++ = (char)('0' + n);
        else if (p < end - 1) *p++ = '0';
    }
    cdchk_puts(&p, end, " usb=");
    cdchk_puts(&p, end, usb_open() == 0 ? "yes" : "no");
    cdchk_puts(&p, end, "\n");
    {
        /* AHCI port dump appended into the remaining buffer. */
        unsigned room = (unsigned)(end - p);
        if (room > 2u) {
            int used = yn_ahci_diag(p, room);
            if (used > 0) p += used;
        }
    }
    if (p >= end) p = end - 1;
    *p = 0;
    return (int)(p - out);
}

int yn_media_cd_present(void)
{
    return atapi_probe() == 0 || yn_ahci_atapi_count() > 0;
}
int yn_media_usb_present(void)
{
    return usb_open() == 0;
}
int yn_media_open(const char *name, yn_media_read_fn *read, void **context,
                  int *kind, uint32_t *size)
{
    if (!name || !read || !context || !kind || !size) return -1;
    /* Accept /dev/<node> and the /ydv/<node> device namespace. */
    if (!strncmp(name, "/ydv/", 5)) name += 5;
    else if (!strncmp(name, "/dev/", 5)) name += 5;
    if (!strcmp(name, "cd0")) {
        int rc = atapi_probe();
        if (rc == 0) {
            *read = yn_media_read;
            *context = (void *)(uintptr_t)YN_MEDIA_CD;
            *kind = YN_MEDIA_CD;
            *size = 0xffffffffu; /* real bound comes from the filesystem (PVD) */
            return 0;
        }
        /* No IDE ATAPI drive: try a SATA/AHCI optical port (VirtualBox
           attaches the CD to the SATA controller by default). */
        if (yn_ahci_atapi_count() > 0) {
            *read = yn_media_read;
            *context = (void *)(uintptr_t)CD_AHCI_CTX;
            *kind = YN_MEDIA_CD;
            *size = 0xffffffffu;
            return 0;
        }
        return -2;
    }
    if (!strcmp(name, "usb0")) {
        int rc = usb_open();
        if (rc != 0) return rc;
        *read = yn_media_read;
        *context = (void *)(uintptr_t)YN_MEDIA_USB;
        *kind = YN_MEDIA_USB;
        *size = 0xffffffffu;
        return 0;
    }
    return -2;
}
