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
    YN_MBR_ERR_IMAGE = -7,
    YN_MBR_ERR_TABLE = -8,
    YN_MBR_ERR_PARTITION = -9
};

#define YN_MBR_PARTITIONS 4u
#define YN_MBR_FAT16_TYPE 0x0eu
#define YN_MBR_EXTENDED_TYPES 0x0fu
#define YN_MBR_BOOT_SECTORS 32768u

struct yn_mbr_partition {
    uint8_t type;
    uint8_t status;
    uint32_t start;
    uint32_t sectors;
};

static uint8_t yn_mbr_sector0[512] __attribute__((aligned(2)));
static uint8_t yn_mbr_sector1[512] __attribute__((aligned(2)));
static uint8_t yn_mbr_verify[512] __attribute__((aligned(2)));
static uint8_t yn_mbr_ebr[512] __attribute__((aligned(2)));
static uint8_t yn_mbr_ebr2[512] __attribute__((aligned(2)));

/* One visible partition slot: a primary, or a logical partition inside an
   extended container (start already made absolute). */
struct yn_mbr_slot {
    struct yn_mbr_partition part;
    int is_logical;
    unsigned primary_index;  /* own index, or containing primary for logicals */
    unsigned logical_index;  /* 1-based among logicals, 0 for primaries */
    uint32_t ebr_lba;        /* logicals: this partition's EBR sector */
    uint32_t prev_ebr_lba;   /* logicals: previous EBR (0 for the first) */
    uint32_t ext_start;      /* logicals: extended container start */
};

static inline uint32_t yn_mbr_get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline void yn_mbr_put32(uint8_t *p, uint32_t value) {
    p[0]=(uint8_t)value; p[1]=(uint8_t)(value>>8);
    p[2]=(uint8_t)(value>>16); p[3]=(uint8_t)(value>>24);
}

static inline int yn_mbr_is_gpt(void) {
    if (yn_mbr_sector1[0]=='E' && yn_mbr_sector1[1]=='F' &&
        yn_mbr_sector1[2]=='I' && yn_mbr_sector1[3]==' ' &&
        yn_mbr_sector1[4]=='P' && yn_mbr_sector1[5]=='A' &&
        yn_mbr_sector1[6]=='R' && yn_mbr_sector1[7]=='T') return 1;
    if (yn_mbr_sector0[510]==0x55u && yn_mbr_sector0[511]==0xaau) {
        for (unsigned i=0;i<YN_MBR_PARTITIONS;i++)
            if (yn_mbr_sector0[446u+i*16u+4u]==0xeeu) return 1;
    }
    return 0;
}

static inline int yn_mbr_load(uint8_t channel,uint8_t drive,
                              struct yn_mbr_partition partitions[YN_MBR_PARTITIONS],
                              uint64_t *total) {
    if (yn_ata64_init_device(channel,drive)!=0) return YN_MBR_ERR_DEVICE;
    if (yn_ata64_read(0,1,yn_mbr_sector0)!=0 ||
        yn_ata64_read(1,1,yn_mbr_sector1)!=0) return YN_MBR_ERR_READ;
    if (yn_mbr_is_gpt()) return YN_MBR_ERR_GPT;
    if (yn_mbr_sector0[510]!=0x55u || yn_mbr_sector0[511]!=0xaau) {
        for (unsigned i=446u;i<510u;i++)
            if (yn_mbr_sector0[i]) return YN_MBR_ERR_TABLE;
        yn_mbr_sector0[510]=0x55u;
        yn_mbr_sector0[511]=0xaau;
    }
    *total=yn_ata64_sector_count();
    for (unsigned i=0;i<YN_MBR_PARTITIONS;i++) {
        const uint8_t *entry=yn_mbr_sector0+446u+i*16u;
        uint32_t start=yn_mbr_get32(entry+8u),count=yn_mbr_get32(entry+12u);
        partitions[i].type=entry[4];
        partitions[i].status=entry[0];
        partitions[i].start=start;
        partitions[i].sectors=count;
        if (entry[4] && (!start || !count || (uint64_t)start+count>*total))
            return YN_MBR_ERR_TABLE;
    }
    for(unsigned i=0;i<YN_MBR_PARTITIONS;i++){
        if(!partitions[i].type)continue;
        uint64_t end=(uint64_t)partitions[i].start+partitions[i].sectors;
        for(unsigned j=i+1u;j<YN_MBR_PARTITIONS;j++){
            if(!partitions[j].type)continue;
            uint64_t other_end=(uint64_t)partitions[j].start+partitions[j].sectors;
            if((uint64_t)partitions[i].start<other_end&&
               (uint64_t)partitions[j].start<end)return YN_MBR_ERR_TABLE;
        }
    }
    return YN_MBR_OK;
}


static inline int yn_mbr_is_extended_type(uint8_t type) {
    return type==0x05u || type==YN_MBR_EXTENDED_TYPES || type==0x85u;
}

/* Load primaries into partitions[] and every visible slot (primaries
   first, then logicals from each extended container) into slots[]. */
static inline int yn_mbr_load_slots(uint8_t channel,uint8_t drive,
                                    struct yn_mbr_partition partitions[YN_MBR_PARTITIONS],
                                    struct yn_mbr_slot *slots,unsigned max_slots,
                                    unsigned *count_out,uint64_t *total_out) {
    int result=yn_mbr_load(channel,drive,partitions,total_out);
    if (result!=YN_MBR_OK) return result;
    unsigned count=0;
    for (unsigned i=0;i<YN_MBR_PARTITIONS;i++) {
        if (count>=max_slots) break;
        struct yn_mbr_slot *slot=&slots[count++];
        slot->part=partitions[i];
        slot->is_logical=0;
        slot->primary_index=i;
        slot->logical_index=0;
        slot->ebr_lba=0;
        slot->prev_ebr_lba=0;
        slot->ext_start=0;
    }
    unsigned logical_number=0;
    for (unsigned i=0;i<YN_MBR_PARTITIONS;i++) {
        if (!yn_mbr_is_extended_type(partitions[i].type)) continue;
        uint32_t ebr=partitions[i].start,prev=0;
        for (unsigned guard=0;guard<32u&&count<max_slots;guard++) {
            if (yn_ata64_read(ebr,1,yn_mbr_ebr)!=0) break;
            if (yn_mbr_ebr[510]!=0x55u||yn_mbr_ebr[511]!=0xaau) break;
            const uint8_t *entry0=yn_mbr_ebr+446u;
            if (entry0[4]) {
                uint32_t rel_start=yn_mbr_get32(entry0+8u);
                uint32_t count_sectors=yn_mbr_get32(entry0+12u);
                uint64_t abs_start=(uint64_t)ebr+rel_start;
                if (!count_sectors||abs_start+count_sectors>*total_out) break;
                struct yn_mbr_slot *slot=&slots[count++];
                slot->part.type=entry0[4];
                slot->part.status=entry0[0];
                slot->part.start=(uint32_t)abs_start;
                slot->part.sectors=count_sectors;
                slot->is_logical=1;
                slot->primary_index=i;
                slot->logical_index=++logical_number;
                slot->ebr_lba=ebr;
                slot->prev_ebr_lba=prev;
                slot->ext_start=partitions[i].start;
            }
            const uint8_t *entry1=yn_mbr_ebr+462u;
            if (!yn_mbr_is_extended_type(entry1[4])) break;
            uint64_t next=(uint64_t)partitions[i].start+yn_mbr_get32(entry1+8u);
            if (next<=ebr||next>*total_out) break;
            prev=ebr;
            ebr=(uint32_t)next;
        }
    }
    *count_out=count;
    return YN_MBR_OK;
}

static inline int yn_mbr_ebr_write_verified(uint32_t lba,const uint8_t *sector) {
    if (yn_ata64_write(lba,1,sector)!=0) return YN_MBR_ERR_WRITE;
    if (yn_ata64_read(lba,1,yn_mbr_verify)!=0) return YN_MBR_ERR_VERIFY;
    for (unsigned i=0;i<512u;i++)
        if (yn_mbr_verify[i]!=sector[i]) return YN_MBR_ERR_VERIFY;
    return YN_MBR_OK;
}

/* Delete one logical partition by unlinking it from the EBR chain:
   the next EBR takes its place, or the previous link is severed. */
static inline int yn_mbr_delete_logical(uint8_t channel,uint8_t drive,
                                        const struct yn_mbr_slot *slot) {
    if (!slot||!slot->is_logical) return YN_MBR_ERR_PARTITION;
    if (yn_ata64_init_device(channel,drive)!=0) return YN_MBR_ERR_DEVICE;
    if (yn_ata64_read(slot->ebr_lba,1,yn_mbr_ebr)!=0) return YN_MBR_ERR_READ;
    if (yn_mbr_ebr[510]!=0x55u||yn_mbr_ebr[511]!=0xaau) return YN_MBR_ERR_TABLE;
    const uint8_t *entry1=yn_mbr_ebr+462u;
    if (yn_mbr_is_extended_type(entry1[4])) {
        uint64_t next=(uint64_t)slot->ext_start+yn_mbr_get32(entry1+8u);
        if (next<=slot->ebr_lba) return YN_MBR_ERR_TABLE;
        if (yn_ata64_read((uint32_t)next,1,yn_mbr_ebr2)!=0) return YN_MBR_ERR_READ;
        /* The moved partition's start is relative to its own EBR: rebase it
           onto this EBR so its absolute start does not change. (Its
           next-EBR link is relative to the container start, unchanged.) */
        uint64_t abs_start=next+yn_mbr_get32(yn_mbr_ebr2+446u+8u);
        yn_mbr_put32(yn_mbr_ebr2+446u+8u,(uint32_t)(abs_start-slot->ebr_lba));
        return yn_mbr_ebr_write_verified(slot->ebr_lba,yn_mbr_ebr2);
    }
    if (!slot->prev_ebr_lba) {
        /* The only logical partition: blank its EBR, ending the chain. */
        memset(yn_mbr_ebr,0,512);
        return yn_mbr_ebr_write_verified(slot->ebr_lba,yn_mbr_ebr);
    }
    if (yn_ata64_read(slot->prev_ebr_lba,1,yn_mbr_ebr2)!=0) return YN_MBR_ERR_READ;
    memset(yn_mbr_ebr2+462u,0,16);
    return yn_mbr_ebr_write_verified(slot->prev_ebr_lba,yn_mbr_ebr2);
}

static inline int yn_mbr_store_table(void) {
    if (yn_ata64_write(0,1,yn_mbr_sector0)!=0) return YN_MBR_ERR_WRITE;
    if (yn_ata64_read(0,1,yn_mbr_verify)!=0) return YN_MBR_ERR_VERIFY;
    for (unsigned i=0u;i<512u;i++)
        if (yn_mbr_verify[i]!=yn_mbr_sector0[i]) return YN_MBR_ERR_VERIFY;
    return YN_MBR_OK;
}

static inline int yn_mbr_delete_partition(uint8_t channel,uint8_t drive,unsigned index) {
    struct yn_mbr_partition partitions[YN_MBR_PARTITIONS];
    uint64_t total;
    if (index>=YN_MBR_PARTITIONS) return YN_MBR_ERR_PARTITION;
    int result=yn_mbr_load(channel,drive,partitions,&total);
    if (result!=YN_MBR_OK) return result;
    if (!partitions[index].type || partitions[index].type==0x05u ||
        partitions[index].type==YN_MBR_EXTENDED_TYPES ||
        partitions[index].type==0x85u) return YN_MBR_ERR_PARTITION;
    for (unsigned i=0;i<16u;i++) yn_mbr_sector0[446u+index*16u+i]=0;
    return yn_mbr_store_table();
}

static inline int yn_mbr_create_partition(uint8_t channel,uint8_t drive,
                                          uint8_t type,uint32_t start,uint32_t sectors) {
    struct yn_mbr_partition partitions[YN_MBR_PARTITIONS];
    uint64_t total;
    if ((type!=YN_MBR_PARTITION_TYPE && type!=YN_MBR_FAT16_TYPE) ||
        start<YN_MBR_PARTITION_START || !sectors ||
        (uint64_t)start+sectors>0xffffffffull) return YN_MBR_ERR_PARTITION;
    int result=yn_mbr_load(channel,drive,partitions,&total);
    if (result!=YN_MBR_OK) return result;
    if ((uint64_t)start+sectors>total) return YN_MBR_ERR_CAPACITY;
    unsigned free_index=YN_MBR_PARTITIONS;
    for (unsigned i=0;i<YN_MBR_PARTITIONS;i++) {
        if (!partitions[i].type) { if (free_index==YN_MBR_PARTITIONS) free_index=i; continue; }
        uint64_t old_end=(uint64_t)partitions[i].start+partitions[i].sectors;
        if ((uint64_t)start<old_end && (uint64_t)partitions[i].start<(uint64_t)start+sectors)
            return YN_MBR_ERR_PARTITION;
    }
    if (free_index==YN_MBR_PARTITIONS) return YN_MBR_ERR_PARTITION;
    uint8_t *entry=yn_mbr_sector0+446u+free_index*16u;
    for (unsigned i=0;i<16u;i++) entry[i]=0;
    /* Match the whole-disk image layout (create_boot_disk.py): the ext2
       root is the bootable entry, the FAT16 boot volume is not. */
    entry[0]=type==YN_MBR_PARTITION_TYPE?0x80u:0u;
    entry[1]=0xfeu; entry[2]=0xffu; entry[3]=0xffu;
    entry[4]=type;
    entry[5]=0xfeu; entry[6]=0xffu; entry[7]=0xffu;
    yn_mbr_put32(entry+8u,start);
    yn_mbr_put32(entry+12u,sectors);
    return yn_mbr_store_table();
}

static inline int yn_mbr_create_root_partition(uint8_t channel,uint8_t drive,
                                               uint32_t sectors,uint32_t *created_start) {
    struct yn_mbr_partition partitions[YN_MBR_PARTITIONS];
    uint64_t total;
    int result=yn_mbr_load(channel,drive,partitions,&total);
    if (result!=YN_MBR_OK) return result;
    if (total<=YN_MBR_BOOT_SECTORS) return YN_MBR_ERR_CAPACITY;
    uint64_t limit=total-YN_MBR_BOOT_SECTORS;
    uint64_t candidate=YN_MBR_PARTITION_START;
    for (;;) {
        int moved=0;
        for (unsigned i=0;i<YN_MBR_PARTITIONS;i++) {
            if (!partitions[i].type) continue;
            uint64_t end=(uint64_t)partitions[i].start+partitions[i].sectors;
            if (candidate<end && (uint64_t)partitions[i].start<candidate+sectors) {
                candidate=(end+2047u)&~2047ull;
                moved=1;
                break;
            }
        }
        if (!moved) break;
        if (candidate+sectors>limit) return YN_MBR_ERR_CAPACITY;
    }
    if (candidate+sectors>limit || candidate>0xffffffffull) return YN_MBR_ERR_CAPACITY;
    result=yn_mbr_create_partition(channel,drive,YN_MBR_PARTITION_TYPE,
                                   (uint32_t)candidate,sectors);
    if (result==YN_MBR_OK) *created_start=(uint32_t)candidate;
    return result;
}

static inline int yn_mbr_create_boot_partition(uint8_t channel,uint8_t drive,
                                               uint32_t *created_start) {
    uint64_t total=0;
    struct yn_mbr_partition partitions[YN_MBR_PARTITIONS];
    int result=yn_mbr_load(channel,drive,partitions,&total);
    if (result!=YN_MBR_OK) return result;
    if (total<YN_MBR_BOOT_SECTORS+YN_MBR_PARTITION_START ||
        total-YN_MBR_BOOT_SECTORS>0xffffffffull)
        return YN_MBR_ERR_CAPACITY;
    /* Align the start down to a 1 MiB boundary like every other partition
       this installer creates; size runs to the end of the disk. */
    uint64_t aligned=(total-YN_MBR_BOOT_SECTORS)&~2047ull;
    if (aligned<YN_MBR_PARTITION_START || aligned>0xffffffffull)
        return YN_MBR_ERR_CAPACITY;
    uint32_t start=(uint32_t)aligned;
    result=yn_mbr_create_partition(channel,drive,YN_MBR_FAT16_TYPE,start,
                                   (uint32_t)(total-aligned));
    if (result==YN_MBR_OK) *created_start=start;
    return result;
}

#define YN_INSTALL_CHUNK_SECTORS 32u
#define YN_INSTALL_CHUNK_BYTES (YN_INSTALL_CHUNK_SECTORS * 512u)
static uint8_t yn_install_readback[YN_INSTALL_CHUNK_BYTES] __attribute__((aligned(16)));
static uint8_t yn_install_sector[512] __attribute__((aligned(2)));
/* Status line and progress bar inside the installer window. */
static void yn_mbr_progress(const char *message,uint32_t done,uint32_t total) {
    /* Blue/cyan theme attributes (see installer_ui.h palette):
       0x51 dark blue on light panel, 0x53 bright cyan blocks, 0x56 mid blue. */
    volatile uint16_t *vga=(volatile uint16_t *)0xb8000;
    for(unsigned x=10;x<70u;x++)vga[11u*80u+x]=vga[13u*80u+x]=vga[14u*80u+x]=(uint16_t)' '|(0x51u<<8);
    unsigned length=0;while(message[length]&&length<60u)length++;
    for(unsigned i=0;i<length;i++)vga[11u*80u+(80u-length)/2u+i]=(uint16_t)(uint8_t)message[i]|(0x51u<<8);
    if(!total)return;
    uint32_t percent=(uint32_t)(((uint64_t)done*100u)/total);
    for(unsigned i=0;i<50u;i++)
        vga[13u*80u+15u+i]=(uint16_t)(i<percent/2u?0xdbu:0xb0u)|((i<percent/2u?0x53u:0x56u)<<8);
    char text[4]={percent>=100u?'1':' ',percent>=10u?(char)('0'+(percent/10u)%10u):' ',(char)('0'+percent%10u),'%'};
    for(unsigned i=0;i<4u;i++)vga[14u*80u+38u+i]=(uint16_t)(uint8_t)text[i]|(0x51u<<8);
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

static inline int yn_install_copy(const uint8_t *image,
                                  uint32_t source_lba,uint32_t target_lba,uint32_t count,
                                  int patch_hidden_sector,
                                  const char *message,uint32_t progress_total) {
    uint32_t progress_done=0;
    if (patch_hidden_sector) {
        for (unsigned i=0;i<512u;i++) yn_install_sector[i]=image[(size_t)source_lba*512u+i];
        yn_mbr_put32(yn_install_sector+28u,target_lba);
        if (yn_ata64_write(target_lba,1,yn_install_sector)!=0) return YN_MBR_ERR_WRITE;
        if (yn_ata64_read(target_lba,1,yn_mbr_verify)!=0) return YN_MBR_ERR_VERIFY;
        for (unsigned i=0;i<512u;i++)
            if (yn_mbr_verify[i]!=yn_install_sector[i]) return YN_MBR_ERR_VERIFY;
        source_lba++;target_lba++;count--;progress_done++;
        yn_mbr_progress(message,progress_done,progress_total);
    }
    while (count) {
        uint32_t batch=count>YN_INSTALL_CHUNK_SECTORS?YN_INSTALL_CHUNK_SECTORS:count;
        const uint8_t *source=image+(size_t)source_lba*512u;
        if (yn_ata64_write(target_lba,batch,source)!=0) return YN_MBR_ERR_WRITE;
        if (yn_ata64_read(target_lba,batch,yn_install_readback)!=0) return YN_MBR_ERR_VERIFY;
        for (uint32_t i=0;i<batch*512u;i++)
            if (yn_install_readback[i]!=source[i]) return YN_MBR_ERR_VERIFY;
        source_lba+=batch;target_lba+=batch;count-=batch;progress_done+=batch;
        yn_mbr_progress(message,progress_done,progress_total);
    }
    return YN_MBR_OK;
}

/* Preserve other MBR partitions while installing the image's ext2 root and
   FAT16 Limine volume into the selected existing primary partitions. */
static inline int yn_mbr_install_partition(uint8_t channel,uint8_t drive,
                                           const uint8_t *image,uint32_t image_bytes,
                                           unsigned root_index,unsigned boot_index) {
    struct yn_mbr_partition partitions[YN_MBR_PARTITIONS],source_parts[YN_MBR_PARTITIONS];
    uint64_t total;
    if (!image || image_bytes%512u || root_index>=YN_MBR_PARTITIONS ||
        boot_index>=YN_MBR_PARTITIONS) return YN_MBR_ERR_IMAGE;
    uint32_t image_sectors=image_bytes/512u;
    if (image_sectors<YN_MBR_PARTITION_START) return YN_MBR_ERR_IMAGE;
    if (image[510]!=0x55u || image[511]!=0xaau) return YN_MBR_ERR_IMAGE;
    for (unsigned i=0;i<YN_MBR_PARTITIONS;i++) {
        const uint8_t *entry=image+446u+i*16u;
        source_parts[i].type=entry[4];
        source_parts[i].status=entry[0];
        source_parts[i].start=yn_mbr_get32(entry+8u);
        source_parts[i].sectors=yn_mbr_get32(entry+12u);
        if (entry[4] && (!source_parts[i].sectors ||
            (uint64_t)source_parts[i].start+source_parts[i].sectors>image_sectors))
            return YN_MBR_ERR_IMAGE;
    }
    unsigned source_root=YN_MBR_PARTITIONS,source_boot=YN_MBR_PARTITIONS;
    for (unsigned i=0;i<YN_MBR_PARTITIONS;i++) {
        if (source_parts[i].type==YN_MBR_PARTITION_TYPE) source_root=i;
        if (source_parts[i].type==YN_MBR_FAT16_TYPE) source_boot=i;
    }
    if (source_root==YN_MBR_PARTITIONS || source_boot==YN_MBR_PARTITIONS)
        return YN_MBR_ERR_IMAGE;
    if (source_parts[source_root].start<YN_MBR_PARTITION_START ||
        source_parts[source_boot].start<YN_MBR_PARTITION_START ||
        (uint64_t)source_parts[source_root].start+source_parts[source_root].sectors>
            source_parts[source_boot].start ||
        (uint64_t)source_parts[source_boot].start+source_parts[source_boot].sectors>image_sectors)
        return YN_MBR_ERR_IMAGE;
    int result=yn_mbr_load(channel,drive,partitions,&total);
    if (result!=YN_MBR_OK) return result;
    if (partitions[root_index].type!=YN_MBR_PARTITION_TYPE ||
        partitions[boot_index].type!=YN_MBR_FAT16_TYPE ||
        root_index==boot_index ||
        partitions[root_index].sectors<source_parts[source_root].sectors ||
        partitions[boot_index].sectors<source_parts[source_boot].sectors)
        return YN_MBR_ERR_PARTITION;
    uint64_t root_end=(uint64_t)partitions[root_index].start+partitions[root_index].sectors;
    uint64_t boot_end=(uint64_t)partitions[boot_index].start+partitions[boot_index].sectors;
    if ((uint64_t)partitions[root_index].start<boot_end &&
        (uint64_t)partitions[boot_index].start<root_end) return YN_MBR_ERR_PARTITION;
    for (unsigned i=0;i<YN_MBR_PARTITIONS;i++)
        if (partitions[i].type && partitions[i].start<YN_MBR_PARTITION_START)
            return YN_MBR_ERR_PARTITION;

    if (yn_ata64_init_device(channel,drive)!=0) return YN_MBR_ERR_DEVICE;
    yn_mbr_progress("Installing Limine boot stages...",0,YN_MBR_PARTITION_START-1u);
    result=yn_install_copy(image,1u,1u,YN_MBR_PARTITION_START-1u,0,
                           "Installing Limine boot stages...",YN_MBR_PARTITION_START-1u);
    if (result!=YN_MBR_OK) return result;
    yn_mbr_progress("Formatting and installing ext2...",0,source_parts[source_root].sectors);
    result=yn_install_copy(image,source_parts[source_root].start,
                           partitions[root_index].start,source_parts[source_root].sectors,0,
                           "Formatting and installing ext2...",source_parts[source_root].sectors);
    if (result!=YN_MBR_OK) return result;
    yn_mbr_progress("Installing FAT16 boot files...",0,source_parts[source_boot].sectors);
    result=yn_install_copy(image,source_parts[source_boot].start,
                           partitions[boot_index].start,source_parts[source_boot].sectors,1,
                           "Installing FAT16 boot files...",source_parts[source_boot].sectors);
    if (result!=YN_MBR_OK) return result;

    /* Make the chosen installed ext2 volume the first Linux MBR entry because
       the normal root mount intentionally selects the first type-0x83 entry. */
    unsigned first_linux=YN_MBR_PARTITIONS;
    for(unsigned i=0;i<YN_MBR_PARTITIONS;i++)
        if(yn_mbr_sector0[446u+i*16u+4u]==YN_MBR_PARTITION_TYPE){first_linux=i;break;}
    if(first_linux==YN_MBR_PARTITIONS)return YN_MBR_ERR_PARTITION;
    if(first_linux!=root_index){
        for(unsigned i=0;i<16u;i++){
            uint8_t swap=yn_mbr_sector0[446u+first_linux*16u+i];
            yn_mbr_sector0[446u+first_linux*16u+i]=yn_mbr_sector0[446u+root_index*16u+i];
            yn_mbr_sector0[446u+root_index*16u+i]=swap;
        }
    }

    /* Preserve disk identity and the selected partition table; replace only
       the boot code with the matching Limine code from the prebuilt image. */
    for (unsigned i=0;i<440u;i++) yn_mbr_sector0[i]=image[i];
    result=yn_mbr_store_table();
    if (result!=YN_MBR_OK) return result;
    yn_mbr_progress("Installation verified.",1u,1u);
    return YN_MBR_OK;
}

#endif
