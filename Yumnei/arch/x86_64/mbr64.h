#ifndef YUMNEI_MBR64_H
#define YUMNEI_MBR64_H

#include <stdint.h>
#include <stddef.h>
#include "ata64.h"

#define YN_MBR_PARTITION_START 2048u
#define YN_MBR_PARTITION_TYPE 0x83u

enum yn_mbr_result {
    YN_MBR_OK = 0,
    YN_MBR_ERR_DEVICE = -1,
    YN_MBR_ERR_CAPACITY = -2,
    YN_MBR_ERR_READ = -3,
    YN_MBR_ERR_GPT = -4,
    YN_MBR_ERR_WRITE = -5,
    YN_MBR_ERR_VERIFY = -6,
    YN_MBR_ERR_IMAGE = -7
};

static uint8_t yn_mbr_sector0[512] __attribute__((aligned(2)));
static uint8_t yn_mbr_sector1[512] __attribute__((aligned(2)));
static uint8_t yn_mbr_verify[512] __attribute__((aligned(2)));

static inline uint32_t yn_mbr_get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline void yn_mbr_put32(uint8_t *p, uint32_t value) {
    p[0]=(uint8_t)value; p[1]=(uint8_t)(value>>8);
    p[2]=(uint8_t)(value>>16); p[3]=(uint8_t)(value>>24);
}

/* Writes one active Linux-type MBR partition after explicit UI confirmation.
   Existing boot code and disk signature are retained; partition entries replaced. */
static inline int yn_mbr_create_single_partition(uint8_t channel,uint8_t drive) {
    if (yn_ata64_init_device(channel,drive)!=0) return YN_MBR_ERR_DEVICE;
    uint64_t total=yn_ata64_sector_count();
    if (total <= YN_MBR_PARTITION_START || (!yn_ata64_has_lba48() && total > 0x10000000ull))
        return YN_MBR_ERR_CAPACITY;
    if (yn_ata64_read(0,1,yn_mbr_sector0)!=0 ||
        yn_ata64_read(1,1,yn_mbr_sector1)!=0) return YN_MBR_ERR_READ;

    if (yn_mbr_sector1[0]=='E' && yn_mbr_sector1[1]=='F' &&
        yn_mbr_sector1[2]=='I' && yn_mbr_sector1[3]==' ' &&
        yn_mbr_sector1[4]=='P' && yn_mbr_sector1[5]=='A' &&
        yn_mbr_sector1[6]=='R' && yn_mbr_sector1[7]=='T')
        return YN_MBR_ERR_GPT;

    if (yn_mbr_sector0[510]==0x55 && yn_mbr_sector0[511]==0xaa) {
        for (unsigned i=0;i<4u;i++) {
            const uint8_t *entry=yn_mbr_sector0+446u+i*16u;
            if (entry[4]==0xeeu) return YN_MBR_ERR_GPT;
        }
    }

    uint64_t available=total-YN_MBR_PARTITION_START;
    uint32_t length=available>0xffffffffull?0xffffffffu:(uint32_t)available;
    if (!length) return YN_MBR_ERR_CAPACITY;

    for (unsigned i=446u;i<510u;i++) yn_mbr_sector0[i]=0;
    uint8_t *entry=yn_mbr_sector0+446u;
    entry[0]=0x80u;
    entry[1]=0xfeu; entry[2]=0xffu; entry[3]=0xffu;
    entry[4]=YN_MBR_PARTITION_TYPE;
    entry[5]=0xfeu; entry[6]=0xffu; entry[7]=0xffu;
    yn_mbr_put32(entry+8u,YN_MBR_PARTITION_START);
    yn_mbr_put32(entry+12u,length);
    yn_mbr_sector0[510]=0x55u;
    yn_mbr_sector0[511]=0xaau;

    if (yn_ata64_write(0,1,yn_mbr_sector0)!=0) return YN_MBR_ERR_WRITE;
    if (yn_ata64_read(0,1,yn_mbr_verify)!=0) return YN_MBR_ERR_VERIFY;
    for (unsigned i=440u;i<512u;i++)
        if (yn_mbr_verify[i]!=yn_mbr_sector0[i]) return YN_MBR_ERR_VERIFY;
    return YN_MBR_OK;
}

#define YN_INSTALL_CHUNK_SECTORS 32u
#define YN_INSTALL_CHUNK_BYTES (YN_INSTALL_CHUNK_SECTORS * 512u)
static uint8_t yn_install_readback[YN_INSTALL_CHUNK_BYTES] __attribute__((aligned(16)));
static void yn_mbr_progress(const char *message,uint32_t done,uint32_t total) {
    volatile uint16_t *vga=(volatile uint16_t *)0xb8000;
    const uint8_t color=0x1fu;
    const char *prefix="                    ";
    unsigned x=0;
    while(prefix[x] && x<80u){vga[20u*80u+x]=(uint16_t)(uint8_t)prefix[x]|((uint16_t)color<<8);x++;}
    x=20u;
    while(message[x-20u] && x<79u){vga[20u*80u+x]=(uint16_t)(uint8_t)message[x-20u]|((uint16_t)color<<8);x++;}
    if(total) {
        uint32_t percent=(uint32_t)(((uint64_t)done*100u)/total);
        char digits[4];unsigned n=0;
        if(!percent)digits[n++]='0';
        else {char rev[4];unsigned r=0;while(percent&&r<4u){rev[r++]=(char)('0'+percent%10u);percent/=10u;}while(r)digits[n++]=rev[--r];}
        const char *label="  ";
        while(*label&&x<79u)vga[20u*80u+x++]=(uint16_t)(uint8_t)*label++|((uint16_t)color<<8);
        for(unsigned i=0;i<n&&x<79u;i++)vga[20u*80u+x++]=(uint16_t)(uint8_t)digits[i]|((uint16_t)color<<8);
        if(x<79u)vga[20u*80u+x++]=(uint16_t)'%'|((uint16_t)color<<8);
    }
    while(x<80u)vga[20u*80u+x++]=(uint16_t)' '|((uint16_t)color<<8);
}


/* Install the complete prebuilt Limine/MBR image without rewriting sector 0
   after the copy. The image's own MBR, partition table, embedded BIOS stages,
   and ext2 layout are a matched set; changing the partition entry afterward is
   unnecessary because the ext2 filesystem intentionally remains image-sized.
   Every written chunk is read back and checked. */
static inline int yn_mbr_install_image(uint8_t channel,uint8_t drive,
                                       const uint8_t *image,uint32_t image_bytes) {
    if(!image || image_bytes<((YN_MBR_PARTITION_START+16u)*512u) ||
       (image_bytes%512u)!=0u) return YN_MBR_ERR_IMAGE;
    uint32_t image_sectors=image_bytes/512u;
    if(image[510]!=0x55u || image[511]!=0xaau) return YN_MBR_ERR_IMAGE;
    const uint8_t *part=image+446u;
    uint32_t start=yn_mbr_get32(part+8u);
    uint32_t count=yn_mbr_get32(part+12u);
    if(part[4]!=YN_MBR_PARTITION_TYPE || start!=YN_MBR_PARTITION_START ||
       !count || (uint64_t)start+count>image_sectors) return YN_MBR_ERR_IMAGE;

    yn_mbr_progress("Initializing ATA disk...",0,0);
    if(yn_ata64_init_device(channel,drive)!=0) { yn_mbr_progress("ATA initialization timed out/failed.",0,0); return YN_MBR_ERR_DEVICE; }
    yn_mbr_progress("Checking disk capacity...",0,0);
    uint64_t total=yn_ata64_sector_count();
    if(total<image_sectors || total<=YN_MBR_PARTITION_START ||
       (!yn_ata64_has_lba48() && total>0x10000000ull))
        return YN_MBR_ERR_CAPACITY;

    yn_mbr_progress("Reading existing disk metadata...",0,0);
    if(yn_ata64_read(0,1,yn_mbr_sector0)!=0 ||
       yn_ata64_read(1,1,yn_mbr_sector1)!=0) { yn_mbr_progress("Disk metadata read failed.",0,0); return YN_MBR_ERR_READ; }
    if(yn_mbr_sector1[0]=='E' && yn_mbr_sector1[1]=='F' &&
       yn_mbr_sector1[2]=='I' && yn_mbr_sector1[3]==' ' &&
       yn_mbr_sector1[4]=='P' && yn_mbr_sector1[5]=='A' &&
       yn_mbr_sector1[6]=='R' && yn_mbr_sector1[7]=='T')
        return YN_MBR_ERR_GPT;
    if(yn_mbr_sector0[510]==0x55u && yn_mbr_sector0[511]==0xaau) {
        for(unsigned i=0;i<4u;i++)
            if(yn_mbr_sector0[446u+i*16u+4u]==0xeeu) return YN_MBR_ERR_GPT;
    }

    uint32_t done=0;
    yn_mbr_progress("Writing and verifying image...",0,image_sectors);
    while(done<image_sectors) {
        uint32_t batch=image_sectors-done;
        if(batch>YN_INSTALL_CHUNK_SECTORS) batch=YN_INSTALL_CHUNK_SECTORS;
        const uint8_t *source=image+(size_t)done*512u;
        if(yn_ata64_write(done,batch,source)!=0) { yn_mbr_progress("Disk write failed.",done,image_sectors); return YN_MBR_ERR_WRITE; }
        if(yn_ata64_read(done,batch,yn_install_readback)!=0) { yn_mbr_progress("Read-back failed.",done,image_sectors); return YN_MBR_ERR_VERIFY; }
        for(uint32_t i=0;i<batch*512u;i++)
            if(yn_install_readback[i]!=source[i]) { yn_mbr_progress("Read-back mismatch.",done,image_sectors); return YN_MBR_ERR_VERIFY; }
        done+=batch;
        yn_mbr_progress("Writing/verifying image...",done,image_sectors);
    }

    /* Do not touch the MBR after the verified image write. Limine's BIOS
       stage locations and the image's partition geometry must remain exactly
       as produced by create_boot_disk.py. The unused tail of a larger target
       disk is intentionally left unpartitioned for this installer milestone. */
    yn_mbr_progress("Image installed and read-back verified.",image_sectors,image_sectors);
    return YN_MBR_OK;
}

#endif
