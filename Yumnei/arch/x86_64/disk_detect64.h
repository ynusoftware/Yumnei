#ifndef YUMNEI_DISK_DETECT64_H
#define YUMNEI_DISK_DETECT64_H

#include <stdint.h>
#include "ahci64.h"

#define YN_DISK_MAX 4u

struct yn_detected_disk {
    uint8_t channel;
    uint8_t drive;
    uint8_t lba48;
    uint64_t sectors;
    char model[41];
};

static inline void yn_disk_outb(uint16_t port,uint8_t value){__asm__ volatile("outb %0,%1"::"a"(value),"Nd"(port));}
static inline uint8_t yn_disk_inb(uint16_t port){uint8_t value;__asm__ volatile("inb %1,%0":"=a"(value):"Nd"(port));return value;}
static inline uint16_t yn_disk_inw(uint16_t port){uint16_t value;__asm__ volatile("inw %1,%0":"=a"(value):"Nd"(port));return value;}
static inline void yn_disk_delay(uint16_t control){(void)yn_disk_inb(control);(void)yn_disk_inb(control);(void)yn_disk_inb(control);(void)yn_disk_inb(control);}

static inline int yn_disk_identify(uint8_t channel,uint8_t drive,struct yn_detected_disk *disk){
    const uint16_t io=channel?0x170u:0x1f0u;
    const uint16_t control=channel?0x376u:0x3f6u;
    const uint16_t status_port=(uint16_t)(io+7u);
    uint16_t identify[256];
    if(!disk||drive>1u)return -1;
    /* AHCI/SATA disks enumerate through the AHCI driver first; the legacy
       IDE probe below runs when no AHCI slot maps to this channel/drive. */
    if(yn_ahci_init()==0){
        int slot=yn_ahci_slot_for(channel,drive);
        if(slot>=0){
            uint64_t sec=0;
            int l48=0;
            char model[41];
            if(yn_ahci_identify_slot(slot,&sec,&l48,model)==0&&sec){
                disk->channel=channel;disk->drive=drive;
                disk->sectors=sec;disk->lba48=(uint8_t)l48;
                for(unsigned i=0;i<41u;i++)disk->model[i]=model[i];
                disk->model[40]=0;
                return 0;
            }
        }
    }
    yn_disk_outb((uint16_t)(io+6u),(uint8_t)(0xa0u|(drive<<4)));yn_disk_delay(control);
    yn_disk_outb((uint16_t)(io+2u),0);yn_disk_outb((uint16_t)(io+3u),0);
    yn_disk_outb((uint16_t)(io+4u),0);yn_disk_outb((uint16_t)(io+5u),0);
    yn_disk_outb(status_port,0xecu);
    uint8_t status=yn_disk_inb(status_port);
    if(!status||status==0xffu)return -1;
    for(uint32_t i=0;i<1000000u;i++){
        status=yn_disk_inb(status_port);
        if(status&0x21u)return -1;
        if(!(status&0x80u)&&(status&0x08u))break;
        if(i+1u==1000000u)return -1;
        __asm__ volatile("pause");
    }
    if(yn_disk_inb((uint16_t)(io+4u))||yn_disk_inb((uint16_t)(io+5u)))return -1;
    for(unsigned i=0;i<256u;i++)identify[i]=yn_disk_inw(io);
    if(!(identify[49]&(1u<<9)))return -1;
    uint64_t sectors=(uint32_t)identify[60]|((uint32_t)identify[61]<<16);
    uint8_t lba48=(uint8_t)((identify[83]&(1u<<10))!=0u);
    if(lba48){
        uint64_t extended=(uint64_t)identify[100]|((uint64_t)identify[101]<<16)|
            ((uint64_t)identify[102]<<32)|((uint64_t)identify[103]<<48);
        if(extended)sectors=extended;
    }
    if(!sectors)return -1;
    disk->channel=channel;disk->drive=drive;disk->sectors=sectors;disk->lba48=lba48;
    for(unsigned i=0;i<20u;i++){
        uint16_t word=identify[27u+i];
        char high=(char)(word>>8),low=(char)word;
        disk->model[i*2u]=(high>=32&&high<127)?high:' ';
        disk->model[i*2u+1u]=(low>=32&&low<127)?low:' ';
    }
    disk->model[40]=0;
    for(int i=39;i>=0&&disk->model[i]==' ';--i)disk->model[i]=0;
    return 0;
}

static inline unsigned yn_disk_detect(struct yn_detected_disk *disks){
    unsigned count=0;if(!disks)return 0;
    for(uint8_t channel=0;channel<2u;channel++)for(uint8_t drive=0;drive<2u;drive++){
        if(count>=YN_DISK_MAX)return count;
        if(yn_disk_identify(channel,drive,&disks[count])==0)++count;
    }
    return count;
}
#endif
