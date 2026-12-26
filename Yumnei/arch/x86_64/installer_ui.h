#ifndef YUMNEI_INSTALLER_UI_H
#define YUMNEI_INSTALLER_UI_H
#include <stdint.h>
#include "../../kernel/drivers/keyboard.h"
#include "disk_detect64.h"
#include "mbr64.h"

/* The final INSTALL confirmation authorizes replacing the selected disk's
   first image-sized region, installing Limine, and creating its MBR partition. */
static volatile uint16_t *const yi_vga = (volatile uint16_t *)0xb8000;
static char yi_confirm_input[8];
static unsigned yi_confirm_length;
static const char *yi_result_text="";

static void yi_line(unsigned y,const char *s,uint8_t color){
    unsigned x=0;
    while(s[x] && x<80){yi_vga[y*80+x]=(uint16_t)(uint8_t)s[x]|((uint16_t)color<<8);x++;}
}
static void yi_number(char *out,uint64_t value){
    char reverse[21];unsigned n=0;
    if(!value){out[0]='0';out[1]=0;return;}
    while(value&&n<sizeof(reverse)){reverse[n++]=(char)('0'+value%10u);value/=10u;}
    unsigned i=0;while(n)out[i++]=reverse[--n];out[i]=0;
}
static void yi_screen(unsigned page,unsigned choice,const struct yn_detected_disk *disks,
                      unsigned disk_count,unsigned selected,const uint8_t *image,uint32_t image_size){
    for(unsigned i=0;i<2000;i++)yi_vga[i]=(uint16_t)' '|0x1f00;
    yi_line(2,"                    YUMNEI 2.1  /  SYSTEM INSTALLER",0x1f);
    yi_line(3,"                    YNU SYSTEMS  -  x86_64",0x1b);
    if(page==0){
        yi_line(7,"                    Welcome to Yumnei",0x1f);
        yi_line(10,choice==0?"                  > Start installation":"                    Start installation",choice==0?0x3f:0x1f);
        yi_line(12,choice==1?"                  > Exit preview":"                    Exit preview",choice==1?0x3f:0x1f);
    }else if(page==1){
        yi_line(7,"                    Select installation disk",0x1f);
        yi_line(8,"                    Detected legacy ATA / IDE devices:",0x1b);
        if(!disk_count){
            yi_line(11,"                    No supported ATA disks detected.",0x1e);
            yi_line(13,"                    This build probes legacy IDE channels only.",0x1f);
        }else{
            for(unsigned i=0;i<disk_count;i++){
                unsigned row=9u+i*3u;
                yi_line(row,(i==choice?"                  > ":"                    "),i==choice?0x3f:0x1f);
                yi_line(row+1u,disks[i].model[0]?disks[i].model:"ATA disk (model unavailable)",i==choice?0x3f:0x1f);
                char capacity[24];yi_number(capacity,disks[i].sectors/2048u);
                char detail[64]="                    Capacity: ";unsigned p=30u;
                for(unsigned j=0;capacity[j];j++)detail[p++]=capacity[j];
                const char *suffix=" MiB";
                for(unsigned j=0;suffix[j];j++)detail[p++]=suffix[j];
                detail[p]=0;yi_line(row+2u,detail,0x2f);
            }
        }
        yi_line(21,"                    Read-only scan; no disk writes yet.",0x1e);
    }else if(page==2&&selected<disk_count){
        yi_line(7,"                    Confirm installation target",0x1f);
        yi_line(9,disks[selected].model[0]?disks[selected].model:"ATA disk (model unavailable)",0x3f);
        char capacity[24];yi_number(capacity,disks[selected].sectors/2048u);
        char detail[64]="                    Disk capacity: ";unsigned p=35u;
        for(unsigned j=0;capacity[j];j++)detail[p++]=capacity[j];
        const char *suffix=" MiB";for(unsigned j=0;suffix[j];j++)detail[p++]=suffix[j];
        detail[p]=0;yi_line(11,detail,0x2f);
        if(image&&disks[selected].channel==0u&&disks[selected].drive==0u){
            yi_line(13,"                    Install image: validated Limine + ext2 disk image.",0x2f);
            char size[24];yi_number(size,image_size/1048576u);
            char image_line[64]="                    Image size: ";p=32u;
            for(unsigned j=0;size[j];j++)image_line[p++]=size[j];
            const char *mib=" MiB";for(unsigned j=0;mib[j];j++)image_line[p++]=mib[j];
            image_line[p]=0;yi_line(14,image_line,0x2f);
            yi_line(16,"                    The initial ext2 filesystem is about 63 MiB.",0x1e);
            yi_line(17,"                    The MBR partition will span the selected disk.",0x1e);
            yi_line(19,"                    Existing data on this disk will be overwritten.",0x4f);
        }else if(image){
            yi_line(13,"                    This kernel currently boots rootfs from primary-master.",0x1e);
            yi_line(15,"                    Select the primary-master disk to install a bootable system.",0x4f);
        }else{
            yi_line(13,"                    ERROR: install image missing or invalid.",0x4f);
            yi_line(15,"                    Rebuild the installer ISO with its image module.",0x1e);
        }
    }else if(page==3&&selected<disk_count){
        yi_line(6,"                    !!! FINAL DISK-WIPE CONFIRMATION !!!",0x4f);
        yi_line(9,disks[selected].model[0]?disks[selected].model:"ATA disk",0x4f);
        yi_line(11,"                    This installs Yumnei to the selected disk.",0x1e);
        yi_line(12,"                    Existing partitions and files will be lost.",0x4f);
        yi_line(14,"                    Type INSTALL exactly, then press Enter:",0x3f);
        char typed[32]="                    ";unsigned p=20u;
        for(unsigned i=0;i<yi_confirm_length;i++)typed[p++]=yi_confirm_input[i];
        typed[p]=0;yi_line(17,typed,0x3f);
    }else if(page==4){
        yi_line(8,"                    Yumnei installation result",0x1f);
        yi_line(12,yi_result_text,0x3f);
        yi_line(15,"                    BIOS/Legacy Limine boot is installed.",0x1b);
        yi_line(17,"                    Test first in a disposable VM disk.",0x1e);
    }
    yi_line(23,"          Up/Down: Select   Enter: Confirm   Esc: Back",0x1b);
}

static void yn_installer_ui(const uint8_t *image,uint32_t image_size){
    struct yn_detected_disk disks[YN_DISK_MAX];
    unsigned disk_count=yn_disk_detect(disks),page=0,choice=0,selected=0;
    yi_confirm_length=0;yi_confirm_input[0]=0;
    yi_screen(page,choice,disks,disk_count,selected,image,image_size);
    for(;;){
        int k=keyboard_poll_key();
        if(k<0){__asm__ volatile("pause");continue;}
        if(k==27){
            if(page==4){page=1;choice=selected;}
            else if(page==3){page=2;yi_confirm_length=0;yi_confirm_input[0]=0;}
            else if(page==2){page=1;choice=selected;}
            else{page=0;choice=0;}
        }else if(page==0&&(k==KEY_UP||k==KEY_DOWN)){
            choice^=1u;
        }else if(page==1&&(k==KEY_UP||k==KEY_DOWN)&&disk_count){
            if(k==KEY_UP)choice=choice?choice-1u:disk_count-1u;
            else choice=(choice+1u)%disk_count;
        }else if(page==3&&(k==8||k==127)){
            if(yi_confirm_length)yi_confirm_input[--yi_confirm_length]=0;
        }else if(page==3&&(k=='\n'||k=='\r')){
            if(yi_confirm_length==7u&&yi_confirm_input[0]=='I'&&yi_confirm_input[1]=='N'&&
               yi_confirm_input[2]=='S'&&yi_confirm_input[3]=='T'&&yi_confirm_input[4]=='A'&&
               yi_confirm_input[5]=='L'&&yi_confirm_input[6]=='L'){
                int result=yn_mbr_install_image(disks[selected].channel,disks[selected].drive,image,image_size);
                switch(result){
                    case YN_MBR_OK: yi_result_text="SUCCESS: Yumnei copied and disk writes verified.";break;
                    case YN_MBR_ERR_DEVICE: yi_result_text="FAILED: selected ATA device could not initialize.";break;
                    case YN_MBR_ERR_CAPACITY: yi_result_text="FAILED: target disk is too small or unsupported.";break;
                    case YN_MBR_ERR_READ: yi_result_text="REFUSED: disk metadata could not be read safely.";break;
                    case YN_MBR_ERR_GPT: yi_result_text="REFUSED: GPT disk detected; no install was started.";break;
                    case YN_MBR_ERR_IMAGE: yi_result_text="FAILED: install image failed validation.";break;
                    case YN_MBR_ERR_WRITE: yi_result_text="FAILED: disk write error; inspect disk before reuse.";break;
                    default: yi_result_text="FAILED: read-back verification failed; inspect disk.";break;
                }
                page=4;
            }else{yi_confirm_length=0;yi_confirm_input[0]=0;}
        }else if(page==3&&yi_confirm_length<7u&&k>=32&&k<127){
            char c=(char)k;if(c>='a'&&c<='z')c=(char)(c-'a'+'A');
            yi_confirm_input[yi_confirm_length++]=c;yi_confirm_input[yi_confirm_length]=0;
        }else if(k=='\n'||k=='\r'){
            if(page==0&&choice==0){page=1;choice=0;}
            else if(page==1&&disk_count){selected=choice;page=2;}
            else if(page==2&&image&&disks[selected].channel==0u&&disks[selected].drive==0u){page=3;yi_confirm_length=0;yi_confirm_input[0]=0;}
            else if(page==0&&choice==1){page=0;choice=1;}
        }else continue;
        yi_screen(page,choice,disks,disk_count,selected,image,image_size);
    }
}
#endif
