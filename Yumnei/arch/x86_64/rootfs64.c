#include "rootfs64.h"
#include "ata64.h"
#include "../../kernel/fs/ext2.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SECTOR_SIZE 512u

static struct yn_ext2 rootfs;
static uint32_t partition_lba,partition_sectors;
static int mounted;
static char cwd[YN_EXT2_PATH_MAX]="/home/root";

static int disk_read_block(void *context,uint32_t block,void *buffer,size_t length){
    (void)context;
    if(length!=1024u||block>partition_sectors/2u)return -1;
    uint64_t lba=(uint64_t)partition_lba+(uint64_t)block*2u;
    if(lba+2u>partition_lba+partition_sectors)return -1;
    return yn_ata64_read((uint32_t)lba,2u,buffer);
}
static int disk_write_block(void *context,uint32_t block,const void *buffer,size_t length){
    (void)context;
    if(length!=1024u||block>partition_sectors/2u)return -1;
    uint64_t lba=(uint64_t)partition_lba+(uint64_t)block*2u;
    if(lba+2u>partition_lba+partition_sectors)return -1;
    return yn_ata64_write((uint32_t)lba,2u,buffer);
}
static char home[YN_EXT2_PATH_MAX]="/home/root";
void yn_rootfs_set_home(const char *user){
    if(!user||!*user||strlen(user)>31u)return;
    strcpy(home,"/home/");strcat(home,user);
}
const char *yn_rootfs_home(void){return home;}
static int normalize(const char *input,char *out,size_t cap){
    if(!input||!out||!cap)return -1;
    char joined[YN_EXT2_PATH_MAX];
    if(input[0]=='-'&&input[1]=='|'&&(!input[2]||input[2]=='/')) { /* -| is the home directory */
        if(strlen(home)+strlen(input+2)>=sizeof(joined))return -1;strcpy(joined,home);strcat(joined,input+2);
    } else if(input[0]=='/') { if(strlen(input)>=sizeof(joined))return -1;strcpy(joined,input); }
    else { size_t a=strlen(cwd),b=strlen(input);if(a+b+2>sizeof(joined))return -1;strcpy(joined,cwd);if(a>1)strcat(joined,"/");strcat(joined,input); }
    char *parts[64];size_t count=0;char *p=joined;
    while(*p){while(*p=='/')p++;if(!*p)break;char *start=p;while(*p&&*p!='/')p++;if(*p)*p++=0;
        if(!strcmp(start,"."))continue;
        if(!strcmp(start,"..")){if(count)count--;continue;}
        if(count==64)return -1;parts[count++]=start;
    }
    size_t used=0;out[used++]='/';
    for(size_t i=0;i<count;i++){size_t n=strlen(parts[i]);if(used+n+(i+1<count?1:0)>=cap)return -1;memcpy(out+used,parts[i],n);used+=n;if(i+1<count)out[used++]='/';}
    out[used]=0;return 0;
}
int yn_rootfs_init(void){
    mounted=0;
    if(yn_ata64_init()!=0)return -1;
    uint8_t mbr[SECTOR_SIZE];if(yn_ata64_read(0,1,mbr)!=0||mbr[510]!=0x55||mbr[511]!=0xaa)return -1;
    int found=0;
    for(unsigned i=0;i<4;i++){const uint8_t *p=mbr+446+i*16;uint8_t type=p[4];uint32_t start=(uint32_t)p[8]|((uint32_t)p[9]<<8)|((uint32_t)p[10]<<16)|((uint32_t)p[11]<<24);uint32_t count=(uint32_t)p[12]|((uint32_t)p[13]<<8)|((uint32_t)p[14]<<16)|((uint32_t)p[15]<<24);
        if(type==0x83&&start&&count){partition_lba=start;partition_sectors=count;found=1;break;}}
    if(!found)return -1;
    if(yn_ext2_mount(&rootfs,disk_read_block,disk_write_block,NULL,partition_sectors/2u)!=0)return -1;
    struct yn_ext2_inode root;
    if(yn_ext2_lookup(&rootfs,"/",&root,NULL)!=0)return -1;
    mounted=1;return 0;
}
int yn_rootfs_read(const char *path,void *buffer,size_t capacity,size_t *size_out){
    if(size_out)*size_out=0;if(!mounted||!buffer)return -1;
    char full[YN_EXT2_PATH_MAX];if(normalize(path,full,sizeof(full))!=0)return -1;
    struct yn_ext2_inode inode;if(yn_ext2_lookup(&rootfs,full,&inode,NULL)!=0||inode.size>capacity)return -1;
    if(yn_ext2_read_file(&rootfs,&inode,0,buffer,inode.size)!=0)return -1;
    if(size_out)*size_out=inode.size;return 0;
}
int yn_rootfs_write(const char *path,const void *buffer,size_t length){
    if(!mounted||(!buffer&&length))return -1;
    char full[YN_EXT2_PATH_MAX];
    if(normalize(path,full,sizeof(full))!=0)return -1;
    struct yn_ext2_inode inode;
    uint32_t inode_number=0;
    if(yn_ext2_lookup(&rootfs,full,&inode,&inode_number)!=0){
        /* New file: create it inside its existing parent directory. */
        char *slash=NULL;for(char *c=full;*c;c++)if(*c=='/')slash=c;
        if(!slash||!slash[1])return -1;
        const char *name=slash+1;*slash=0;
        struct yn_ext2_inode parent;uint32_t parent_number=0;
        if(yn_ext2_lookup(&rootfs,slash==full?"/":full,&parent,&parent_number)!=0||
           yn_ext2_create_file(&rootfs,parent_number,name,&inode_number)!=0)return -1;
    }
    return yn_ext2_write_file(&rootfs,inode_number,buffer,length);
}
struct list_ctx {yn_rootfs_visit_fn visit;void *context;};
static int ext2_visit(void *opaque,const struct yn_ext2_dirent *entry){
    struct list_ctx *ctx=opaque;
    if(!strcmp(entry->name,".")||!strcmp(entry->name,".."))return 0;
    return ctx->visit(ctx->context,entry->name,0);
}
int yn_rootfs_list(const char *path,yn_rootfs_visit_fn visit,void *context){
    if(!mounted||!visit)return -1;char full[YN_EXT2_PATH_MAX];if(normalize(path,full,sizeof(full))!=0)return -1;
    struct yn_ext2_inode inode;if(yn_ext2_lookup(&rootfs,full,&inode,NULL)!=0)return -1;
    struct list_ctx ctx={visit,context};int rc=yn_ext2_list_dir(&rootfs,&inode,ext2_visit,&ctx);if(rc<0)return -1;
    return 0;
}
const char *yn_rootfs_cwd(void){return cwd;}
int yn_rootfs_chdir(const char *path){
    char full[YN_EXT2_PATH_MAX];if(!mounted||normalize(path,full,sizeof(full))!=0)return -1;
    struct yn_ext2_inode inode;if(yn_ext2_lookup(&rootfs,full,&inode,NULL)!=0||(inode.mode&0xf000u)!=0x4000u)return -1;
    strcpy(cwd,full);return 0;
}

int yn_rootfs_exists(const char *path){
    char full[YN_EXT2_PATH_MAX];struct yn_ext2_inode inode;
    return mounted&&normalize(path,full,sizeof(full))==0&&yn_ext2_lookup(&rootfs,full,&inode,NULL)==0;
}

int yn_rootfs_mkdir(const char *path){
    char full[YN_EXT2_PATH_MAX];struct yn_ext2_inode inode;uint32_t parent=0,number=0;
    if(!mounted||!path||!*path||normalize(path,full,sizeof(full))!=0)return -1;
    if(yn_ext2_lookup(&rootfs,full,&inode,NULL)==0)return -1;
    char *slash=NULL;for(char *q=full;*q;q++)if(*q=='/')slash=q;
    if(!slash||!slash[1])return -1;
    *slash=0;
    if(yn_ext2_lookup(&rootfs,slash==full?"/":full,&inode,&parent)!=0)return -1;
    return yn_ext2_mkdir(&rootfs,parent,slash+1,&number);
}
