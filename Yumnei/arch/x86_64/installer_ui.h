#ifndef YUMNEI_INSTALLER_UI_H
#define YUMNEI_INSTALLER_UI_H
#include <stdint.h>
#include "../../kernel/drivers/keyboard.h"
#include "disk_detect64.h"
#include "mbr64.h"
#include "../../kernel/fs/ext2.h"

/* Defined in accounts64.h, included later in kernel64.c. */
static void sha256(const uint8_t *data,size_t length,uint8_t out[32]);
static void password_hash(const char *salt,const char *password,char out[65]);

/* YASI-style theme: blue/cyan accents, dark-blue foreground text.
   Attribute byte = bg<<4 | fg (palette indices, see yi_palette). */
#define YI_SCREEN 0x23u /* cyan on deep navy: screen/tab-bar background */
#define YI_BODY   0x51u /* dark blue on light cyan panel: body text */
#define YI_HEAD   0x56u /* mid blue on light panel: headings */
#define YI_TITLE  0x31u /* dark blue on bright cyan: banner text */
#define YI_WARN   0x41u /* dark blue on bright blue: warnings */
#define YI_BUTTON 0x61u /* dark blue on mid blue: unfocused rows/buttons */
#define YI_FOCUS  0x31u /* dark blue on bright cyan: focused row/button */
#define YI_TAG    0x31u /* dark blue on bright cyan: ROOT/BOOT/success tags */
#define YI_TAB_ON 0x31u /* active tab: dark blue on bright cyan */
#define YI_TAB_OFF 0x23u /* inactive tabs: cyan on deep navy */
#define YI_NEXT   0x41u /* bottom-right Next button: dark blue on bright blue */
#define YI_HINT   0x23u /* footer hints: cyan on deep navy */
/* Release version. Bump the patch component for every update
   (2.1 -> ... -> 2.2.8 -> 2.2.9 -> ...); keep the matching strings in
   tools/mkrootfs.py (/etc/os-release, /etc/motd), kernel64.c,
   syscalls64.h and user/cmd.c in step. */
#define YI_VERSION "2.2.9"

static inline void yi_out(uint16_t port,uint8_t value){__asm__ volatile("outb %0,%1"::"a"(value),"Nd"(port));}
static void yi_palette(void){
    /* Blue/cyan theme: {DAC index, red, green, blue}, 6 bits per channel.
       1 dark blue fg, 2 deep navy, 3 bright cyan, 4 bright blue,
       5 light cyan panel, 6 mid blue, 7 dark blue-grey, 15 pale foam. */
    static const uint8_t colors[][4]={{0,0,0,0},{1,3,9,30},{2,5,14,34},{3,0,52,63},
                                      {4,14,38,63},{5,44,56,63},{6,16,32,56},
                                      {7,8,20,38},{15,58,63,63}};
    for(unsigned i=0;i<sizeof(colors)/sizeof(colors[0]);i++){
        yi_out(0x3c8,colors[i][0]);
        for(unsigned j=1;j<4;j++)yi_out(0x3c9,colors[i][j]);
    }
    yi_out(0x3d4,0x0a);yi_out(0x3d5,0x20);
}
static volatile uint16_t *const yi_vga=(volatile uint16_t *)0xb8000;
static unsigned yi_confirm_part;
static struct yn_mbr_slot yi_slots[8];
static unsigned yi_slot_count;
static unsigned yi_confirm_choice; /* confirm prompt: 0 = Do it, 1 = Cancel */
static const char *yi_result_text="";
static int yi_success;
static unsigned yi_return_page;
/* User creation (page 8, shown after a successful install). */
static char yi_new_user[32];
static char yi_new_pass[64];
static char yi_new_conf[64];
static unsigned yi_user_field;  /* 0 user, 1 password, 2 confirm, 3 buttons */
static unsigned yi_user_button; /* 0 = Create user, 1 = Skip */
static const char *yi_user_error;
static uint32_t yi_target_root_start,yi_target_root_sectors;
static uint8_t yi_target_channel,yi_target_drive;
/* Existing-installation detection (welcome screen). */
static char yi_detect_text[72];
static char yi_installed_version[32];
static int yi_installed_state; /* 0 none detected, 1 outdated, 2 up to date */
static int yi_update_mode;     /* method screen is the Update section */
static char yi_preserved_note[72]; /* shown on the user-creation screen */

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
    for(unsigned x=16;x<64;x++)yi_put(x,y,' ',color);
    if(focused){yi_put(16,y,0xdd,color);yi_put(63,y,0xde,color);}
    yi_center(y,label,color);
}
/* Side-by-side button segment [x0,x1) on row y (Do it / Cancel pairs). */
static void yi_button2(unsigned x0,unsigned x1,unsigned y,const char *label,int focused){
    uint8_t color=focused?YI_FOCUS:YI_BUTTON;
    for(unsigned x=x0;x<x1;x++)yi_put(x,y,' ',color);
    if(focused){yi_put(x0,y,0xdd,color);yi_put(x1-1u,y,0xde,color);}
    unsigned n=yi_length(label);
    yi_text(x0+(x1-x0-n)/2u,y,label,color);
}
static void yi_window(unsigned step){
    /* Screen: deep navy, tab bar on row 0 with a thin rule under it. */
    for(unsigned i=0;i<2000u;i++)yi_vga[i]=(uint16_t)' '|((uint16_t)YI_SCREEN<<8);
    static const char *const tabs[]={"Welcome","Disk","Method","Partitions","Done"};
    for(unsigned t=0;t<5u;t++){
        unsigned x0=t*13u;
        uint8_t color=t==step?YI_TAB_ON:YI_TAB_OFF;
        for(unsigned x=x0;x<x0+13u&&x<80u;x++)yi_put(x,0,' ',color);
        unsigned n=yi_length(tabs[t]);
        yi_text(x0+(13u-n)/2u,0,tabs[t],color);
    }
    for(unsigned x=65u;x<80u;x++)yi_put(x,0,' ',YI_NEXT);
    yi_text(72,0,"?",YI_NEXT);
    for(unsigned x=0;x<80u;x++)yi_put(x,1,0xc4,YI_TAB_OFF);
    /* Main window: thin cyan border, light panel inside. */
    for(unsigned x=2;x<78;x++){yi_put(x,2,0xc4,YI_SCREEN);yi_put(x,22,0xc4,YI_SCREEN);}
    for(unsigned y=3;y<22;y++){
        yi_put(2,y,0xb3,YI_SCREEN);yi_put(77,y,0xb3,YI_SCREEN);
        for(unsigned x=3;x<77;x++)yi_put(x,y,' ',YI_BODY);
    }
    yi_put(2,2,0xda,YI_SCREEN);yi_put(77,2,0xbf,YI_SCREEN);
    yi_put(2,22,0xc0,YI_SCREEN);yi_put(77,22,0xd9,YI_SCREEN);
    /* Banner band across the top of the window, like YASI's header image:
       bright cyan row with the title, shaded blue row beneath it, and a
       swirl-ish '@' mark at the right end. */
    for(unsigned x=3;x<77;x++){yi_put(x,3,' ',YI_TITLE);yi_put(x,4,0xb0,0x46u);}
    yi_text(5,3,"YUMNEI SETUP",YI_TITLE);
    yi_text(68,3,"v" YI_VERSION,YI_TITLE);
    yi_put(75,3,0x40,YI_TITLE);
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
                              const struct yn_mbr_slot *slot,int available,
                              unsigned root,unsigned boot){
    uint8_t color=focused?YI_FOCUS:YI_BUTTON;
    for(unsigned x=5;x<75;x++)yi_put(x,y,' ',color);
    if(!available){yi_text(10,y,"Partition table unavailable",YI_WARN);return;}
    const struct yn_mbr_partition *part=&slot->part;
    if(!part->type){yi_text(10,y,"[empty]",color);return;}
    if(slot->is_logical){
        yi_put(7,y,'L',color);
        yi_put(8,y,(uint8_t)('0'+slot->logical_index),color);
    }else{
        yi_put(7,y,(uint8_t)('1'+slot->primary_index),color);
    }
    yi_text(10,y,part->type==YN_MBR_PARTITION_TYPE?"Linux ext2":
            part->type==YN_MBR_FAT16_TYPE?"FAT16 boot":
            yn_mbr_is_extended_type(part->type)?"Extended (logical inside)":"Other partition",color);
    yi_size(54,y,(uint64_t)part->sectors/2048u,color);
    if(!slot->is_logical&&slot->primary_index==root)yi_text(68,y,"ROOT",YI_TAG);
    else if(!slot->is_logical&&slot->primary_index==boot)yi_text(68,y,"BOOT",YI_TAG);
}
static void yi_screen(unsigned page,unsigned choice,const struct yn_detected_disk *disks,
                      unsigned disk_count,unsigned selected,int image_available,
                      const struct yn_mbr_partition *parts,int table_ok,unsigned root,
                      unsigned boot,unsigned confirm_action){
    yi_window(page==0?0u:page==1?1u:page==4?3u:(page==5||page==6||page==8)?4u:
              page==7?(confirm_action==1u?3u:2u):2u);
    if(page==0){
        yi_center(8,"Welcome to Yumnei Setup",YI_HEAD);
        yi_center(10,"A modern console with a classic setup wizard.",YI_BODY);
        if(yi_installed_state==1)yi_center(12,yi_detect_text,YI_WARN);
        else if(yi_installed_state==2)yi_center(12,yi_detect_text,YI_BODY);
        yi_button2(8,38,14,"Start installation",choice==0);
        yi_button2(42,72,14,"Reboot",choice==1);
    }else if(page==1){
        yi_center(7,"Choose a disk to install to",YI_HEAD);
        if(!disk_count)yi_center(11,"No supported ATA / IDE disks detected.",YI_WARN);
        else for(unsigned i=0;i<disk_count;i++){
            unsigned row=9u+i*2u;
            uint8_t color=i==choice?YI_FOCUS:YI_BUTTON;
            for(unsigned x=5;x<75;x++)yi_put(x,row,' ',color);
            if(i==choice)yi_put(6,row,0x10,color);
            yi_text(8,row,disks[i].model[0]?disks[i].model:"ATA disk",color);
            yi_size(64,row,disks[i].sectors/2048u,color);
        }
        yi_center(18,"No disk changes are made on this screen.",YI_BODY);
    }else if(page==2&&yi_update_mode){
        /* Outdated install detected: the partition/method section is
           replaced by a single Update section. */
        yi_center(6,"Update Yumnei",YI_HEAD);
        {
            static char version_line[80];
            unsigned w=0;
            const char *old=yi_installed_version[0]?yi_installed_version:"current";
            while(*old&&w+1u<sizeof(version_line))version_line[w++]=*old++;
            const char *arrow="  ->  ";
            while(*arrow&&w+1u<sizeof(version_line))version_line[w++]=*arrow++;
            const char *nw=YI_VERSION;
            while(*nw&&w+1u<sizeof(version_line))version_line[w++]=*nw++;
            version_line[w]=0;
            yi_center(9,version_line,YI_HEAD);
        }
        yi_center(12,"System files will be replaced; users, passwords and",YI_BODY);
        yi_center(13,"the contents of /home will be preserved.",YI_BODY);
        yi_button(15,"Update now",choice==0);
        yi_button(18,"Erase whole disk and install fresh",choice==1);
        yi_center(20,"Manual partitioning is not used for an update.",YI_BODY);
        if(!image_available)yi_center(21,"Installer image missing; update is unavailable.",YI_WARN);
    }else if(page==2){
        yi_center(7,"Choose an installation method",YI_HEAD);
        yi_button(11,"Erase the whole disk and install",choice==0);
        yi_button(14,"Manage partitions and install",choice==1);
        if(!image_available)yi_center(18,"Installer image missing; installation is unavailable.",YI_WARN);
        else if(selected>=disk_count||disks[selected].channel||disks[selected].drive)
            yi_center(18,"Select the primary-master disk for Limine boot.",YI_WARN);
        else yi_center(18,"Partition mode can preserve other partitions.",YI_BODY);
    }else if(page==4&&selected<disk_count){
        /* Eight visible slots: 4 primaries plus logicals inside any
           extended container. Actions sit below in two columns. */
        unsigned nav_slots=table_ok&&yi_slot_count?yi_slot_count:8u;
        static const struct yn_mbr_slot empty_slot={0};
        yi_center(5,"Partition manager",YI_HEAD);
        for(unsigned i=0;i<8u;i++)
            yi_partition_line(i,6u+i,choice==i,
                              i<yi_slot_count?&yi_slots[i]:&empty_slot,
                              table_ok,root,boot);
        static const char *actions[]={"Create ext2 root","Create FAT16 boot",
                                      "Delete highlighted","Use as ext2 root",
                                      "Use as FAT16 boot","Format + install"};
        for(unsigned i=0;i<6u;i++)
            yi_button2(i&1u?41u:5u,i&1u?75u:39u,15u+i/2u,actions[i],
                       choice==nav_slots+i);
        if(root<YN_MBR_PARTITIONS&&boot<YN_MBR_PARTITIONS)
            yi_text(12,19,"ROOT and BOOT targets selected",YI_TAG);
        else yi_text(12,19,"Select both ROOT and BOOT targets to install",YI_WARN);
        if(!table_ok)yi_center(20,"GPT or invalid MBR table is not supported.",YI_WARN);
    }else if(page==5){
        yi_center(8,yi_success?"Installation complete":"Operation failed",yi_success?YI_TAG:YI_WARN);
        yi_center(11,yi_result_text,YI_BODY);
        if(yi_success)yi_button(14,"Reboot",1);
        else yi_center(14,"Press Esc to return.",YI_BODY);
    }else if(page==6){
        yi_center(8,"Installing Yumnei",YI_HEAD);
        yi_center(17,"Do not turn off the computer.",YI_BODY);
    }else if(page==7&&selected<disk_count){
        /* Identify exactly what is about to be destroyed. */
        if(confirm_action==2u&&yi_confirm_part<yi_slot_count){
            const struct yn_mbr_slot *slot=&yi_slots[yi_confirm_part];
            yi_text(20,9,"Partition",YI_HEAD);
            if(slot->is_logical){
                yi_put(30,9,'L',YI_HEAD);
                yi_put(31,9,(uint8_t)('0'+slot->logical_index),YI_HEAD);
            }else{
                yi_put(30,9,(uint8_t)('1'+slot->primary_index),YI_HEAD);
            }
            yi_text(33,9,slot->part.type==YN_MBR_PARTITION_TYPE?"Linux ext2":
                    slot->part.type==YN_MBR_FAT16_TYPE?"FAT16 boot":"Other partition",YI_HEAD);
            yi_size(46,9,(uint64_t)slot->part.sectors/2048u,YI_HEAD);
        }else{
            yi_center(9,disks[selected].model[0]?disks[selected].model:"ATA disk",YI_HEAD);
        }
        if(confirm_action==2u){
            yi_center(7,"Delete this partition entry?",YI_WARN);
            yi_center(10,"Partition data will remain but become inaccessible.",YI_BODY);
            yi_center(13,"Are you sure?",YI_BODY);
        }else if(confirm_action==3u){
            yi_center(7,"Update Yumnei now?",YI_WARN);
            yi_center(10,"System files will be replaced. Your users, passwords",YI_BODY);
            yi_center(11,"and /home files will be preserved automatically.",YI_BODY);
            yi_center(13,"Start the update?",YI_BODY);
        }else{
            yi_center(7,confirm_action==0u?"This will erase the whole disk":"Format and install to selected partitions",YI_WARN);
            yi_center(10,confirm_action==0u?"All partitions and files will be lost.":
                      "The chosen ext2 and FAT16 partitions will be overwritten.",YI_BODY);
            yi_center(13,"Are you sure?",YI_BODY);
        }
        yi_button2(16,39,15,"Do it",yi_confirm_choice==0u);
        yi_button2(41,64,15,"Cancel",yi_confirm_choice==1u);
    }else if(page==8){
        yi_center(6,"Create your user",YI_HEAD);
        if(yi_preserved_note[0])yi_center(7,yi_preserved_note,YI_HEAD);
        else yi_center(7,"This user will be created on the installed system.",YI_BODY);
        static const char *const labels[]={"Username","Password","Confirm"};
        for(unsigned f=0;f<3u;f++){
            unsigned y=9u+f*2u;
            const char *text=f==0?yi_new_user:f==1?yi_new_pass:yi_new_conf;
            unsigned max=f==0?sizeof(yi_new_user):sizeof(yi_new_pass);
            uint8_t color=f==yi_user_field?YI_FOCUS:YI_BUTTON;
            yi_text(12,y,labels[f],YI_HEAD);
            for(unsigned x=28;x<68;x++)yi_put(x,y,' ',color);
            if(f==0){
                yi_text(30,y,text,color);
            }else{
                unsigned n=yi_length(text);
                for(unsigned i=0;i<n;i++)yi_put(30u+i,y,'*',color);
            }
            if(f==yi_user_field&&yi_length(text)+1u<max)
                yi_put(30u+yi_length(text),y,'_',color);
        }
        if(yi_user_error)yi_center(15,yi_user_error,YI_WARN);
        yi_button2(12,35,17,"Create user",yi_user_field==3u&&yi_user_button==0u);
        yi_button2(45,68,17,"Skip",yi_user_field==3u&&yi_user_button==1u);
        yi_center(19,"Up/Down: field    Left/Right: button    Enter: continue",YI_BODY);
    }
    /* Bottom status bar (YASI-style): checks on the left, Next segment right. */
    for(unsigned x=0;x<66u;x++)yi_put(x,24,' ',YI_SCREEN);
    yi_text(2,24,disk_count?"+ Disk":"- Disk",YI_SCREEN);
    yi_text(14,24,image_available?"+ Image":"+ No image",YI_SCREEN);
    yi_text(30,24,"+ Power",YI_SCREEN);
    for(unsigned x=66u;x<80u;x++)yi_put(x,24,' ',YI_NEXT);
    {
        const char *next_label=page==5?"Done":page==6?"Installing":"Next";
        unsigned n=yi_length(next_label);
        yi_text(66u+(14u-n)/2u,24,next_label,YI_NEXT);
    }
    if(page<5)yi_center(23,"Up/Down: Select    Enter: Continue    Esc: Back",YI_HINT);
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

/* ---- user creation on the freshly installed system (page 8) ---- */
static int yi_ext2_read_block(void *context,uint32_t block,void *buffer,size_t length){
    (void)context;
    if(length!=1024u)return -1;
    return yn_ata64_read((uint64_t)yi_target_root_start+(uint64_t)block*2u,2u,buffer);
}
static int yi_ext2_write_block(void *context,uint32_t block,const void *buffer,size_t length){
    (void)context;
    if(length!=1024u)return -1;
    return yn_ata64_write((uint64_t)yi_target_root_start+(uint64_t)block*2u,2u,buffer);
}
static int yi_ext2_write_path(struct yn_ext2 *fs,const char *path,const char *data,uint32_t length){
    struct yn_ext2_inode inode;
    uint32_t inum=0;
    if(yn_ext2_lookup(fs,path,&inode,&inum)==0)
        return yn_ext2_write_file(fs,inum,data,length);
    /* create inside the parent directory */
    char parent[YN_EXT2_PATH_MAX];
    unsigned n=0;
    while(path[n]&&n+1u<sizeof(parent)){parent[n]=path[n];n++;}
    parent[n]=0;
    char *slash=NULL;
    for(char *p=parent;*p;p++)if(*p=='/')slash=p;
    if(!slash||!slash[1])return -1;
    const char *name=slash+1;
    *slash=0;
    struct yn_ext2_inode pinode;
    uint32_t pnum=0;
    if(yn_ext2_lookup(fs,slash==parent?"/":parent,&pinode,&pnum)!=0)return -1;
    if(yn_ext2_create_file(fs,pnum,name,&inum)!=0)return -1;
    return yn_ext2_write_file(fs,inum,data,length);
}
/* Append the new user to the installed /etc/passwd, create the home
   directory, and register the password in /etc/userpw when one was typed.
   Returns 0 ok, -2 already exists, -3 invalid name, -1 other failure. */
/* ---- existing-installation detection ---- */
/* Compare dotted-numeric versions component by component (missing
   components count as 0): -1 a<b, 0 equal, 1 a>b. */
static unsigned yi_ver_next(const char **p){
    unsigned v=0;
    while(**p>='0'&&**p<='9'){v=v*10u+(unsigned)(**p-'0');(*p)++;}
    if(**p=='.')(*p)++;
    return v;
}
static int yi_version_cmp(const char *a,const char *b){
    while(*a||*b){
        unsigned va=yi_ver_next(&a),vb=yi_ver_next(&b);
        if(va!=vb)return va<vb?-1:1;
    }
    return 0;
}
static char *yi_append(char *to,const char *s){while(*s)*to++=*s++;return to;}
/* Probe channel/drive for an existing Yumnei install: first type-0x83
   partition (the one the installed kernel mounts as root), read its
   /etc/os-release, and compare VERSION_ID with this installer's version. */
static void yi_detect_installed(uint8_t channel,uint8_t drive){
    static char osrel[2048];
    struct yn_mbr_partition parts[YN_MBR_PARTITIONS];
    uint64_t total=0;
    yi_detect_text[0]=0;
    yi_installed_version[0]=0;
    yi_installed_state=0;
    if(yn_mbr_load(channel,drive,parts,&total)!=YN_MBR_OK)return;
    unsigned root=YN_MBR_PARTITIONS;
    for(unsigned i=0;i<YN_MBR_PARTITIONS;i++)
        if(parts[i].type==YN_MBR_PARTITION_TYPE){root=i;break;}
    if(root==YN_MBR_PARTITIONS)return;
    yi_target_root_start=parts[root].start;
    yi_target_root_sectors=parts[root].sectors;
    yi_target_channel=channel;
    yi_target_drive=drive;
    if(yn_ata64_init_device(channel,drive)!=0)return;
    struct yn_ext2 fs;
    if(yn_ext2_mount(&fs,yi_ext2_read_block,yi_ext2_write_block,NULL,
                     parts[root].sectors/2u)!=0)return;
    struct yn_ext2_inode inode;
    if(yn_ext2_lookup(&fs,"/etc/os-release",&inode,NULL)!=0||inode.size>=sizeof(osrel))return;
    if(yn_ext2_read_file(&fs,&inode,0,osrel,inode.size)!=0)return;
    osrel[inode.size]=0;
    if(!strstr(osrel,"Yumnei")&&!strstr(osrel,"yumnei"))return;
    const char *v=strstr(osrel,"VERSION_ID=");
    if(!v)return;
    v+=strlen("VERSION_ID=");
    while(*v==' '||*v=='"'||*v=='\r')v++;
    char version[32];
    unsigned n=0;
    while(v[n]&&v[n]!='\n'&&v[n]!='"'&&v[n]!='\r'&&n+1u<sizeof(version)){version[n]=v[n];n++;}
    version[n]=0;
    while(n&&version[n-1]==' '){version[--n]=0;}
    if(!version[0])return;
    for(unsigned i=0;i<sizeof(yi_installed_version);i++)yi_installed_version[i]=0;
    for(unsigned i=0;i<31u&&version[i];i++)yi_installed_version[i]=version[i];
    int cmp=yi_version_cmp(version,YI_VERSION);
    yi_installed_state=cmp<0?1:2;
    char *to=yi_detect_text;
    to=yi_append(to,"Installed: Yumnei ");
    to=yi_append(to,version);
    to=yi_append(to,cmp<0?" - update available":" - up to date");
    *to=0;
}

/* ---- in-place update preservation (partition-mode installs) ----
   Before the target root partition is overwritten, save the installed
   system's account databases and its whole /home tree (bounded), then
   restore them onto the freshly written system. */
#define YI_SAVE_MAX (2u*1024u*1024u)
static uint8_t yi_saved_home[YI_SAVE_MAX];
static unsigned yi_saved_len;
static int yi_saved_ok;
static char yi_old_passwd[8192];
static unsigned yi_old_passwd_len;
static char yi_old_userpw[8192];
static unsigned yi_old_userpw_len;
static int yi_old_userpw_exists;
static char yi_old_raexers[2048];
static unsigned yi_old_raexers_len;
static int yi_old_raexers_exists;
static char yi_preserved_names[16][32];
static unsigned yi_preserved_count;
static uint8_t yi_save_scratch[1048576];
/* Package files recorded in the old installed.json, staged the same way
   as /home so an OS update leaves them byte-identical. */
#define YI_PKG_SAVE_MAX (4u*1024u*1024u)
static uint8_t yi_saved_pkg[YI_PKG_SAVE_MAX];
static unsigned yi_saved_pkg_len;
static int yi_saved_pkg_ok;
static unsigned yi_pkg_restored;
static char yi_old_installed_db[32768];
static unsigned yi_old_installed_db_len;
static int yi_old_installed_exists;
static char yi_list_names[4][64][256];
static unsigned yi_list_count[4];

static int yi_save_append(const char *path,unsigned plen,const uint8_t *data,unsigned dlen,int isdir){
    if(yi_saved_len+5u+plen+dlen>YI_SAVE_MAX){yi_saved_ok=0;return -1;}
    uint8_t *o=yi_saved_home+yi_saved_len;
    o[0]=(uint8_t)plen;o[1]=(uint8_t)(plen>>8);
    o[2]=(uint8_t)dlen;o[3]=(uint8_t)(dlen>>8);
    o[4]=isdir?1u:0u;
    memcpy(o+5,path,plen);
    if(dlen)memcpy(o+5+plen,data,dlen);
    yi_saved_len+=5u+plen+dlen;
    return 0;
}
struct yi_visit_ctx{unsigned depth;};
static int yi_collect_visit(void *opaque,const struct yn_ext2_dirent *entry){
    struct yi_visit_ctx *ctx=opaque;
    if(!strcmp(entry->name,".")||!strcmp(entry->name,".."))return 0;
    if(ctx->depth>=4u||yi_list_count[ctx->depth]>=64u){yi_saved_ok=0;return 0;}
    memcpy(yi_list_names[ctx->depth][yi_list_count[ctx->depth]],entry->name,
           strlen(entry->name)+1u);
    yi_list_count[ctx->depth]++;
    return 0;
}
static void yi_walk_home(struct yn_ext2 *fs,const char *rel,unsigned depth){
    char abs_path[512],child_rel[512],child_abs[512];
    unsigned n=0;
    const char *home="/home";
    while(home[n]){abs_path[n]=home[n];n++;}
    if(rel[0]){
        abs_path[n++]='/';
        for(const char *p=rel;*p&&n+1u<sizeof(abs_path);p++)abs_path[n++]=*p;
    }
    abs_path[n]=0;
    struct yn_ext2_inode dir_inode;
    if(yn_ext2_lookup(fs,abs_path,&dir_inode,NULL)!=0){yi_saved_ok=0;return;}
    yi_list_count[depth]=0;
    struct yi_visit_ctx ctx={depth};
    if(yn_ext2_list_dir(fs,&dir_inode,yi_collect_visit,&ctx)!=0){yi_saved_ok=0;return;}
    unsigned count=yi_list_count[depth];
    for(unsigned i=0;i<count;i++){
        const char *name=yi_list_names[depth][i];
        unsigned cn=0;
        if(rel[0]){
            for(const char *p=rel;*p&&cn+1u<sizeof(child_rel);p++)child_rel[cn++]=*p;
            if(cn+1u<sizeof(child_rel))child_rel[cn++]='/';
        }
        for(const char *p=name;*p&&cn+1u<sizeof(child_rel);p++)child_rel[cn++]=*p;
        child_rel[cn]=0;
        unsigned an=0;
        for(const char *p=home;*p;p++)child_abs[an++]=*p;
        child_abs[an++]='/';
        for(unsigned k=0;k<cn&&an+1u<sizeof(child_abs);k++)child_abs[an++]=child_rel[k];
        child_abs[an]=0;
        struct yn_ext2_inode inode;
        if(yn_ext2_lookup(fs,child_abs,&inode,NULL)!=0){yi_saved_ok=0;continue;}
        if((inode.mode&0xf000u)==0x4000u){
            if(yi_save_append(child_rel,cn,NULL,0,1)!=0)return;
            if(depth+1u<4u)yi_walk_home(fs,child_rel,depth+1u);
            else yi_saved_ok=0;
        }else if(inode.size<=sizeof(yi_save_scratch)){
            if(yn_ext2_read_file(fs,&inode,0,yi_save_scratch,inode.size)!=0){yi_saved_ok=0;continue;}
            if(yi_save_append(child_rel,cn,yi_save_scratch,inode.size,0)!=0)return;
        }else{
            yi_saved_ok=0;
        }
    }
}
static int yi_read_old_file(struct yn_ext2 *fs,const char *path,char *buf,unsigned cap,unsigned *len_out){
    struct yn_ext2_inode inode;
    if(yn_ext2_lookup(fs,path,&inode,NULL)!=0||inode.size>=cap)return -1;
    if(yn_ext2_read_file(fs,&inode,0,buf,inode.size)!=0)return -1;
    buf[inode.size]=0;
    *len_out=inode.size;
    return 0;
}
static int yi_pkg_append(const char *path,unsigned plen,const uint8_t *data,unsigned dlen){
    if(yi_saved_pkg_len+5u+plen+dlen>YI_PKG_SAVE_MAX){yi_saved_pkg_ok=0;return -1;}
    uint8_t *o=yi_saved_pkg+yi_saved_pkg_len;
    o[0]=(uint8_t)plen;o[1]=(uint8_t)(plen>>8);
    o[2]=(uint8_t)dlen;o[3]=(uint8_t)(dlen>>8);
    o[4]=0;
    memcpy(o+5,path,plen);
    if(dlen)memcpy(o+5+plen,data,dlen);
    yi_saved_pkg_len+=5u+plen+dlen;
    return 0;
}
/* Stage every file the old system recorded as package-owned. */
static void yi_preserve_pkg_files(struct yn_ext2 *fs){
    if(!yi_old_installed_exists)return;
    const char *p=yi_old_installed_db;
    const char *end=p+yi_old_installed_db_len;
    while(p<end){
        const char *hit=NULL;
        for(const char *q=p;q+7u<=end;q++)
            if(!memcmp(q,"\"files\"",7u)){hit=q;break;}
        if(!hit)return;
        p=hit+7;
        while(p<end&&*p!='[')p++;
        if(p>=end)return;
        p++;
        while(p<end&&*p!=']'){
            while(p<end&&(*p==' '||*p=='\t'||*p=='\n'||*p=='\r'||*p==','))p++;
            if(p>=end||*p==']')break;
            if(*p!='"'){p++;continue;}
            char pathbuf[512];
            unsigned at=0;
            p++;
            while(p<end&&*p!='"'&&at+1u<sizeof(pathbuf))pathbuf[at++]=*p++;
            if(p<end&&*p=='"')p++;
            pathbuf[at]=0;
            if(!at)continue;
            char abs_path[600];
            strcpy(abs_path,"/");
            strcat(abs_path,pathbuf);
            struct yn_ext2_inode inode;
            if(yn_ext2_lookup(fs,abs_path,&inode,NULL)!=0){yi_saved_pkg_ok=0;continue;}
            if((inode.mode&0xf000u)==0x4000u){yi_saved_pkg_ok=0;continue;}
            if(inode.size>sizeof(yi_save_scratch)){yi_saved_pkg_ok=0;continue;}
            if(yn_ext2_read_file(fs,&inode,0,yi_save_scratch,inode.size)!=0){
                yi_saved_pkg_ok=0;
                continue;
            }
            if(yi_pkg_append(pathbuf,at,yi_save_scratch,inode.size)!=0)return;
        }
        if(p<end&&*p==']')p++;
    }
}
static void yi_mkdir_parents_ext2(struct yn_ext2 *fs,const char *abs_path){
    char prefix[600];
    unsigned at=0;
    for(unsigned i=0;abs_path[i];i++){
        if(at+1u>=sizeof(prefix))return;
        prefix[at++]=abs_path[i];
        if(abs_path[i]=='/'&&i>0){
            prefix[at]=0;
            struct yn_ext2_inode inode;
            if(yn_ext2_lookup(fs,prefix,&inode,NULL)==0)continue;
            char parent[600];
            strcpy(parent,prefix);
            char *slash=NULL;
            for(char *q=parent;*q;q++)if(*q=='/')slash=q;
            if(!slash)return;
            const char *name=slash+1;
            *slash=0;
            struct yn_ext2_inode pinode;
            uint32_t pnum=0,created=0;
            if(yn_ext2_lookup(fs,slash==parent?"/":parent,&pinode,&pnum)!=0)return;
            (void)yn_ext2_mkdir(fs,pnum,name,&created);
        }
    }
}
/* Quote-aware matching closing brace for the object starting at *p=='{'. */
static const char *yi_json_obj_end(const char *p,const char *end){
    int depth=0,in_str=0,esc=0;
    for(const char *q=p;q<end;q++){
        char c=*q;
        if(in_str){
            if(esc)esc=0;
            else if(c=='\\')esc=1;
            else if(c=='"')in_str=0;
        }else if(c=='"')in_str=1;
        else if(c=='{')depth++;
        else if(c=='}'&&--depth==0)return q+1;
    }
    return NULL;
}
static int yi_restore_pkg_files(struct yn_ext2 *fs){
    if(!yi_saved_pkg_ok||!yi_saved_pkg_len)return 0;
    unsigned off=0;
    int restored=0;
    while(off+5u<=yi_saved_pkg_len){
        unsigned plen=(unsigned)yi_saved_pkg[off]|((unsigned)yi_saved_pkg[off+1u]<<8);
        unsigned dlen=(unsigned)yi_saved_pkg[off+2u]|((unsigned)yi_saved_pkg[off+3u]<<8);
        const char *rel=(const char *)(yi_saved_pkg+off+5u);
        const uint8_t *data=(const uint8_t *)(rel+plen);
        char relbuf[512],abs_path[600];
        if(plen>=sizeof(relbuf))return -1;
        memcpy(relbuf,rel,plen);
        relbuf[plen]=0;
        strcpy(abs_path,"/");
        strcat(abs_path,relbuf);
        yi_mkdir_parents_ext2(fs,abs_path);
        if(yi_ext2_write_path(fs,abs_path,(const char *)data,dlen)!=0)return -1;
        restored++;
        off+=5u+plen+dlen;
    }
    yi_pkg_restored=(unsigned)restored;
    return 0;
}
static void yi_merge_installed_db(struct yn_ext2 *fs){
    if(!yi_old_installed_exists)return;
    static char content[32768];
    unsigned clen=0;
    {
        struct yn_ext2_inode inode;
        if(yn_ext2_lookup(fs,"/var/lib/ypt/installed.json",&inode,NULL)!=0||
           inode.size>=sizeof(content)||
           yn_ext2_read_file(fs,&inode,0,content,inode.size)!=0){
            (void)yi_ext2_write_path(fs,"/var/lib/ypt/installed.json",
                                     yi_old_installed_db,yi_old_installed_db_len);
            return;
        }
        clen=inode.size;
    }
    content[clen]=0;
    /* locate the packages objects in both databases */
    const char *old_pkgs=NULL,*new_pkgs=NULL;
    for(const char *q=yi_old_installed_db;q+10u<=yi_old_installed_db+yi_old_installed_db_len;q++)
        if(!memcmp(q,"\"packages\"",10u)){old_pkgs=q;break;}
    for(unsigned i=0;i+10u<=clen;i++)
        if(!memcmp(content+i,"\"packages\"",10u)){new_pkgs=content+i;break;}
    if(!old_pkgs||!new_pkgs)return;
    const char *obrace=old_pkgs;
    while(obrace<yi_old_installed_db+yi_old_installed_db_len&&*obrace!='{')obrace++;
    const char *nbrace=new_pkgs;
    while(nbrace<content+clen&&*nbrace!='{')nbrace++;
    if(obrace>=yi_old_installed_db+yi_old_installed_db_len||nbrace>=content+clen)return;
    const char *oend=yi_json_obj_end(obrace,yi_old_installed_db+yi_old_installed_db_len);
    if(!oend)return;
    /* insert each old entry whose package name is absent from the new db */
    const char *p=obrace+1;
    const char *oobj_end=oend-1; /* points at the closing brace */
    while(p<oobj_end){
        while(p<oobj_end&&(*p==' '||*p=='\t'||*p=='\n'||*p=='\r'||*p==','))p++;
        if(p>=oobj_end)break;
        if(*p!='"')break;
        const char *name_start=p+1;
        const char *q=name_start;
        while(q<oobj_end&&*q!='"')q++;
        unsigned name_len=(unsigned)(q-name_start);
        const char *colon=q;
        while(colon<oobj_end&&*colon!=':')colon++;
        const char *vobj=colon;
        while(vobj<oobj_end&&*vobj!='{')vobj++;
        if(vobj>=oobj_end)break;
        const char *vend=yi_json_obj_end(vobj,oobj_end);
        if(!vend)break;
        unsigned entry_len=(unsigned)(vend-name_start)+1u;
        /* already present? */
        char pat[80];
        unsigned patlen=0;
        pat[patlen++]='"';
        for(unsigned i=0;i<name_len&&patlen+1u<sizeof(pat);i++)pat[patlen++]=name_start[i];
        pat[patlen++]='"';
        pat[patlen]=0;
        int present=0;
        for(unsigned i=0;i+patlen<=clen;i++)
            if(!memcmp(content+i,pat,patlen)){present=1;break;}
        if(!present){
            const char *nend=yi_json_obj_end(nbrace,content+clen);
            if(!nend)return;
            unsigned insert_at=(unsigned)(nend-1-content); /* at closing brace */
            unsigned probe=insert_at;
            while(probe>0&&(content[probe-1]==' '||content[probe-1]=='\t'||
                            content[probe-1]=='\n'||content[probe-1]=='\r'))probe--;
            int need_comma=!(probe>0&&content[probe-1]=='{');
            unsigned add=entry_len-1u+(need_comma?1u:0u); /* entry text sans quotes re-added below */
            (void)add;
            /* build insertion text: ["name":{...}] with optional comma */
            static char entrybuf[4096];
            unsigned en=0;
            if(need_comma)entrybuf[en++]=',';
            entrybuf[en++]='"';
            for(unsigned i=0;i<name_len&&en+1u<sizeof(entrybuf);i++)entrybuf[en++]=name_start[i];
            entrybuf[en++]='"';
            for(const char *r=colon;r<vend&&en+1u<sizeof(entrybuf);r++)entrybuf[en++]=*r;
            entrybuf[en]=0;
            if(clen+en>=sizeof(content))return;
            memmove(content+insert_at+en,content+insert_at,clen-insert_at+1u);
            memcpy(content+insert_at,entrybuf,en);
            clen+=en;
            content[clen]=0;
        }
        p=vend;
    }
    (void)yi_ext2_write_path(fs,"/var/lib/ypt/installed.json",content,clen);
}

static void yi_preserve_installed(uint32_t start,uint32_t sectors,uint8_t channel,uint8_t drive){
    yi_saved_len=0;
    yi_saved_ok=1;
    yi_old_passwd_len=0;
    yi_old_userpw_len=0;yi_old_userpw_exists=0;
    yi_old_raexers_len=0;yi_old_raexers_exists=0;
    yi_preserved_count=0;
    yi_preserved_note[0]=0;
    yi_saved_pkg_len=0;
    yi_saved_pkg_ok=1;
    yi_pkg_restored=0;
    yi_old_installed_db_len=0;
    yi_old_installed_exists=0;
    for(unsigned d=0;d<4u;d++)yi_list_count[d]=0;
    yi_target_channel=channel;
    yi_target_drive=drive;
    if(yn_ata64_init_device(channel,drive)!=0){yi_saved_ok=0;return;}
    /* Whole-disk callers pass 0,0: locate the first Linux partition. */
    if(!sectors){
        struct yn_mbr_partition old_parts[YN_MBR_PARTITIONS];
        uint64_t old_total=0;
        if(yn_mbr_load(channel,drive,old_parts,&old_total)!=YN_MBR_OK){yi_saved_ok=0;return;}
        for(unsigned i=0;i<YN_MBR_PARTITIONS;i++)
            if(old_parts[i].type==YN_MBR_PARTITION_TYPE){
                start=old_parts[i].start;
                sectors=old_parts[i].sectors;
                break;
            }
    }
    yi_target_root_start=start;
    yi_target_root_sectors=sectors;
    if(!sectors){yi_saved_ok=0;return;}
    struct yn_ext2 fs;
    if(yn_ext2_mount(&fs,yi_ext2_read_block,yi_ext2_write_block,NULL,sectors/2u)!=0){
        yi_saved_ok=0;
        return;
    }
    (void)yi_read_old_file(&fs,"/etc/passwd",yi_old_passwd,sizeof(yi_old_passwd),&yi_old_passwd_len);
    if(yi_read_old_file(&fs,"/etc/userpw",yi_old_userpw,sizeof(yi_old_userpw),&yi_old_userpw_len)==0)
        yi_old_userpw_exists=1;
    if(yi_read_old_file(&fs,"/etc/raexers",yi_old_raexers,sizeof(yi_old_raexers),&yi_old_raexers_len)==0)
        yi_old_raexers_exists=1;
    if(yi_read_old_file(&fs,"/var/lib/ypt/installed.json",yi_old_installed_db,
                        sizeof(yi_old_installed_db),&yi_old_installed_db_len)==0)
        yi_old_installed_exists=1;
    yi_preserve_pkg_files(&fs);
    yi_walk_home(&fs,"",0);
}
/* The usual starter files every home directory gets, root included. */
static int yi_write_usual_home_files(struct yn_ext2 *fs,const char *user){
    static const char profile[]=
        "# Yumnei profile\n"
        "export PATH=/exf:/ess/bin\n"
        "# Yumnei shell expands the exact token -| to the current user's home.\n";
    static const char thmconf[]=
        "# Themes: green, amber, blue, pink, white\n"
        "theme=green\n";
    char path[600];
    strcpy(path,"/home/");
    strcat(path,user);
    strcat(path,"/.profile");
    if(yi_ext2_write_path(fs,path,profile,(uint32_t)strlen(profile))!=0)return -1;
    strcpy(path,"/home/");
    strcat(path,user);
    strcat(path,"/.thmconf");
    if(yi_ext2_write_path(fs,path,thmconf,(uint32_t)strlen(thmconf))!=0)return -1;
    return 0;
}
static int yi_name_in_passwd(const char *content,unsigned len,const char *name,unsigned name_len){
    unsigned i=0;
    while(i<len){
        if(!strncmp(content+i,name,name_len)&&i+name_len<len&&content[i+name_len]==':')return 1;
        while(i<len&&content[i]!='\n')i++;
        if(i<len)i++;
    }
    return 0;
}
static void yi_restore_preserved(void){
    static char content[16384];
    if(yn_ata64_init_device(yi_target_channel,yi_target_drive)!=0)return;
    struct yn_ext2 fs;
    if(yn_ext2_mount(&fs,yi_ext2_read_block,yi_ext2_write_block,NULL,
                     yi_target_root_sectors/2u)!=0)return;
    /* account databases */
    if(yi_old_passwd_len){
        unsigned clen=0;
        struct yn_ext2_inode inode;
        if(yn_ext2_lookup(&fs,"/etc/passwd",&inode,NULL)==0&&inode.size<sizeof(content)){
            if(yn_ext2_read_file(&fs,&inode,0,content,inode.size)==0)clen=inode.size;
        }
        content[clen]=0;
        unsigned i=0;
        while(i<yi_old_passwd_len){
            unsigned line_start=i;
            while(i<yi_old_passwd_len&&yi_old_passwd[i]!='\n')i++;
            unsigned line_len=i-line_start;
            if(i<yi_old_passwd_len)i++; /* include the newline below via len+1 */
            unsigned advance=line_len+(i>line_start&&yi_old_passwd[i-1]=='\n'?1u:0u);
            unsigned colon=0;
            while(colon<line_len&&yi_old_passwd[line_start+colon]!=':')colon++;
            if(colon&&colon<line_len){
                const char *name=yi_old_passwd+line_start;
                int is_root=colon==4u&&!strncmp(name,"root",4u);
                if(!is_root&&!yi_name_in_passwd(content,clen,name,colon)){
                    if(yi_preserved_count<16u){
                        unsigned copy=colon<31u?colon:31u;
                        memcpy(yi_preserved_names[yi_preserved_count],name,copy);
                        yi_preserved_names[yi_preserved_count][copy]=0;
                        yi_preserved_count++;
                    }
                    if(clen&&content[clen-1]!='\n'&&clen+1u<sizeof(content))content[clen++]='\n';
                    if(clen+advance<sizeof(content)){
                        memcpy(content+clen,yi_old_passwd+line_start,advance);
                        clen+=advance;
                        content[clen]=0;
                    }
                }
            }
            (void)line_len;
        }
        if(clen)(void)yi_ext2_write_path(&fs,"/etc/passwd",content,clen);
    }
    if(yi_old_userpw_exists&&yi_old_userpw_len)
        (void)yi_ext2_write_path(&fs,"/etc/userpw",yi_old_userpw,yi_old_userpw_len);
    if(yi_old_raexers_exists&&yi_old_raexers_len)
        (void)yi_ext2_write_path(&fs,"/etc/raexers",yi_old_raexers,yi_old_raexers_len);
    /* home trees */
    if(yi_saved_ok&&yi_saved_len){
        unsigned off=0;
        while(off+5u<=yi_saved_len){
            unsigned plen=(unsigned)yi_saved_home[off]|((unsigned)yi_saved_home[off+1u]<<8);
            unsigned dlen=(unsigned)yi_saved_home[off+2u]|((unsigned)yi_saved_home[off+3u]<<8);
            int isdir=yi_saved_home[off+4u]!=0;
            const char *rel=(const char *)(yi_saved_home+off+5u);
            const uint8_t *data=(const uint8_t *)(rel+plen);
            char relbuf[512],abs_path[600];
            if(plen>=sizeof(relbuf))break;
            memcpy(relbuf,rel,plen);
            relbuf[plen]=0;
            strcpy(abs_path,"/home/");
            strcat(abs_path,relbuf);
            if(isdir){
                struct yn_ext2_inode existing;
                if(yn_ext2_lookup(&fs,abs_path,&existing,NULL)!=0){
                    char parent[600];
                    strcpy(parent,abs_path);
                    char *slash=NULL;
                    for(char *p=parent;*p;p++)if(*p=='/')slash=p;
                    if(slash&&slash!=parent){
                        const char *name=slash+1;
                        *slash=0;
                        struct yn_ext2_inode pinode;
                        uint32_t pnum=0;
                        if(yn_ext2_lookup(&fs,parent,&pinode,&pnum)==0){
                            uint32_t created=0;
                            (void)yn_ext2_mkdir(&fs,pnum,name,&created);
                        }
                    }
                }
            }else{
                (void)yi_ext2_write_path(&fs,abs_path,(const char *)data,dlen);
            }
            off+=5u+plen+dlen;
        }
    }else{
        /* Archive was too large to stage: at least recreate each preserved
           user's home with the usual starter files. */
        struct yn_ext2_inode home_inode;
        uint32_t home_num=0;
        if(yn_ext2_lookup(&fs,"/home",&home_inode,&home_num)==0){
            for(unsigned u=0;u<yi_preserved_count;u++){
                char abs_path[600];
                strcpy(abs_path,"/home/");
                strcat(abs_path,yi_preserved_names[u]);
                struct yn_ext2_inode existing;
                if(yn_ext2_lookup(&fs,abs_path,&existing,NULL)!=0){
                    uint32_t created=0;
                    (void)yn_ext2_mkdir(&fs,home_num,yi_preserved_names[u],&created);
                }
                (void)yi_write_usual_home_files(&fs,yi_preserved_names[u]);
            }
        }
    }
    /* ypt-installed package files + database merge (byte-identical). */
    (void)yi_restore_pkg_files(&fs);
    yi_merge_installed_db(&fs);
    if(yi_preserved_count||yi_pkg_restored){
        char *to=yi_preserved_note;
        if(yi_preserved_count){
            to=yi_append(to,"Existing accounts preserved:");
            for(unsigned u=0;u<yi_preserved_count;u++){
                if(to+1u+strlen(yi_preserved_names[u])<yi_preserved_note+sizeof(yi_preserved_note)){
                    *to++=' ';
                    to=yi_append(to,yi_preserved_names[u]);
                }
            }
        }
        if(yi_pkg_restored){
            if(yi_preserved_count)to=yi_append(to,";");
            to=yi_append(to," packages preserved: ");
            unsigned v=yi_pkg_restored;
            char rev[12];
            unsigned rn=0;
            if(!v)rev[rn++]='0';
            while(v){rev[rn++]=(char)('0'+v%10u);v/=10u;}
            while(rn&&to+1u<yi_preserved_note+sizeof(yi_preserved_note))*to++=rev[--rn];
        }
        *to=0;
    }
}

static int yi_create_user_on_target(void){
    static char passwd[8192],content[16384];
    struct yn_ext2 fs;
    struct yn_ext2_inode inode;
    uint32_t inum=0;
    unsigned un=yi_length(yi_new_user);
    if(!un||un>31u)return -3;
    for(unsigned i=0;i<un;i++){
        char c=yi_new_user[i];
        if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return -3;
    }
    if(!yi_target_root_sectors)return -1;
    if(yn_ata64_init_device(yi_target_channel,yi_target_drive)!=0)return -1;
    if(yn_ext2_mount(&fs,yi_ext2_read_block,yi_ext2_write_block,NULL,
                     yi_target_root_sectors/2u)!=0)return -1;
    if(yn_ext2_lookup(&fs,"/etc/passwd",&inode,&inum)!=0||inode.size>=sizeof(passwd))return -1;
    size_t plen=inode.size;
    if(yn_ext2_read_file(&fs,&inode,0,passwd,plen)!=0)return -1;
    passwd[plen]=0;
    for(char *line=passwd;*line;){
        if(!strncmp(line,yi_new_user,un)&&line[un]==':')return -2;
        while(*line&&*line!='\n')line++;
        if(*line)line++;
    }
    /* /etc/passwd entry: name:x:1000:1000::/home/name:/exf/sh */
    char entry[128];
    unsigned en=0;
    for(unsigned i=0;i<un;i++)entry[en++]=yi_new_user[i];
    const char *mid=":x:1000:1000::/home/";
    for(const char *p=mid;*p;p++)entry[en++]=*p;
    for(unsigned i=0;i<un;i++)entry[en++]=yi_new_user[i];
    const char *tail=":/exf/sh\n";
    for(const char *p=tail;*p;p++)entry[en++]=*p;
    if(plen+en>=sizeof(content))return -1;
    memcpy(content,passwd,plen);
    memcpy(content+plen,entry,en);
    if(yi_ext2_write_path(&fs,"/etc/passwd",content,(uint32_t)(plen+en))!=0)return -1;
    /* home directory plus the usual starter files (.profile, .thmconf) */
    struct yn_ext2_inode home_inode;
    uint32_t home_num=0,created=0;
    if(yn_ext2_lookup(&fs,"/home",&home_inode,&home_num)!=0)return -1;
    if(yn_ext2_mkdir(&fs,home_num,yi_new_user,&created)!=0)return -1;
    if(yi_write_usual_home_files(&fs,yi_new_user)!=0)return -1;
    /* optional password, same /etc/userpw format regpw writes */
    if(yi_new_pass[0]){
        size_t pwlen=0;
        struct yn_ext2_inode pwinode;
        uint32_t pwinum=0;
        if(yn_ext2_lookup(&fs,"/etc/userpw",&pwinode,&pwinum)==0){
            if(pwinode.size>=sizeof(passwd))return -1;
            if(yn_ext2_read_file(&fs,&pwinode,0,passwd,pwinode.size)!=0)return -1;
            pwlen=pwinode.size;
        }
        uint32_t lo,hi;
        __asm__ volatile("rdtsc":"=a"(lo),"=d"(hi));
        uint64_t seed[2]={(uint64_t)lo|((uint64_t)hi<<32),
                          (uint64_t)yi_target_root_start<<32|yi_new_pass[0]|(un<<8)};
        uint8_t digest[32];
        sha256((const uint8_t *)seed,sizeof(seed),digest);
        static const char hexd[]="0123456789abcdef";
        char salt[17],hash[65];
        for(unsigned i=0;i<8u;i++){salt[i*2u]=hexd[digest[i]>>4];salt[i*2u+1u]=hexd[digest[i]&15u];}
        salt[16]=0;
        password_hash(salt,yi_new_pass,hash);
        /* content := old userpw + "user:salt:hash\n" */
        unsigned en2=0;
        if(pwlen+un+84u>=sizeof(content))return -1;
        memcpy(content,passwd,pwlen);
        en2=(unsigned)pwlen;
        for(unsigned i=0;i<un;i++)content[en2++]=yi_new_user[i];
        content[en2++]=':';
        for(unsigned i=0;i<16u;i++)content[en2++]=salt[i];
        content[en2++]=':';
        for(unsigned i=0;i<64u;i++)content[en2++]=hash[i];
        content[en2++]='\n';
        if(yi_ext2_write_path(&fs,"/etc/userpw",content,en2)!=0)return -1;
    }
    return 0;
}
static void yi_start_user_creation(void){
    yi_new_user[0]=yi_new_pass[0]=yi_new_conf[0]=0;
    yi_user_field=0;
    yi_user_button=0;
    yi_user_error=NULL;
}

/* Restart the machine: keyboard-controller reset, CF9 reset, then a triple
   fault as the last resort (same sequence as shd -rs). */
static void yi_reboot(void){
    __asm__ volatile("cli");
    /* Drain pending keyboard-controller output before the reset pulse so
       warm-boot firmware keyboard init does not trip over a stale byte. */
    for(unsigned i=0;i<100000u&&(yn_disk_inb(0x64)&1u);i++)(void)yn_disk_inb(0x60);
    for(unsigned i=0;i<1000000u&&(yn_disk_inb(0x64)&2u);i++)__asm__ volatile("pause");
    yi_out(0x64,0xfeu);
    for(unsigned i=0;i<10000000u;i++){
        if(yn_disk_inb(0x64)&1u)(void)yn_disk_inb(0x60);
        __asm__ volatile("pause");
    }
    yi_out(0xcf9,0x06u);
    for(unsigned i=0;i<10000000u;i++){
        if(yn_disk_inb(0x64)&1u)(void)yn_disk_inb(0x60);
        __asm__ volatile("pause");
    }
    struct {uint16_t limit;uint64_t base;} __attribute__((packed)) empty={0,0};
    __asm__ volatile("lidt %0; int3"::"m"(empty));
    for(;;)__asm__ volatile("cli; hlt");
}

/* (Re)load primaries + logicals into yi_slots; also fills parts[]. */
static int yi_reload_slots(uint8_t channel,uint8_t drive,
                           struct yn_mbr_partition *parts){
    uint64_t total=0;
    int result=yn_mbr_load_slots(channel,drive,parts,yi_slots,8u,
                                 &yi_slot_count,&total);
    if(result!=YN_MBR_OK)yi_slot_count=0;
    return result;
}

static void yn_installer_ui(const uint8_t *image,uint32_t image_size){
    struct yn_detected_disk disks[YN_DISK_MAX];
    struct yn_mbr_partition parts[YN_MBR_PARTITIONS]={{0}};
    unsigned disk_count=yn_disk_detect(disks),page=0,choice=0,selected=0;
    unsigned root=YN_MBR_PARTITIONS,boot=YN_MBR_PARTITIONS,part_choice=0,confirm_action=0;
    int table_ok=0;
    yi_confirm_choice=1;yi_success=0;yi_update_mode=0;
    for(unsigned i=0;i<disk_count;i++)
        if(disks[i].channel==0u&&disks[i].drive==0u)yi_detect_installed(0u,0u);
    yi_palette();
    yi_screen(page,choice,disks,disk_count,selected,image!=NULL,parts,table_ok,root,boot,confirm_action);
    for(;;){
        int k=keyboard_poll_key();
        if(k<0){__asm__ volatile("pause");continue;}
        if(k==27){
            if(page==8){yi_success=1;yi_result_text="Installation complete.";page=5;}
            else if(page==5){page=yi_return_page;choice=0;}
            else if(page==7){page=confirm_action==2u?4u:(confirm_action==1u?4u:2u);yi_confirm_choice=1;}
            else if(page==4){page=2;choice=1;}
            else if(page==2){page=1;choice=selected;}
            else if(page==1){page=0;choice=0;}
        }else if((page==0||page==2)&&(k==KEY_UP||k==KEY_DOWN)){
            choice^=1u;
        }else if(page==0&&(k==KEY_LEFT||k==KEY_RIGHT)){
            choice^=1u;
        }else if(page==1&&(k==KEY_UP||k==KEY_DOWN)&&disk_count){
            if(k==KEY_UP)choice=choice?choice-1u:disk_count-1u;
            else choice=(choice+1u)%disk_count;
        }else if(page==4&&(k==KEY_UP||k==KEY_DOWN)){
            unsigned nav_slots=table_ok&&yi_slot_count?yi_slot_count:8u;
            unsigned total_choices=nav_slots+6u;
            choice=(choice+(k==KEY_DOWN?1u:total_choices-1u))%total_choices;
            /* The highlighted partition is the target of Delete/Use-as
               actions, even if Enter was not pressed on its row first. */
            if(choice<nav_slots)part_choice=choice;
        }else if(page==7&&(k==KEY_UP||k==KEY_DOWN||k==KEY_LEFT||k==KEY_RIGHT)){
            yi_confirm_choice^=1u;
        }else if(page==7&&(k=='\n'||k=='\r')){
            if(yi_confirm_choice){ /* Cancel */
                page=confirm_action==2u?4u:(confirm_action==1u?4u:2u);
            }else{ /* Do it */
                int result;
                if(confirm_action==2u){
                    /* Act on exactly the slot the confirm screen showed. */
                    if(yi_confirm_part>=yi_slot_count){
                        result=YN_MBR_ERR_PARTITION;
                    }else{
                        const struct yn_mbr_slot *slot=&yi_slots[yi_confirm_part];
                        if(slot->is_logical){
                            result=yn_mbr_delete_logical(disks[selected].channel,
                                                         disks[selected].drive,slot);
                        }else{
                            result=yn_mbr_delete_partition(disks[selected].channel,
                                                           disks[selected].drive,
                                                           slot->primary_index);
                            if(result==YN_MBR_OK){
                                if(root==slot->primary_index)root=YN_MBR_PARTITIONS;
                                if(boot==slot->primary_index)boot=YN_MBR_PARTITIONS;
                            }
                        }
                        if(result==YN_MBR_OK){
                            part_choice=yi_confirm_part;
                            result=yi_reload_slots(disks[selected].channel,
                                                   disks[selected].drive,parts);
                            table_ok=result==YN_MBR_OK;
                            if(part_choice>=yi_slot_count)part_choice=0;
                        }
                    }
                    yi_result(result,4);
                    page=5;
                }else if(confirm_action==3u){
                    /* In-place update: preserve accounts/homes, rewrite the
                       whole disk image, then restore them. No user-creation
                       step: the preserved accounts already exist. */
                    yi_preserve_installed(0,0,disks[selected].channel,disks[selected].drive);
                    yi_screen(6,0,disks,disk_count,selected,image!=NULL,parts,table_ok,root,boot,confirm_action);
                    result=yn_mbr_install_image(disks[selected].channel,disks[selected].drive,image,image_size);
                    if(result==YN_MBR_OK){
                        uint32_t gs=0,gc=0;
                        if(yi_image_partition(image,image_size,YN_MBR_PARTITION_TYPE,&gs,&gc)){
                            yi_target_root_start=gs;
                            yi_target_root_sectors=gc;
                            yi_target_channel=disks[selected].channel;
                            yi_target_drive=disks[selected].drive;
                            yi_restore_preserved();
                            yi_success=1;
                            yi_result_text=yi_preserved_count
                                ? "Update complete; accounts and /home preserved."
                                : "Update complete.";
                        }else{ yi_result(YN_MBR_ERR_IMAGE,2); }
                    }else{ yi_result(result,2); }
                    page=5;
                }else if(confirm_action==0u){
                    /* Save accounts/homes before the whole-disk image write. */
                    yi_preserve_installed(0,0,disks[selected].channel,disks[selected].drive);
                    yi_screen(6,0,disks,disk_count,selected,image!=NULL,parts,table_ok,root,boot,confirm_action);
                    result=yn_mbr_install_image(disks[selected].channel,disks[selected].drive,image,image_size);
                    if(result==YN_MBR_OK){
                        uint32_t gs=0,gc=0;
                        if(yi_image_partition(image,image_size,YN_MBR_PARTITION_TYPE,&gs,&gc)){
                            yi_target_root_start=gs;
                            yi_target_root_sectors=gc;
                            yi_target_channel=disks[selected].channel;
                            yi_target_drive=disks[selected].drive;
                            yi_restore_preserved();
                            yi_start_user_creation();
                            page=8;
                        }else{ yi_result(result,2); page=5; }
                    }else{ yi_result(result,2); page=5; }
                }else{
                    uint32_t root_start=parts[root].start,boot_start=parts[boot].start;
                    uint32_t root_sectors=parts[root].sectors;
                    /* Save the old root's accounts/homes before overwriting. */
                    yi_preserve_installed(root_start,root_sectors,
                                          disks[selected].channel,disks[selected].drive);
                    yi_screen(6,0,disks,disk_count,selected,image!=NULL,parts,table_ok,root,boot,confirm_action);
                    result=yn_mbr_install_partition(disks[selected].channel,disks[selected].drive,image,image_size,root,boot);
                    if(result==YN_MBR_OK){
                        result=yi_reload_slots(disks[selected].channel,
                                               disks[selected].drive,parts);
                        table_ok=result==YN_MBR_OK;
                        if(table_ok)for(unsigned i=0;i<yi_slot_count;i++){
                            if(yi_slots[i].is_logical)continue;
                            if(yi_slots[i].part.start==root_start)root=yi_slots[i].primary_index;
                            if(yi_slots[i].part.start==boot_start)boot=yi_slots[i].primary_index;
                        }
                    }
                    if(result==YN_MBR_OK){
                        yi_target_root_start=root_start;
                        yi_target_root_sectors=root_sectors;
                        yi_target_channel=disks[selected].channel;
                        yi_target_drive=disks[selected].drive;
                        yi_restore_preserved();
                        yi_start_user_creation();
                        page=8;
                    }else{ yi_result(result,4); page=5; }
                }
            }
        }else if(page==5&&yi_success&&(k=='\n'||k=='\r')){
            yi_reboot();
        }else if(page==8&&(k==KEY_UP||k==KEY_DOWN)){
            yi_user_field=(yi_user_field+(k==KEY_DOWN?1u:3u))%4u;
        }else if(page==8&&yi_user_field==3u&&(k==KEY_LEFT||k==KEY_RIGHT)){
            yi_user_button^=1u;
        }else if(page==8&&(k==8||k==127)){
            char *t=yi_user_field==0?yi_new_user:yi_user_field==1?yi_new_pass:yi_user_field==2?yi_new_conf:NULL;
            if(t){unsigned n=yi_length(t);if(n)t[n-1]=0;}
            yi_user_error=NULL;
        }else if(page==8&&k>31&&k<127){
            char *t=yi_user_field==0?yi_new_user:yi_user_field==1?yi_new_pass:yi_user_field==2?yi_new_conf:NULL;
            if(t){
                unsigned cap=yi_user_field==0?sizeof(yi_new_user):sizeof(yi_new_pass);
                unsigned n=yi_length(t);
                if(n+1u<cap){t[n]=(char)k;t[n+1]=0;}
            }
            yi_user_error=NULL;
        }else if(page==8&&(k=='\n'||k=='\r')){
            if(yi_user_field<3u){
                yi_user_field++;
            }else if(yi_user_button){ /* Skip */
                yi_success=1;
                yi_result_text="Installation complete.";
                page=5;
            }else{
                if(!yi_new_user[0]){
                    yi_user_error="Enter a username.";
                }else if(strcmp(yi_new_pass,yi_new_conf)){
                    yi_user_error="Passwords do not match.";
                }else{
                    int rc=yi_create_user_on_target();
                    if(rc==0){
                        yi_success=1;
                        yi_result_text="Installation complete. User created.";
                        page=5;
                    }else if(rc==-2){
                        yi_user_error="That user already exists.";
                    }else if(rc==-3){
                        yi_user_error="Username: letters, digits, '_' or '-'.";
                    }else{
                        yi_success=1;
                        yi_result_text="Installation complete, but the user could not be created.";
                        page=5;
                    }
                }
            }
        }else if(k=='\n'||k=='\r'){
            if(page==0){
                if(choice==1)yi_reboot();
                else{page=1;choice=0;}
            }
            else if(page==1&&disk_count){
                selected=choice;
                /* The Update section replaces the partition choices only
                   for an outdated install on the primary-master disk. */
                yi_update_mode=(yi_installed_state==1&&
                                disks[selected].channel==0u&&disks[selected].drive==0u);
                page=2;choice=0;
            }
            else if(page==2&&image&&disks[selected].channel==0u&&disks[selected].drive==0u){
                if(yi_update_mode){
                    confirm_action=choice==0u?3u:0u; /* Update now / fresh erase */
                    yi_confirm_choice=1; /* default focus on Cancel */
                    page=7;
                }else if(choice==0){confirm_action=0;page=7;}
                else{
                    page=4;choice=0;part_choice=0;root=boot=YN_MBR_PARTITIONS;
                    table_ok=yi_reload_slots(disks[selected].channel,
                                                 disks[selected].drive,parts)==YN_MBR_OK;
                    if(!table_ok)for(unsigned i=0;i<YN_MBR_PARTITIONS;i++)parts[i]=(struct yn_mbr_partition){0};
                }
                yi_confirm_choice=1;
            }else if(page==4&&disks[selected].channel==0u&&disks[selected].drive==0u){
                unsigned nav_slots=table_ok&&yi_slot_count?yi_slot_count:8u;
                unsigned action=choice>=nav_slots?choice-nav_slots:0u;
                if(choice<nav_slots){part_choice=choice;}
                else if(action==0u||action==1u){
                    uint32_t start=0,source_start=0,source_sectors=0;
                    int valid=yi_image_partition(image,image_size,YN_MBR_PARTITION_TYPE,&source_start,&source_sectors);
                    int result=YN_MBR_ERR_IMAGE;
                    if(action==0u&&valid)result=yn_mbr_create_root_partition(disks[selected].channel,disks[selected].drive,source_sectors,&start);
                    else if(action==1u)result=yn_mbr_create_boot_partition(disks[selected].channel,disks[selected].drive,&start);
                    yi_result(result,4);
                    if(result==YN_MBR_OK){
                        result=yi_reload_slots(disks[selected].channel,
                                               disks[selected].drive,parts);
                        table_ok=result==YN_MBR_OK;
                        if(table_ok){
                            for(unsigned i=0;i<yi_slot_count;i++){
                                if(yi_slots[i].is_logical)continue;
                                if(yi_slots[i].part.start==start){
                                    if(action==0u)root=yi_slots[i].primary_index;else boot=yi_slots[i].primary_index;
                                    part_choice=i;
                                }
                            }
                        }else{
                            yi_result(result,4);
                            page=5;
                        }
                    }else page=5;
                }else if(action==2u){
                    if(table_ok&&part_choice<yi_slot_count&&yi_slots[part_choice].part.type){
                        confirm_action=2;yi_confirm_part=part_choice;page=7;yi_confirm_choice=1;
                    }
                }else if(action==3u){
                    if(table_ok&&part_choice<yi_slot_count&&!yi_slots[part_choice].is_logical&&
                       yi_slots[part_choice].part.type==YN_MBR_PARTITION_TYPE)
                        root=yi_slots[part_choice].primary_index;
                }else if(action==4u){
                    if(table_ok&&part_choice<yi_slot_count&&!yi_slots[part_choice].is_logical&&
                       yi_slots[part_choice].part.type==YN_MBR_FAT16_TYPE)
                        boot=yi_slots[part_choice].primary_index;
                }else if(action==5u&&table_ok&&root<YN_MBR_PARTITIONS&&boot<YN_MBR_PARTITIONS&&image){
                    confirm_action=1;page=7;yi_confirm_choice=1;
                }
            }
        }else continue;
        yi_screen(page,choice,disks,disk_count,selected,image!=NULL,parts,table_ok,root,boot,confirm_action);
    }
}
#endif
