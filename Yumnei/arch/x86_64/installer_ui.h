#ifndef YUMNEI_INSTALLER_UI_H
#define YUMNEI_INSTALLER_UI_H
#include <stdint.h>
#include "../../kernel/drivers/keyboard.h"
#include "disk_detect64.h"
#include "mbr64.h"

/* The final INSTALL confirmation authorizes replacing the selected disk with
   the verified, prebuilt Limine/MBR image. */
/* Text-mode theme in the style of a graphical installer. Attributes are
   (background << 4) | foreground, using palette slots 0-5 set below. */
#define YI_WINDOW 0x04u  /* cream on plum */
#define YI_TITLE  0x03u  /* gold on plum */
#define YI_WARN   0x05u  /* red on plum */
#define YI_BUTTON 0x14u  /* idle button */
#define YI_FOCUS  0x23u  /* focused button */
static inline void yi_out(uint16_t port,uint8_t value){__asm__ volatile("outb %0,%1"::"a"(value),"Nd"(port));}
static void yi_palette(void){
    static const uint8_t colors[6][3]={{9,1,5},{23,7,10},{37,6,14},{63,54,37},{62,59,55},{52,19,12}};
    for(unsigned i=0;i<6;i++){yi_out(0x3c8,(uint8_t)i);for(unsigned j=0;j<3;j++)yi_out(0x3c9,colors[i][j]);}
    yi_out(0x3d4,0x0a);yi_out(0x3d5,0x20); /* hide the hardware cursor */
}
static volatile uint16_t *const yi_vga = (volatile uint16_t *)0xb8000;
static char yi_confirm_input[8];
static unsigned yi_confirm_length;
static const char *yi_result_text="";
static int yi_success;

static void yi_put(unsigned x,unsigned y,uint8_t c,uint8_t color){
    if(x<80u&&y<25u)yi_vga[y*80u+x]=(uint16_t)c|((uint16_t)color<<8);
}
static unsigned yi_length(const char *s){unsigned n=0;while(s[n])n++;return n;}
static void yi_text(unsigned x,unsigned y,const char *s,uint8_t color){
    while(*s)yi_put(x++,y,(uint8_t)*s++,color);
}
static void yi_center(unsigned y,const char *s,uint8_t color){
    unsigned n=yi_length(s);yi_text(n<80u?(80u-n)/2u:0u,y,s,color);
}
static void yi_button(unsigned y,const char *label,int focused){
    uint8_t color=focused?YI_FOCUS:YI_BUTTON;
    for(unsigned x=22;x<58;x++)yi_put(x,y,' ',color);
    if(focused){yi_put(22,y,0xdd,color);yi_put(57,y,0xde,color);yi_put(25,y,0x10,color);}
    yi_center(y,label,color);
}
static void yi_window(unsigned step){
    for(unsigned i=0;i<2000u;i++)yi_vga[i]=(uint16_t)' '|((uint16_t)YI_WINDOW<<8);
    for(unsigned x=9;x<71;x++){yi_put(x,2,0xc4,YI_TITLE);yi_put(x,22,0xc4,YI_TITLE);}
    for(unsigned y=3;y<22;y++){yi_put(8,y,0xb3,YI_TITLE);yi_put(71,y,0xb3,YI_TITLE);}
    yi_put(8,2,0xda,YI_TITLE);yi_put(71,2,0xbf,YI_TITLE);
    yi_put(8,22,0xc0,YI_TITLE);yi_put(71,22,0xd9,YI_TITLE);
    yi_center(4,"Y U M N E I",YI_TITLE);
    for(unsigned i=0;i<4u;i++)yi_put(37u+i*2u,20,i==step?0x07:0xfa,i==step?YI_TITLE:YI_WINDOW);
}
static void yi_size(unsigned x,unsigned y,uint64_t mib,uint8_t color){
    char reverse[21];unsigned n=0;
    do{reverse[n++]=(char)('0'+mib%10u);mib/=10u;}while(mib&&n<sizeof(reverse));
    while(n)yi_put(x++,y,(uint8_t)reverse[--n],color);
    yi_text(x,y," MiB",color);
}
static void yi_screen(unsigned page,unsigned choice,const struct yn_detected_disk *disks,
                      unsigned disk_count,unsigned selected,const uint8_t *image,uint32_t image_size){
    yi_window(page==0?0u:page==1?1u:page<4?2u:3u);
    if(page==0){
        yi_center(8,"Welcome to Yumnei 2.1",YI_WINDOW);
        yi_center(9,"Let's get your system set up.",YI_WINDOW);
        yi_button(13,"Start installation",choice==0);
        yi_button(15,"Exit preview",choice==1);
    }else if(page==1){
        yi_center(7,"Choose a disk to install to:",YI_WINDOW);
        if(!disk_count){
            yi_center(11,"No supported ATA / IDE disks detected.",YI_WARN);
        }else for(unsigned i=0;i<disk_count;i++){
            unsigned row=9u+i*2u;
            uint8_t color=i==choice?YI_FOCUS:YI_BUTTON;
            for(unsigned x=12;x<68;x++)yi_put(x,row,' ',color);
            if(i==choice)yi_put(13,row,0x10,color);
            yi_text(15,row,disks[i].model[0]?disks[i].model:"ATA disk",color);
            yi_size(56,row,disks[i].sectors/2048u,color);
        }
        yi_center(18,"Nothing has been written to any disk yet.",YI_WINDOW);
    }else if(page==2&&selected<disk_count){
        yi_center(7,"Install to this disk?",YI_WINDOW);
        yi_center(9,disks[selected].model[0]?disks[selected].model:"ATA disk",YI_TITLE);
        yi_text(28,11,"Disk size:",YI_WINDOW);yi_size(40,11,disks[selected].sectors/2048u,YI_WINDOW);
        yi_text(28,12,"Image size:",YI_WINDOW);yi_size(40,12,image_size/1048576u,YI_WINDOW);
        if(!image)yi_center(15,"Install image missing. Rebuild the installer ISO.",YI_WARN);
        else if(disks[selected].channel||disks[selected].drive)
            yi_center(15,"Yumnei can only boot from the primary-master disk.",YI_WARN);
        else{
            yi_center(14,"Existing data on this disk will be overwritten.",YI_WARN);
            yi_button(17,"Next",1);
        }
    }else if(page==3&&selected<disk_count){
        yi_center(7,"This will erase the disk",YI_WARN);
        yi_center(9,disks[selected].model[0]?disks[selected].model:"ATA disk",YI_TITLE);
        yi_center(11,"All partitions and files on it will be lost.",YI_WINDOW);
        yi_center(13,"Type INSTALL and press Enter:",YI_WINDOW);
        for(unsigned x=31;x<49;x++)yi_put(x,15,' ',YI_BUTTON);
        for(unsigned i=0;i<yi_confirm_length;i++)yi_put(36u+i,15,(uint8_t)yi_confirm_input[i],YI_BUTTON);
        if(yi_confirm_length<7u)yi_put(36u+yi_confirm_length,15,'_',YI_BUTTON);
    }else if(page==4){
        yi_center(8,yi_success?"Installation complete":"Installation failed",yi_success?YI_TITLE:YI_WARN);
        yi_center(11,yi_result_text,YI_WINDOW);
        yi_center(14,yi_success?"Power off, remove the ISO, then start from the disk.":"Press Esc to go back.",YI_WINDOW);
    }else if(page==5){
        yi_center(8,"Installing Yumnei",YI_TITLE);
        yi_center(17,"Do not turn off the computer.",YI_WINDOW);
    }
    if(page<4)yi_center(23,"Up/Down: Select    Enter: Continue    Esc: Back",YI_WINDOW);
}

static void yn_installer_ui(const uint8_t *image,uint32_t image_size){
    struct yn_detected_disk disks[YN_DISK_MAX];
    unsigned disk_count=yn_disk_detect(disks),page=0,choice=0,selected=0;
    yi_confirm_length=0;yi_confirm_input[0]=0;yi_success=0;
    yi_palette();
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
                yi_screen(5,0,disks,disk_count,selected,image,image_size);
                int result=yn_mbr_install_image(disks[selected].channel,disks[selected].drive,image,image_size);
                yi_success=(result==YN_MBR_OK);
                switch(result){
                    case YN_MBR_OK: yi_result_text="Yumnei was copied and every write verified.";break;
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
