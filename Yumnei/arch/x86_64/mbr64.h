#ifndef YUMNEI_MBR64_H
#define YUMNEI_MBR64_H

#include <stdint.h>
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
    YN_MBR_ERR_VERIFY = -6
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
#endif
