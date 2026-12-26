#ifndef YUMNEI_INSTALLER_UI_H
#define YUMNEI_INSTALLER_UI_H
#include <stdint.h>
#include "../../kernel/drivers/keyboard.h"
#include "disk_detect64.h"
#include "mbr64.h"

/* Installer UI. Disk writes are gated by an explicit ERASE confirmation. */
static volatile uint16_t *const yi_vga = (volatile uint16_t *)0xb8000;
static char yi_erase_input[6];
static unsigned yi_erase_length;
static const char *yi_result_text="";

static void yi_line(unsigned y,const char *s,uint8_t color){
    unsigned x=0;
    while(s[x] && x<80){
        yi_vga[y*80+x]=(uint16_t)(uint8_t)s[x]|((uint16_t)color<<8);
        x++;
    }
}

static void yi_number(char *out,uint64_t value){
    char reverse[21];
    unsigned n=0;
    if(!value){out[0]='0';out[1]=0;return;}
    while(value&&n<sizeof(reverse)){
        reverse[n++]=(char)('0'+value%10u);
        value/=10u;
    }
    unsigned i=0;
    while(n)out[i++]=reverse[--n];
    out[i]=0;
}

static void yi_screen(unsigned page,unsigned choice,
                      const struct yn_detected_disk *disks,
                      unsigned disk_count,unsigned selected){
    for(unsigned i=0;i<2000;i++) yi_vga[i]=(uint16_t)' '|0x1f00;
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
                char capacity[16];
                yi_number(capacity,disks[i].sectors/2048u);
                char detail[64]="                    ";
                unsigned p=20u;
                const char *prefix="Capacity: ";
                for(unsigned j=0;prefix[j];j++)detail[p++]=prefix[j];
                for(unsigned j=0;capacity[j];j++)detail[p++]=capacity[j];
                const char *suffix=disks[i].lba48?" MiB  LBA48":" MiB  LBA28";
                for(unsigned j=0;suffix[j];j++)detail[p++]=suffix[j];
                detail[p]=0;
                yi_line(row+2u,detail,disks[i].lba48?0x2f:0x1b);
            }
        }
        yi_line(21,"                    Read-only scan until you confirm ERASE.",0x1e);
    }else if(page==2&&selected<disk_count){
        yi_line(7,"                    Disk selected",0x1f);
        yi_line(10,disks[selected].model[0]?disks[selected].model:"ATA disk (model unavailable)",0x3f);
        char capacity[16];
        yi_number(capacity,disks[selected].sectors/2048u);
        char detail[48]="                    Capacity: ";
        unsigned p=30u;
        for(unsigned j=0;capacity[j];j++)detail[p++]=capacity[j];
        const char *suffix=disks[selected].lba48?" MiB  LBA48":" MiB  LBA28";
        for(unsigned j=0;suffix[j];j++)detail[p++]=suffix[j];
        detail[p]=0;
        yi_line(12,detail,disks[selected].lba48?0x2f:0x1b);
        yi_line(15,"                    Next: create one MBR Linux partition.",0x1f);
        yi_line(16,"                    Existing partition entries will be replaced.",0x1e);
        yi_line(17,"                    Filesystem contents are not formatted here.",0x1e);
    }else if(page==3&&selected<disk_count){
        yi_line(6,"                    !!! DESTRUCTIVE DISK OPERATION !!!",0x4f);
        yi_line(9,disks[selected].model[0]?disks[selected].model:"ATA disk",0x4f);
        yi_line(11,"                    This replaces the disk's MBR partition table.",0x1e);
        yi_line(12,"                    Existing partitions may become inaccessible.",0x1e);
        yi_line(14,"                    GPT disks are detected and will be refused.",0x1f);
        yi_line(16,"                    Type ERASE exactly, then press Enter:",0x3f);
        char typed[32]="                    ";
        unsigned p=20u;
        for(unsigned i=0;i<yi_erase_length;i++)typed[p++]=yi_erase_input[i];
        typed[p]=0;
        yi_line(18,typed,0x3f);
    }else if(page==4){
        yi_line(8,"                    MBR partitioning result",0x1f);
        yi_line(12,yi_result_text,0x3f);
        yi_line(15,"                    No filesystem formatting or OS copy yet.",0x1e);
    }

    yi_line(23,"          Up/Down: Select   Enter: Confirm   Esc: Back",0x1b);
}

static void yn_installer_ui(void){
    struct yn_detected_disk disks[YN_DISK_MAX];
    unsigned disk_count=yn_disk_detect(disks);
    unsigned page=0,choice=0,selected=0;
    yi_erase_length=0;yi_erase_input[0]=0;
    yi_screen(page,choice,disks,disk_count,selected);

    for(;;){
        int k=keyboard_poll_key();
        if(k<0){__asm__ volatile("pause");continue;}

        if(k==27){
            if(page==4){page=1;choice=selected;}
            else if(page==3){page=2;yi_erase_length=0;yi_erase_input[0]=0;}
            else if(page==2){page=1;choice=selected;}
            else {page=0;choice=0;}
        }else if(page==0&&(k==KEY_UP||k==KEY_DOWN)){
            choice^=1u;
        }else if(page==1&&(k==KEY_UP||k==KEY_DOWN)&&disk_count){
            if(k==KEY_UP)choice=choice?choice-1u:disk_count-1u;
            else choice=(choice+1u)%disk_count;
        }else if(page==3&&(k==8||k==127)){
            if(yi_erase_length){yi_erase_input[--yi_erase_length]=0;}
        }else if(page==3&&k=='\n'||page==3&&k=='\r'){
            if(yi_erase_length==5u&&yi_erase_input[0]=='E'&&yi_erase_input[1]=='R'&&
               yi_erase_input[2]=='A'&&yi_erase_input[3]=='S'&&yi_erase_input[4]=='E'){
                int result=yn_mbr_create_single_partition(disks[selected].channel,disks[selected].drive);
                switch(result){
                    case YN_MBR_OK: yi_result_text="Success: one active MBR type 0x83 partition created.";break;
                    case YN_MBR_ERR_DEVICE: yi_result_text="Failed: selected ATA device could not initialize.";break;
                    case YN_MBR_ERR_CAPACITY: yi_result_text="Failed: disk is too small or outside supported MBR range.";break;
                    case YN_MBR_ERR_READ: yi_result_text="Failed: could not safely read disk metadata; no write attempted.";break;
                    case YN_MBR_ERR_GPT: yi_result_text="Refused: GPT metadata detected; disk was not changed.";break;
                    case YN_MBR_ERR_WRITE: yi_result_text="Write failed. Disk state may need inspection.";break;
                    default: yi_result_text="Verification failed after write. Inspect disk before proceeding.";break;
                }
                page=4;
            }else{
                yi_erase_length=0;yi_erase_input[0]=0;
            }
        }else if(page==3&&yi_erase_length<5u&&k>=32&&k<127){
            char c=(char)k;
            if(c>='a'&&c<='z')c=(char)(c-'a'+'A');
            yi_erase_input[yi_erase_length++]=c;
            yi_erase_input[yi_erase_length]=0;
        }else if(k=='\n'||k=='\r'){
            if(page==0&&choice==0){page=1;choice=0;}
            else if(page==1&&disk_count){selected=choice;page=2;}
            else if(page==2){page=3;yi_erase_length=0;yi_erase_input[0]=0;}
            else if(page==0&&choice==1){page=0;choice=1;}
        }else{
            continue;
        }
        yi_screen(page,choice,disks,disk_count,selected);
    }
}
#endif
