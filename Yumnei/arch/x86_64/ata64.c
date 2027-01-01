#include "ata64.h"
#include "ahci64.h"

static uint16_t ata_io=0x1f0u;
static uint16_t ata_control=0x3f6u;
#define ATA_DATA (ata_io)
#define ATA_COUNT (ata_io+2u)
#define ATA_LBA0 (ata_io+3u)
#define ATA_LBA1 (ata_io+4u)
#define ATA_LBA2 (ata_io+5u)
#define ATA_DRIVE (ata_io+6u)
#define ATA_STATUS (ata_io+7u)
#define ATA_COMMAND (ata_io+7u)
#define ATA_CONTROL (ata_control)
#define ST_ERR 0x01u
#define ST_DRQ 0x08u
#define ST_DF 0x20u
#define ST_BSY 0x80u
#define TIMEOUT 1000000u

static uint64_t sectors;
static uint8_t selected_drive;
static int lba48_supported;
/* When an AHCI controller with disks is present, channel/drive pairs map
   onto its first SATA ports (see ahci64.c) and take precedence over the
   legacy IDE channels below. */
static int selected_is_ahci;
static int selected_ahci_slot = -1;

static inline void outb(uint16_t p,uint8_t v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p));}
static inline uint8_t inb(uint16_t p){uint8_t v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p));return v;}
static inline uint16_t inw(uint16_t p){uint16_t v;__asm__ volatile("inw %1,%0":"=a"(v):"Nd"(p));return v;}
static inline void outw(uint16_t p,uint16_t v){__asm__ volatile("outw %0,%1"::"a"(v),"Nd"(p));}

static void delay400(void){(void)inb(ATA_CONTROL);(void)inb(ATA_CONTROL);(void)inb(ATA_CONTROL);(void)inb(ATA_CONTROL);}
static int wait_not_busy(void){
    for(uint32_t i=0;i<TIMEOUT;i++){uint8_t s=inb(ATA_STATUS);if(!s||s==0xff)return -1;if(!(s&ST_BSY))return 0;__asm__ volatile("pause");}return -1;
}
static int wait_drq(void){
    for(uint32_t i=0;i<TIMEOUT;i++){uint8_t s=inb(ATA_STATUS);if(!s||s==0xff||(s&(ST_ERR|ST_DF)))return -1;if(!(s&ST_BSY)&&(s&ST_DRQ))return 0;__asm__ volatile("pause");}return -1;
}
static int wait_done(void){
    for(uint32_t i=0;i<TIMEOUT;i++){uint8_t s=inb(ATA_STATUS);if(!s||s==0xff||(s&(ST_ERR|ST_DF)))return -1;if(!(s&(ST_BSY|ST_DRQ)))return 0;__asm__ volatile("pause");}return -1;
}

int yn_ata64_init_device(uint8_t channel,uint8_t drive){
    if(channel>1u||drive>1u)return -1;
    if(yn_ahci_init()==0){
        int slot=yn_ahci_slot_for(channel,drive);
        if(slot>=0){
            uint64_t sec=0;
            int l48=0;
            char model[41];
            if(yn_ahci_identify_slot(slot,&sec,&l48,model)==0&&sec){
                sectors=sec;
                lba48_supported=l48;
                selected_is_ahci=1;
                selected_ahci_slot=slot;
                return 0;
            }
        }
    }
    selected_is_ahci=0;
    selected_ahci_slot=-1;
    /* This initial PIO implementation supports both legacy IDE channels. */
    uint16_t io=channel?0x170u:0x1f0u;
    uint16_t control=channel?0x376u:0x3f6u;
    ata_io=io;ata_control=control;
    sectors=0;lba48_supported=0;
    selected_drive=(uint8_t)((channel<<1)|drive);
    outb((uint16_t)(io+6u),(uint8_t)(0xa0u|(drive<<4))); 
    (void)inb(control);(void)inb(control);(void)inb(control);(void)inb(control);
    outb((uint16_t)(io+2u),0);outb((uint16_t)(io+3u),0);
    outb((uint16_t)(io+4u),0);outb((uint16_t)(io+5u),0);
    outb((uint16_t)(io+7u),0xecu);
    uint8_t status=inb((uint16_t)(io+7u));
    if(!status||status==0xffu)return -1;
    for(uint32_t i=0;i<TIMEOUT;i++){
        status=inb((uint16_t)(io+7u));
        if(status&(ST_ERR|ST_DF))return -1;
        if(!(status&ST_BSY)&& (status&ST_DRQ))break;
        if(i+1u==TIMEOUT)return -1;
        __asm__ volatile("pause");
    }
    uint16_t identify[256];
    for(unsigned i=0;i<256u;i++)identify[i]=inw(io);
    uint32_t lba28=(uint32_t)identify[60]|((uint32_t)identify[61]<<16);
    sectors=lba28;
    if((identify[83]&(1u<<10))!=0u){
        uint64_t lba48=(uint64_t)identify[100]|
            ((uint64_t)identify[101]<<16)|((uint64_t)identify[102]<<32)|
            ((uint64_t)identify[103]<<48);
        if(lba48){sectors=lba48;lba48_supported=1;}
    }
    return sectors?0:-1;
}

int yn_ata64_init(void){return yn_ata64_init_device(0u,0u);}
uint64_t yn_ata64_sector_count(void){return sectors;}
int yn_ata64_has_lba48(void){return lba48_supported;}

static int select_lba(uint64_t lba,uint16_t count,uint8_t command){
    if(!count||!sectors||lba>=sectors||(uint64_t)count>sectors-lba)return -1;
    if(wait_not_busy()!=0)return -1;
    outb(ATA_DRIVE,(uint8_t)(0xe0u|((selected_drive&1u)<<4)));delay400();
    if(lba48_supported){
        outb(ATA_COUNT,(uint8_t)(count>>8));
        outb(ATA_LBA0,(uint8_t)(lba>>24));
        outb(ATA_LBA1,(uint8_t)(lba>>32));
        outb(ATA_LBA2,(uint8_t)(lba>>40));
        outb(ATA_COUNT,(uint8_t)count);
        outb(ATA_LBA0,(uint8_t)lba);
        outb(ATA_LBA1,(uint8_t)(lba>>8));
        outb(ATA_LBA2,(uint8_t)(lba>>16));
        outb(ATA_COMMAND,command==0x20u?0x24u:0x34u);
    }else{
        if(lba>0x0fffffffu||(uint64_t)count>0x10000000ull-lba)return -1;
        outb(ATA_COUNT,(uint8_t)(count>255u?255u:count));
        outb(ATA_LBA0,(uint8_t)lba);
        outb(ATA_LBA1,(uint8_t)(lba>>8));
        outb(ATA_LBA2,(uint8_t)(lba>>16));
        outb(ATA_DRIVE,(uint8_t)(0xe0u|((selected_drive&1u)<<4)|((lba>>24)&0x0fu)));
        delay400();
        outb(ATA_COMMAND,command);
    }
    return 0;
}

static int transfer(uint64_t lba,uint32_t count,void *buffer,int write){
    if(!buffer||!count)return -1;
    if(selected_is_ahci)
        return write?yn_ahci_write(selected_ahci_slot,lba,count,buffer)
                    :yn_ahci_read(selected_ahci_slot,lba,count,buffer);
    uint16_t *words=(uint16_t*)buffer;
    while(count){
        uint16_t batch=(uint16_t)(count>65535u?65535u:count);
        if(!lba48_supported&&batch>255u)batch=255u;
        if(select_lba(lba,batch,write?0x30u:0x20u)!=0)return -1;
        for(uint32_t s=0;s<batch;s++){
            if(wait_drq()!=0)return -1;
            for(unsigned w=0;w<256u;w++){
                if(write)outw(ATA_DATA,*words++);
                else *words++=inw(ATA_DATA);
            }
        }
        if(write){outb(ATA_COMMAND,lba48_supported?0xeau:0xe7u);if(wait_done()!=0)return -1;}
        else if(wait_done()!=0)return -1;
        lba+=batch;count-=batch;
    }
    return 0;
}
int yn_ata64_read(uint64_t lba,uint32_t count,void *buffer){return transfer(lba,count,buffer,0);}
int yn_ata64_write(uint64_t lba,uint32_t count,const void *buffer){return transfer(lba,count,(void*)buffer,1);}
int yn_ata64_using_ahci(void){return selected_is_ahci;}
