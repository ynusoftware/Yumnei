#ifndef YUMNEI_INSTALLER_UI_H
#define YUMNEI_INSTALLER_UI_H
#include <stdint.h>
#include "../../kernel/drivers/keyboard.h"

/* Read-only VGA installer preview. No disk writes are performed. */
static volatile uint16_t *const yi_vga = (volatile uint16_t *)0xb8000;
static void yi_line(unsigned y,const char *s,uint8_t color){
    unsigned x=0; while(s[x] && x<80){yi_vga[y*80+x]=(uint16_t)(uint8_t)s[x]|((uint16_t)color<<8);x++;}
}
static void yi_screen(unsigned page,unsigned choice){
    for(unsigned i=0;i<2000;i++) yi_vga[i]=(uint16_t)' '|0x1f00;
    yi_line(2,"                    YUMNEI 2.1  /  SYSTEM INSTALLER",0x1f);
    yi_line(3,"                    YNU SYSTEMS  -  x86_64",0x1b);
    if(page==0){
        yi_line(7,"                    Welcome to Yumnei",0x1f);
        yi_line(10,choice==0?"                  > Start installation":"                    Start installation",choice==0?0x3f:0x1f);
        yi_line(12,choice==1?"                  > Exit preview":"                    Exit preview",choice==1?0x3f:0x1f);
    }else{
        yi_line(7,"                    Select installation disk",0x1f);
        yi_line(10,"                    Disk detection is not implemented yet.",0x1e);
        yi_line(12,"                    No disks will be modified.",0x1f);
        yi_line(15,"                  > Back",0x3f);
    }
    yi_line(22,"          Up/Down: Select   Enter: Confirm   Esc: Back",0x1b);
}
static void yn_installer_ui(void){
    unsigned page=0,choice=0;yi_screen(page,choice);
    for(;;){
        int k=keyboard_poll_key();
        if(k<0){__asm__ volatile("pause");continue;}
        if(k==27){page=0;choice=0;}
        else if(page==0&&(k==KEY_UP||k==KEY_DOWN))choice^=1u;
        else if(k=='\n'||k=='\r'){
            if(page==0&&choice==0){page=1;choice=0;}
            else if(page==1){page=0;choice=0;}
            else {yi_screen(0,1);continue;}
        }else continue;
        yi_screen(page,choice);
    }
}
#endif
