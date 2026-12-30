#ifndef YUMNEI_INSTALLER_UI_H
#define YUMNEI_INSTALLER_UI_H
#include <stdint.h>
#include "../../kernel/drivers/keyboard.h"
#include "disk_detect64.h"
#include "mbr64.h"

#define YI_BODY 0x7fu
#define YI_TITLE 0x2fu
#define YI_WARN 0x4fu
#define YI_BUTTON 0x1fu
#define YI_FOCUS 0x2fu
#define YI_GREEN 0x3fu

static inline void yi_out(uint16_t port,uint8_t value){__asm__ volatile("outb %0,%1"::"a"(value),"Nd"(port));}
static void yi_palette(void){
    /* Purple theme: {DAC index, red, green, blue}, 6 bits per channel. */
    static const uint8_t colors[][4]={{0,0,0,0},{1,20,12,32},{2,38,16,55},{3,6,36,16},
                                      {4,45,8,12},{7,8,4,14},{15,63,63,63}};
    for(unsigned i=0;i<sizeof(colors)/sizeof(colors[0]);i++){
        yi_out(0x3c8,colors[i][0]);
        for(unsigned j=1;j<4;j++)yi_out(0x3c9,colors[i][j]);
    }
    yi_out(0x3d4,0x0a);yi_out(0x3d5,0x20);
}
static volatile uint16_t *const yi_vga=(volatile uint16_t *)0xb8000;
static char yi_confirm_input[8];
static unsigned yi_confirm_length;
static const char *yi_result_text="";
static int yi_success;
static unsigned yi_return_page;

static void yi_put(unsigned x,unsigned y,uint8_t c,uint8_t color){
    if(x<80u&&y<25u)yi_vga[y*80u+x]=(uint16_t)c|((uint16_t)color<<8);
}
static unsigned yi_length(const char *s){unsigned n=0;while(s[n])n++;return n;}
static void yi_text(unsigned x,unsigned y,const char *s,uint8_t color){
    while(*s&&x<80u)yi_put(x++,y,(uint8_t)*s++,color);
}
static void yi_center(unsigned y,const char *s,uint8_t color){
    unsigned n=yi_length(s);yi_text(n<80u?(80u-n)/2u:0u,y,s,color);
}
static void yi_button(unsigned y,const char *label,int focused){
    uint8_t color=focused?YI_FOCUS:YI_BUTTON;
    for(unsigned x=22;x<58;x++)yi_put(x,y,' ',color);
    if(focused){yi_put(22,y,0xdd,color);yi_put(57,y,0xde,color);}
    yi_center(y,label,color);
}
static void yi_window(unsigned step){
    for(unsigned i=0;i<2000u;i++)yi_vga[i]=(uint16_t)' '|((uint16_t)YI_BODY<<8);
    for(unsigned x=8;x<72;x++){yi_put(x,2,0xc4,YI_TITLE);yi_put(x,22,0xc4,YI_TITLE);}
    for(unsigned y=3;y<22;y++){yi_put(8,y,0xb3,YI_TITLE);yi_put(71,y,0xb3,YI_TITLE);}
    yi_put(8,2,0xda,YI_TITLE);yi_put(71,2,0xbf,YI_TITLE);
    yi_put(8,22,0xc0,YI_TITLE);yi_put(71,22,0xd9,YI_TITLE);
    for(unsigned x=9;x<71;x++)yi_put(x,3,' ',YI_TITLE);
    yi_text(11,3,"YUMNEI SETUP",YI_TITLE);
    yi_text(57,3,"v2.1",YI_TITLE);
    for(unsigned i=0;i<4u;i++)yi_put(35u+i*2u,20,i==step?0x07:0xfa,i==step?YI_TITLE:YI_BODY);
}
static void yi_size(unsigned x,unsigned y,uint64_t mib,uint8_t color){
    char reverse[21];unsigned n=0;
    do{reverse[n++]=(char)('0'+mib%10u);mib/=10u;}while(mib&&n<sizeof(reverse));
    while(n)yi_put(x++,y,(uint8_t)reverse[--n],color);
    yi_text(x,y," MiB",color);
}
static unsigned yi_image_partition(const uint8_t *image,uint32_t image_size,uint8_t type,
                                   uint32_t *start,uint32_t *sectors){
    if(!image||image_size<512u||image[510]!=0x55u||image[511]!=0xaau)return 0;
    for(unsigned i=0;i<YN_MBR_PARTITIONS;i++){
        const uint8_t *entry=image+446u+i*16u;
        if(entry[4]==type){
            *start=yn_mbr_get32(entry+8u);*sectors=yn_mbr_get32(entry+12u);
            return *sectors!=0&&(uint64_t)*start+*sectors<=image_size/512u;
        }
    }
    return 0;
}
static void yi_partition_line(unsigned index,unsigned y,int focused,
                              const struct yn_mbr_partition *part,int table_ok,
                              unsigned root,unsigned boot){
    uint8_t color=focused?YI_FOCUS:YI_BUTTON;
    for(unsigned x=11;x<69;x++)yi_put(x,y,' ',color);
    if(!table_ok){yi_text(14,y,"Partition table unavailable",YI_WARN);return;}
    if(!part->type){yi_text(14,y,"[empty]",color);return;}
    yi_put(13,y,(uint8_t)('1'+index),color);
    yi_text(15,y,part->type==YN_MBR_PARTITION_TYPE?"Linux ext2":
            part->type==YN_MBR_FAT16_TYPE?"FAT16 boot":"Other partition",color);
    yi_size(48,y,(uint64_t)part->sectors/2048u,color);
    if(index==root)yi_text(62,y,"ROOT",YI_GREEN);
    else if(index==boot)yi_text(62,y,"BOOT",YI_GREEN);
}
static void yi_screen(unsigned page,unsigned choice,const struct yn_detected_disk *disks,
                      unsigned disk_count,unsigned selected,int image_available,
                      const struct yn_mbr_partition *parts,int table_ok,unsigned root,
                      unsigned boot,unsigned confirm_action){
    yi_window(page==0?0u:page==1?1u:page==4?2u:3u);
    if(page==0){
        yi_center(8,"Welcome to Yumnei Setup",YI_TITLE);
        yi_center(10,"A modern console with a classic setup wizard.",YI_BODY);
        yi_button(14,"Start installation",choice==0);
    }else if(page==1){
        yi_center(7,"Choose a disk to install to",YI_TITLE);
        if(!disk_count)yi_center(11,"No supported ATA / IDE disks detected.",YI_WARN);
        else for(unsigned i=0;i<disk_count;i++){
            unsigned row=9u+i*2u;
            uint8_t color=i==choice?YI_FOCUS:YI_BUTTON;
            for(unsigned x=12;x<68;x++)yi_put(x,row,' ',color);
            if(i==choice)yi_put(13,row,0x10,color);
            yi_text(15,row,disks[i].model[0]?disks[i].model:"ATA disk",color);
            yi_size(54,row,disks[i].sectors/2048u,color);
        }
        yi_center(18,"No disk changes are made on this screen.",YI_BODY);
    }else if(page==2){
        yi_center(7,"Choose an installation method",YI_TITLE);
        yi_button(11,"Erase the whole disk and install",choice==0);
        yi_button(14,"Manage partitions and install",choice==1);
        if(!image_available)yi_center(18,"Installer image missing; installation is unavailable.",YI_WARN);
        else if(selected>=disk_count||disks[selected].channel||disks[selected].drive)
            yi_center(18,"Select the primary-master disk for Limine boot.",YI_WARN);
        else yi_center(18,"Partition mode can preserve other partitions.",YI_BODY);
    }else if(page==3&&selected<disk_count){
        yi_center(7,"Erase the entire disk?",YI_WARN);
        yi_center(9,disks[selected].model[0]?disks[selected].model:"ATA disk",YI_TITLE);
        yi_center(11,"All partitions and files on this disk will be lost.",YI_BODY);
        yi_center(13,"Type INSTALL and press Enter:",YI_BODY);
        for(unsigned x=31;x<49;x++)yi_put(x,15,' ',YI_BUTTON);
        for(unsigned i=0;i<yi_confirm_length;i++)yi_put(36u+i,15,(uint8_t)yi_confirm_input[i],YI_BUTTON);
        if(yi_confirm_length<7u)yi_put(36u+yi_confirm_length,15,'_',YI_BUTTON);
    }else if(page==4&&selected<disk_count){
        yi_center(6,"Partition manager",YI_TITLE);
        for(unsigned i=0;i<YN_MBR_PARTITIONS;i++)
            yi_partition_line(i,8u+i,choice==i,&parts[i],table_ok,root,boot);
        static const char *actions[]={"Create Yumnei ext2 partition","Create FAT16 boot partition",
                                      "Delete highlighted partition","Use highlighted as ext2 root",
                                      "Use highlighted as FAT16 boot","Format + install Yumnei"};
        for(unsigned i=0;i<6u;i++)yi_button(13u+i,actions[i],choice==i+4u);
        if(root<YN_MBR_PARTITIONS&&boot<YN_MBR_PARTITIONS)
            yi_text(12,19,"ROOT and BOOT targets selected",YI_GREEN);
        else yi_text(12,19,"Select both ROOT and BOOT targets to install",YI_WARN);
        if(!table_ok)yi_center(18,"GPT or invalid MBR table is not supported.",YI_WARN);
    }else if(page==5){
        yi_center(8,yi_success?"Installation complete":"Operation failed",yi_success?YI_GREEN:YI_WARN);
        yi_center(11,yi_result_text,YI_BODY);
        yi_center(14,yi_success?"Power off, remove the ISO, then boot from disk.":"Press Esc to return.",YI_BODY);
    }else if(page==6){
        yi_center(8,"Installing Yumnei",YI_TITLE);
        yi_center(17,"Do not turn off the computer.",YI_BODY);
    }else if(page==7&&selected<disk_count){
        if(confirm_action==2u){
            yi_center(7,"Delete this partition entry?",YI_WARN);
            yi_center(10,"Partition data will remain but become inaccessible.",YI_BODY);
            yi_center(13,"Type DELETE and press Enter:",YI_BODY);
        }else{
            yi_center(7,confirm_action==0u?"This will erase the whole disk":"Format and install to selected partitions",YI_WARN);
            yi_center(10,confirm_action==0u?"All partitions and files will be lost.":
                      "The chosen ext2 and FAT16 partitions will be overwritten.",YI_BODY);
            yi_center(13,"Type INSTALL and press Enter:",YI_BODY);
        }
        for(unsigned x=31;x<49;x++)yi_put(x,15,' ',YI_BUTTON);
        for(unsigned i=0;i<yi_confirm_length;i++)yi_put(36u+i,15,(uint8_t)yi_confirm_input[i],YI_BUTTON);
        if(yi_confirm_length<7u)yi_put(36u+yi_confirm_length,15,'_',YI_BUTTON);
    }
    if(page<5)yi_center(23,"Up/Down: Select    Enter: Continue    Esc: Back",YI_BODY);
}
static void yi_result(int result,unsigned return_page){
    yi_success=result==YN_MBR_OK;yi_return_page=return_page;
    switch(result){
        case YN_MBR_OK:yi_result_text="Writes completed and read-back verification passed.";break;
        case YN_MBR_ERR_DEVICE:yi_result_text="ATA device could not initialize.";break;
        case YN_MBR_ERR_CAPACITY:yi_result_text="Disk capacity or free space is insufficient.";break;
        case YN_MBR_ERR_READ:yi_result_text="Disk metadata could not be read safely.";break;
        case YN_MBR_ERR_GPT:yi_result_text="GPT is unsupported; no partition change was made.";break;
        case YN_MBR_ERR_IMAGE:yi_result_text="Installer image is invalid or incomplete.";break;
        case YN_MBR_ERR_WRITE:yi_result_text="Disk write failed; inspect the disk before reuse.";break;
        case YN_MBR_ERR_PARTITION:yi_result_text="Partition type, size, overlap, or selection is invalid.";break;
        case YN_MBR_ERR_TABLE:yi_result_text="MBR is invalid or contains unsupported entries.";break;
        default:yi_result_text="Read-back verification failed; inspect the disk.";break;
    }
}

static void yn_installer_ui(const uint8_t *image,uint32_t image_size){
    struct yn_detected_disk disks[YN_DISK_MAX];
    struct yn_mbr_partition parts[YN_MBR_PARTITIONS]={{0}};
    unsigned disk_count=yn_disk_detect(disks),page=0,choice=0,selected=0;
    unsigned root=YN_MBR_PARTITIONS,boot=YN_MBR_PARTITIONS,part_choice=0,confirm_action=0;
    int table_ok=0;
    yi_confirm_length=0;yi_confirm_input[0]=0;yi_success=0;
    yi_palette();
    yi_screen(page,choice,disks,disk_count,selected,image!=NULL,parts,table_ok,root,boot,confirm_action);
    for(;;){
        int k=keyboard_poll_key();
        if(k<0){__asm__ volatile("pause");continue;}
        if(k==27){
            if(page==5){page=yi_return_page;choice=0;}
            else if(page==7){page=confirm_action==2u?4u:(confirm_action==1u?4u:2u);yi_confirm_length=0;yi_confirm_input[0]=0;}
            else if(page==4){page=2;choice=1;}
            else if(page==3){page=2;choice=0;yi_confirm_length=0;yi_confirm_input[0]=0;}
            else if(page==2){page=1;choice=selected;}
            else if(page==1){page=0;choice=0;}
        }else if((page==0||page==2)&&(k==KEY_UP||k==KEY_DOWN)){
            choice^=1u;
        }else if(page==1&&(k==KEY_UP||k==KEY_DOWN)&&disk_count){
            if(k==KEY_UP)choice=choice?choice-1u:disk_count-1u;
            else choice=(choice+1u)%disk_count;
        }else if(page==4&&(k==KEY_UP||k==KEY_DOWN)){
            choice=(choice+(k==KEY_DOWN?1u:9u))%10u;
        }else if(page==7&&(k==8||k==127)){
            if(yi_confirm_length)yi_confirm_input[--yi_confirm_length]=0;
        }else if(page==7&&(k=='\n'||k=='\r')){
            const char *expected=confirm_action==2u?"DELETE":"INSTALL";
            unsigned expected_length=confirm_action==2u?6u:7u;
            int matches=yi_confirm_length==expected_length;
            for(unsigned i=0;i<expected_length&&matches;i++)
                if(yi_confirm_input[i]!=expected[i])matches=0;
            if(matches){
                int result;
                if(confirm_action==2u){
                    result=yn_mbr_delete_partition(disks[selected].channel,disks[selected].drive,part_choice);
                    if(result==YN_MBR_OK){
                        if(root==part_choice)root=YN_MBR_PARTITIONS;
                        if(boot==part_choice)boot=YN_MBR_PARTITIONS;
                        result=yn_mbr_load(disks[selected].channel,disks[selected].drive,parts,
                                            &(uint64_t){0});
                        table_ok=result==YN_MBR_OK;
                    }
                    yi_result(result,4);
                }else if(confirm_action==0u){
                    yi_screen(6,0,disks,disk_count,selected,image!=NULL,parts,table_ok,root,boot,confirm_action);
                    result=yn_mbr_install_image(disks[selected].channel,disks[selected].drive,image,image_size);
                    yi_result(result,2);
                }else{
                    uint32_t root_start=parts[root].start,boot_start=parts[boot].start;
                    yi_screen(6,0,disks,disk_count,selected,image!=NULL,parts,table_ok,root,boot,confirm_action);
                    result=yn_mbr_install_partition(disks[selected].channel,disks[selected].drive,image,image_size,root,boot);
                    if(result==YN_MBR_OK){
                        result=yn_mbr_load(disks[selected].channel,disks[selected].drive,parts,
                                           &(uint64_t){0});
                        table_ok=result==YN_MBR_OK;
                        if(table_ok)for(unsigned i=0;i<YN_MBR_PARTITIONS;i++){
                            if(parts[i].start==root_start)root=i;
                            if(parts[i].start==boot_start)boot=i;
                        }
                    }
                    yi_result(result,4);
                }
                page=5;
            }else{yi_confirm_length=0;yi_confirm_input[0]=0;}
        }else if(page==7&&yi_confirm_length<7u&&k>=32&&k<127){
            char c=(char)k;if(c>='a'&&c<='z')c=(char)(c-'a'+'A');
            yi_confirm_input[yi_confirm_length++]=c;yi_confirm_input[yi_confirm_length]=0;
        }else if(k=='\n'||k=='\r'){
            if(page==0){page=1;choice=0;}
            else if(page==1&&disk_count){selected=choice;page=2;choice=0;}
            else if(page==2&&image&&disks[selected].channel==0u&&disks[selected].drive==0u){
                if(choice==0){confirm_action=0;page=7;}
                else{
                    page=4;choice=0;root=boot=YN_MBR_PARTITIONS;
                    table_ok=yn_mbr_load(disks[selected].channel,disks[selected].drive,parts,
                                         &(uint64_t){0})==YN_MBR_OK;
                    if(!table_ok)for(unsigned i=0;i<YN_MBR_PARTITIONS;i++)parts[i]=(struct yn_mbr_partition){0};
                }
                yi_confirm_length=0;yi_confirm_input[0]=0;
            }else if(page==4&&disks[selected].channel==0u&&disks[selected].drive==0u){
                if(choice<YN_MBR_PARTITIONS){part_choice=choice;}
                else if(choice==4u||choice==5u){
                    uint32_t start=0,source_start=0,source_sectors=0;
                    int valid=yi_image_partition(image,image_size,YN_MBR_PARTITION_TYPE,&source_start,&source_sectors);
                    int result=YN_MBR_ERR_IMAGE;
                    if(choice==4u&&valid)result=yn_mbr_create_root_partition(disks[selected].channel,disks[selected].drive,source_sectors,&start);
                    else if(choice==5u)result=yn_mbr_create_boot_partition(disks[selected].channel,disks[selected].drive,&start);
                    yi_result(result,4);
                    if(result==YN_MBR_OK){
                        result=yn_mbr_load(disks[selected].channel,disks[selected].drive,parts,
                                           &(uint64_t){0});
                        table_ok=result==YN_MBR_OK;
                        if(table_ok){
                            for(unsigned i=0;i<YN_MBR_PARTITIONS;i++){
                                if(parts[i].start==start){
                                    if(choice==4u)root=i;else boot=i;
                                    part_choice=i;
                                }
                            }
                        }else{
                            yi_result(result,4);
                            page=5;
                        }
                    }else page=5;
                }else if(choice==6u){
                    if(table_ok&&parts[part_choice].type){
                        confirm_action=2;page=7;yi_confirm_length=0;yi_confirm_input[0]=0;
                    }
                }else if(choice==7u){
                    if(table_ok&&parts[part_choice].type==YN_MBR_PARTITION_TYPE)root=part_choice;
                }else if(choice==8u){
                    if(table_ok&&parts[part_choice].type==YN_MBR_FAT16_TYPE)boot=part_choice;
                }else if(choice==9u&&table_ok&&root<YN_MBR_PARTITIONS&&boot<YN_MBR_PARTITIONS&&image){
                    confirm_action=1;page=7;yi_confirm_length=0;yi_confirm_input[0]=0;
                }
            }
        }else continue;
        yi_screen(page,choice,disks,disk_count,selected,image!=NULL,parts,table_ok,root,boot,confirm_action);
    }
}
#endif
