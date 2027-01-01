#include "rootfs64.h"
#include "ata64.h"
#include "media64.h"
#include "ahci64.h"
#include "../../kernel/fs/ext2.h"
#include "../../kernel/fs/iso9660.h"
#include "../../kernel/fs/fat.h"
#include "../../kernel/drivers/console.h"
#include "../../kernel/drivers/keyboard.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SECTOR_SIZE 512u

static struct yn_ext2 rootfs;
static uint32_t partition_lba,partition_sectors;
static int mounted;
static char cwd[YN_EXT2_PATH_MAX]="/home/root";
/* Read-only removable media mounted by mntu (CD via ATAPI, USB via xHCI). */
enum { MEDIA_NONE = 0, MEDIA_ISO = 1, MEDIA_FAT = 2 };
static struct yn_iso9660 media_iso;
static struct yn_fat media_fat;
static char media_mount[YN_EXT2_PATH_MAX];
static int media_mounted;
static int media_kind;
static yn_media_read_fn media_reader;
static void *media_context;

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
static int device_path(const char *path)
{
    return !strcmp(path, "/dev/console") || !strcmp(path, "/dev/null") ||
           !strcmp(path, "/dev/zero");
}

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
int yn_rootfs_normalize(const char *path,char *out,size_t capacity){
    return normalize(path,out,capacity);
}
int yn_rootfs_init(void){
    mounted=0;
    media_mounted=0;media_kind=MEDIA_NONE;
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
static int media_relative(const char *full, char *relative, size_t capacity)
{
    if (!media_mounted) return 0;
    size_t prefix = strlen(media_mount);
    if (strncmp(full, media_mount, prefix) != 0) return 0;
    if (full[prefix] && full[prefix] != '/') return 0;
    const char *p = full + prefix;
    if (*p == '/') ++p;
    if (strlen(p) >= capacity) return -1;
    memcpy(relative, p, strlen(p) + 1u);
    return 1;
}
static int media_is_dir(const char *relative)
{
    if (media_kind == MEDIA_ISO) {
        struct yn_iso9660_entry entry;
        return yn_iso9660_lookup(&media_iso, relative, &entry) == 0 &&
               (entry.flags & 0x02u);
    }
    if (media_kind == MEDIA_FAT) {
        struct yn_fat_entry entry;
        return yn_fat_lookup(&media_fat, relative, &entry) == 0 && entry.is_directory;
    }
    return 0;
}
static int mountpoint_rejected(const char *full)
{
    /* Never shadow the program directory, homes or system directories. */
    static const char *const rejected[] = {"/exf", "/home", "/etc", "/dev", "/sys", "/proc"};
    if (!strcmp(full, "/")) return 1;
    for (unsigned i = 0; i < sizeof(rejected) / sizeof(rejected[0]); ++i) {
        size_t n = strlen(rejected[i]);
        if (!strncmp(full, rejected[i], n) && (!full[n] || full[n] == '/')) return 1;
    }
    return 0;
}
int yn_rootfs_mount_media(const char *device, const char *mountpoint)
{
    char mount_full[YN_EXT2_PATH_MAX];
    if (!mounted || !device || !*device || !mountpoint) return -4;
    if (media_mounted) return -5;
    if (normalize(mountpoint, mount_full, sizeof(mount_full)) != 0) return -4;
    if (mountpoint_rejected(mount_full)) return -4;
    struct yn_ext2_inode mount_inode;
    if (yn_ext2_lookup(&rootfs, mount_full, &mount_inode, NULL) != 0 ||
        (mount_inode.mode & 0xf000u) != 0x4000u) {
        /* Convenience: auto-create a missing single-level mount point under
           /mnt (e.g. /mnt/cd) so users need not run dircrt first. */
        if (!strncmp(mount_full, "/mnt/", 5) && !strchr(mount_full + 5, '/')) {
            if (yn_rootfs_mkdir(mount_full) != 0) return -4;
            if (yn_ext2_lookup(&rootfs, mount_full, &mount_inode, NULL) != 0 ||
                (mount_inode.mode & 0xf000u) != 0x4000u) return -4;
        } else {
            return -4;
        }
    }
    yn_media_read_fn reader = NULL;
    void *context = NULL;
    int kind = 0;
    uint32_t size = 0;
    int rc = yn_media_open(device, &reader, &context, &kind, &size);
    if (rc != 0) return rc != -2 ? -2 : -2;
    if (yn_iso9660_mount(&media_iso, reader, context, size) == 0) {
        media_kind = MEDIA_ISO;
    } else {
        int ok = yn_fat_mount(&media_fat, reader, context, size, 0) == 0;
        if (!ok) {
            /* MBR-partitioned stick: try each partition as FAT. */
            uint8_t mbr[512];
            if (reader(context, 0, mbr, sizeof(mbr)) == 0 &&
                mbr[510] == 0x55u && mbr[511] == 0xaau) {
                for (unsigned i = 0; i < 4u && !ok; ++i) {
                    const uint8_t *part = mbr + 446u + i * 16u;
                    uint32_t lba = (uint32_t)part[8] | ((uint32_t)part[9] << 8) |
                                   ((uint32_t)part[10] << 16) | ((uint32_t)part[11] << 24);
                    if (part[4] && lba &&
                        yn_fat_mount(&media_fat, reader, context, size, lba * 512u) == 0)
                        ok = 1;
                }
            }
        }
        if (!ok) return -3;
        media_kind = MEDIA_FAT;
    }
    media_reader = reader;
    media_context = context;
    memcpy(media_mount, mount_full, strlen(mount_full) + 1u);
    media_mounted = 1;
    return 0;
}
int yn_rootfs_unmount_media(void)
{
    if (!media_mounted) return -1;
    media_mounted = 0;
    media_kind = MEDIA_NONE;
    media_mount[0] = 0;
    return 0;
}
struct update_entry { char name[256]; uint32_t size; };
struct update_list_context { unsigned *count; struct update_entry *entries; };
static int update_collect(void *opaque, const char *name, uint32_t size)
{
    struct update_list_context *list = opaque;
    (void)size;
    if (*list->count >= 128u || strlen(name) >= 256u) return 1;
    struct update_entry *entry = &list->entries[*list->count];
    memcpy(entry->name, name, strlen(name) + 1u);
    entry->size = size;
    ++*list->count;
    return 0;
}
static uint8_t updater_buffer[65536];
/* Files owned by ypt-installed packages: an OS update must leave them
   byte-identical instead of overwriting them with the media versions. */
static char upd_keep[256][256];
static unsigned upd_keep_count;
static int upd_is_kept(const char *target){
    const char *rel=target[0]=='/'?target+1:target;
    if(!strcmp(rel,"var/lib/ypt/installed.json"))return 1;
    for(unsigned i=0;i<upd_keep_count;i++)
        if(!strcmp(upd_keep[i],rel))return 1;
    return 0;
}
static void upd_load_keep_list(void){
    static char db[32768];
    size_t size=0;
    upd_keep_count=0;
    if(yn_rootfs_read("/var/lib/ypt/installed.json",db,sizeof(db)-1u,&size)!=0)return;
    db[size]=0;
    const char *p=db,*end=db+size;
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
            p++;
            unsigned at=0;
            while(p<end&&*p!='"'&&at+1u<sizeof(upd_keep[0]))upd_keep[upd_keep_count][at++]=*p++;
            if(p<end&&*p=='"')p++;
            upd_keep[upd_keep_count][at]=0;
            if(at&&upd_keep_count<256u)upd_keep_count++;
        }
        if(p<end&&*p==']')p++;
    }
}
static int update_copy_directory(const char *source_path, const char *target_path,
                                 unsigned depth)
{
    if (depth > 7u) return -1;
    static struct update_entry entries[8][128];
    unsigned count = 0;
    struct update_list_context context = {&count, entries[depth]};
    if (yn_rootfs_list(source_path, update_collect, &context) != 0) return -1;
    for (unsigned i = 0; i < count; ++i) {
        char source[YN_EXT2_PATH_MAX], target[YN_EXT2_PATH_MAX], relative[YN_EXT2_PATH_MAX];
        size_t mount_n = strlen(media_mount);
        size_t source_n = strlen(source_path), name_n = strlen(entries[depth][i].name);
        size_t target_n = strlen(target_path);
        if (source_n + name_n + 2u >= sizeof(source) ||
            target_n + name_n + 2u >= sizeof(target)) return -1;
        memcpy(source, source_path, source_n);
        if (source_n && source[source_n - 1u] != '/') source[source_n++] = '/';
        memcpy(source + source_n, entries[depth][i].name, name_n + 1u);
        memcpy(target, target_path, target_n);
        if (target_n && target[target_n - 1u] != '/') target[target_n++] = '/';
        memcpy(target + target_n, entries[depth][i].name, name_n + 1u);
        /* source is an absolute path through the mountpoint. */
        if (media_relative(source, relative, sizeof(relative)) == 1 &&
            media_is_dir(relative)) {
            if (yn_rootfs_mkdir(target) != 0 && !yn_rootfs_exists(target)) return -1;
            if (update_copy_directory(source, target, depth + 1u) != 0) return -1;
        } else {
            size_t rel_n = strlen(relative);
            (void)mount_n; (void)rel_n;
            if (upd_is_kept(target)) continue; /* ypt-owned: leave untouched */
            size_t size = 0;
            if (yn_rootfs_read(source, updater_buffer, sizeof(updater_buffer), &size) != 0)
                continue; /* larger than the bounce buffer, or unreadable */
            if (yn_rootfs_write(target, updater_buffer, size) != 0) return -1;
        }
    }
    return 0;
}
int yn_rootfs_update_from_media(const char *mountpoint)
{
    if (!mounted || !media_mounted) return -1;
    char mounted_path[YN_EXT2_PATH_MAX];
    if (normalize(mountpoint, mounted_path, sizeof(mounted_path)) != 0 ||
        strcmp(mounted_path, media_mount) != 0) return -1;
    upd_load_keep_list();
    static const char *const system_dirs[] = {"exf", "ess", "etc", "var"};
    for (unsigned i = 0; i < sizeof(system_dirs) / sizeof(system_dirs[0]); ++i) {
        char source_dir[YN_EXT2_PATH_MAX], target_dir[YN_EXT2_PATH_MAX];
        size_t mount_n = strlen(media_mount), dir_n = strlen(system_dirs[i]);
        if (mount_n + dir_n + 2u >= sizeof(source_dir)) return -1;
        memcpy(source_dir, media_mount, mount_n);
        if (mount_n > 1u) source_dir[mount_n++] = '/';
        memcpy(source_dir + mount_n, system_dirs[i], dir_n + 1u);
        target_dir[0] = '/';
        memcpy(target_dir + 1u, system_dirs[i], dir_n + 1u);
        char relative[YN_EXT2_PATH_MAX];
        if (media_relative(source_dir, relative, sizeof(relative)) != 1 ||
            !media_is_dir(relative)) continue;
        if (yn_rootfs_mkdir(target_dir) != 0 && !yn_rootfs_exists(target_dir)) return -1;
        if (update_copy_directory(source_dir, target_dir, 0u) != 0) return -1;
    }
    return 0;
}
int yn_rootfs_read(const char *path,void *buffer,size_t capacity,size_t *size_out){
    if(size_out)*size_out=0;
    if(!mounted||(!buffer&&capacity))return -1;
    char full[YN_EXT2_PATH_MAX];if(normalize(path,full,sizeof(full))!=0)return -1;
{
        char relative[YN_EXT2_PATH_MAX];
        int in_media = media_relative(full, relative, sizeof(relative));
        if (in_media < 0) return -1;
        if (in_media) {
            if (media_kind == MEDIA_ISO)
                return yn_iso9660_read_file(&media_iso, relative, buffer, capacity, size_out);
            if (media_kind == MEDIA_FAT)
                return yn_fat_read_file(&media_fat, relative, buffer, capacity, size_out);
            return -1;
        }
    }
    if(!strcmp(full, "/dev/null"))return 0;
    if(!strcmp(full, "/dev/zero")){
        if(capacity)memset(buffer, 0, capacity);
        if(size_out)*size_out=capacity;
        return 0;
    }
    if(!strcmp(full, "/dev/console")){
        if(!capacity)return 0;
        ((char *)buffer)[0]=keyboard_getchar();
        if(size_out)*size_out=1;
        return 0;
    }
    struct yn_ext2_inode inode;if(yn_ext2_lookup(&rootfs,full,&inode,NULL)!=0||inode.size>capacity)return -1;
    if(yn_ext2_read_file(&rootfs,&inode,0,buffer,inode.size)!=0)return -1;
    if(size_out)*size_out=inode.size;return 0;
}
int yn_rootfs_write(const char *path,const void *buffer,size_t length){
    if(!mounted||(!buffer&&length))return -1;
    char full[YN_EXT2_PATH_MAX];
    if(normalize(path,full,sizeof(full))!=0)return -1;
{
        char relative[YN_EXT2_PATH_MAX];
        int in_media = media_relative(full, relative, sizeof(relative));
        if (in_media < 0 || in_media) return -1; /* media is read-only */
    }
    if(!strcmp(full, "/dev/null")||!strcmp(full, "/dev/zero"))return 0;
    if(!strcmp(full, "/dev/console")){
        for(size_t i=0;i<length;i++)console_write_char(((const char *)buffer)[i]);
        return 0;
    }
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

#define REMOVE_DEPTH_MAX 16u
#define REMOVE_NAMES_SIZE 4096u
static char remove_names[REMOVE_DEPTH_MAX][REMOVE_NAMES_SIZE];
struct remove_name_list {char *buffer;size_t used,capacity;};
static int collect_remove_name(void *opaque,const char *name,uint32_t size){
    struct remove_name_list *list=opaque;
    size_t n=strlen(name)+1u;
    (void)size;
    if(n>list->capacity-list->used)return -1;
    memcpy(list->buffer+list->used,name,n);
    list->used+=n;
    return 0;
}
static int remove_normalized(const char *full,int recursive,unsigned depth){
    if(depth>=REMOVE_DEPTH_MAX)return -1;
    struct yn_ext2_inode inode;uint32_t number=0;
    if(yn_ext2_lookup(&rootfs,full,&inode,&number)!=0)return -1;
    int directory=(inode.mode&0xf000u)==0x4000u;
    if(directory&&recursive){
        struct remove_name_list names={remove_names[depth],0,REMOVE_NAMES_SIZE};
        if(yn_rootfs_list(full,collect_remove_name,&names)!=0)return -1;
        size_t at=0;
        while(at<names.used){
            char child[YN_EXT2_PATH_MAX];
            size_t base=strlen(full),name=strlen(names.buffer+at);
            if(base+name+2u>sizeof(child))return -1;
            memcpy(child,full,base);
            if(base>1u)child[base++]='/';
            memcpy(child+base,names.buffer+at,name+1u);
            if(remove_normalized(child,1,depth+1u)!=0)return -1;
            at+=name+1u;
        }
    }
    char parent_path[YN_EXT2_PATH_MAX],name[YN_EXT2_NAME_MAX+1u];
    memcpy(parent_path,full,strlen(full)+1u);
    char *slash=NULL;
    for(char *p=parent_path;*p;p++)if(*p=='/')slash=p;
    if(!slash||!slash[1])return -1;
    if(strlen(slash+1)>YN_EXT2_NAME_MAX)return -1;
    memcpy(name,slash+1,strlen(slash+1)+1u);
    if(slash==parent_path)slash[1]=0;
    else *slash=0;
    struct yn_ext2_inode parent;uint32_t parent_number=0;
    if(yn_ext2_lookup(&rootfs,parent_path,&parent,&parent_number)!=0)return -1;
    return yn_ext2_remove(&rootfs,parent_number,name,directory);
}
int yn_rootfs_remove(const char *path,int recursive){
    char full[YN_EXT2_PATH_MAX];
    if(!mounted||normalize(path,full,sizeof(full))!=0||!strcmp(full,"/")||
       (!strncmp(full,"/sys",4u)&&(!full[4]||full[4]=='/'))||
       (!strncmp(full,"/dev",4u)&&(!full[4]||full[4]=='/')))return -1;
{
        char relative[YN_EXT2_PATH_MAX];
        int in_media = media_relative(full, relative, sizeof(relative));
        if (in_media < 0 || in_media) return -1; /* media is read-only */
    }
    return remove_normalized(full,recursive!=0,0);
}

struct list_ctx {yn_rootfs_visit_fn visit;void *context;};
struct media_list_adapter {yn_rootfs_visit_fn visit;void *context;};
static int media_visit(void *opaque, const char *name, uint32_t size,
                       int is_directory)
{
    struct media_list_adapter *adapter = opaque;
    (void)is_directory;
    return adapter->visit(adapter->context, name, size);
}
static int ext2_visit(void *opaque,const struct yn_ext2_dirent *entry){
    struct list_ctx *ctx=opaque;
    if(!strcmp(entry->name,".")||!strcmp(entry->name,".."))return 0;
    return ctx->visit(ctx->context,entry->name,0);
}
/* ================= block inventory + /ydv device namespace =================
   Synthesized view of live block devices (like /dev + lsblk). Nodes are not
   ext2 files: listing/existence are virtual; mntu accepts /ydv/cd0 etc. */
struct yn_block_node {
    char name[16];
    char kind[10];
    uint64_t sectors;
    char detail[40];
};
#define YN_BLOCK_MAX 24
static struct yn_block_node block_nodes[YN_BLOCK_MAX];
static unsigned block_node_count;
static uint8_t block_mbr[512];

static void block_copy(char *dst,unsigned cap,const char *src){
    unsigned i=0;
    while(src[i]&&i+1u<cap){dst[i]=src[i];i++;}
    dst[i]=0;
}
static void block_add(const char *name,const char *kind,uint64_t sectors,const char *detail){
    if(block_node_count>=YN_BLOCK_MAX)return;
    struct yn_block_node *n=&block_nodes[block_node_count++];
    block_copy(n->name,sizeof(n->name),name);
    block_copy(n->kind,sizeof(n->kind),kind);
    n->sectors=sectors;
    block_copy(n->detail,sizeof(n->detail),detail?detail:"");
}
static const char *block_part_type(uint8_t t){
    switch(t){
        case 0x83: return "linux";
        case 0x0e: case 0x0c: case 0x0b: case 0x06: case 0x01: return "fat";
        case 0x05: case 0x0f: case 0x85: return "extended";
        case 0x82: return "swap";
        default: return "other";
    }
}
static uint32_t block_u32le(const uint8_t *p){
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static void block_add_partitions(const char *disk,
                                 int (*read_sector)(uint32_t lba,void *buf)){
    if(read_sector(0,block_mbr)!=0)return;
    if(block_mbr[510]!=0x55||block_mbr[511]!=0xaa)return;
    for(unsigned i=0;i<4u;i++){
        const uint8_t *e=block_mbr+446u+i*16u;
        uint8_t type=e[4];
        if(!type)continue;
        uint32_t lba=block_u32le(e+8),sec=block_u32le(e+12);
        char name[16],detail[40];
        unsigned n=0;
        while(disk[n]&&n+2u<sizeof(name)){name[n]=disk[n];n++;}
        name[n++]=(char)('1'+i);name[n]=0;
        const char *tn=block_part_type(type);
        unsigned d=0;
        const char *pre="part ";
        while(*pre&&d+1u<sizeof(detail))detail[d++]=*pre++;
        while(*tn&&d+1u<sizeof(detail))detail[d++]=*tn++;
        const char *mid=" lba=";
        while(*mid&&d+12u<sizeof(detail))detail[d++]=*mid++;
        char num[12];unsigned rn=0;uint32_t v=lba;
        if(!v)num[rn++]='0';
        while(v){num[rn++]=(char)('0'+v%10u);v/=10u;}
        while(rn&&d+1u<sizeof(detail))detail[d++]=num[--rn];
        detail[d]=0;
        block_add(name,"part",sec,detail);
    }
}
static int block_scan_ahci_slot; /* used by block_ahci_read0 */
static int block_ide_read0(uint32_t lba,void *buf){
    (void)lba;
    return yn_ata64_read(0,1,buf);
}
static int block_ahci_read0(uint32_t lba,void *buf){
    (void)lba;
    return yn_ahci_read(block_scan_ahci_slot,0,1,buf);
}
static void block_scan(void){
    block_node_count=0;
    /* IDE primary-master root disk (the stateful ata64 driver owns it). */
    if(!yn_ata64_using_ahci()&&yn_ata64_sector_count()>0){
        block_add("hda","disk",yn_ata64_sector_count(),"ATA disk");
        block_add_partitions("hda",block_ide_read0);
    }
    /* AHCI/SATA disks (multi-port safe). */
    int nd=yn_ahci_disk_count();
    for(int s=0;s<nd&&s<6;s++){
        uint64_t sectors=0;int l48=0;char model[41];
        model[0]=0;
        yn_ahci_identify_slot(s,&sectors,&l48,model);
        char name[8];name[0]='s';name[1]='d';name[2]=(char)('a'+s);name[3]=0;
        block_add(name,"disk",sectors,model[0]?model:"SATA disk");
        block_scan_ahci_slot=s;
        block_add_partitions(name,block_ahci_read0);
    }
    if(yn_media_cd_present())block_add("cd0","rom",0,"ATAPI CD/DVD");
    if(yn_media_usb_present())block_add("usb0","usb",0,"USB Mass Storage");
}
static void block_put_str(char **p,size_t *left,const char *s){
    while(*s&&*left>1){**p=*s++;(*p)++;(*left)--;}
}
static void block_put_u64(char **p,size_t *left,uint64_t v){
    char rev[24];unsigned n=0;
    if(!v)rev[n++]='0';
    while(v){rev[n++]=(char)('0'+v%10u);v/=10u;}
    while(n&&*left>1){**p=rev[--n];(*p)++;(*left)--;}
}
int yn_block_inventory(char *out,size_t cap){
    if(!out||cap<64)return -1;
    block_scan();
    char *p=out;size_t left=cap;
    block_put_str(&p,&left,"NAME     TYPE  SIZE        DETAIL\n");
    for(unsigned i=0;i<block_node_count;i++){
        const struct yn_block_node *n=&block_nodes[i];
        block_put_str(&p,&left,n->name);
        unsigned pad=9-(unsigned)strlen(n->name);
        while(pad--&&left>1){*p++=' ';left--;}
        block_put_str(&p,&left,n->kind);
        unsigned kp=5-(unsigned)strlen(n->kind);
        while(kp--&&left>1){*p++=' ';left--;}
        if(n->sectors){
            uint64_t mib=n->sectors/2048u;
            block_put_u64(&p,&left,mib);
            block_put_str(&p,&left,"MiB");
            unsigned used=0;uint64_t t=mib;do{used++;t/=10;}while(t);
            unsigned width=used+3;
            while(width<12&&left>1){*p++=' ';left--;width++;}
        }else{
            block_put_str(&p,&left,"-           ");
        }
        block_put_str(&p,&left,n->detail);
        if(left>1){*p++='\n';left--;}
    }
    if(left<1)return -1;
    *p=0;
    return (int)(p-out);
}
static int ydv_is_path(const char *full){
    if(!strcmp(full,"/ydv"))return 1;
    if(strncmp(full,"/ydv/",5))return 0;
    const char *name=full+5;
    block_scan();
    for(unsigned i=0;i<block_node_count;i++)
        if(!strcmp(block_nodes[i].name,name))return 1;
    return 0;
}

int yn_rootfs_list(const char *path,yn_rootfs_visit_fn visit,void *context){
    if(!mounted||!visit)return -1;char full[YN_EXT2_PATH_MAX];if(normalize(path,full,sizeof(full))!=0)return -1;
    if(!strcmp(full,"/ydv")){
        block_scan();
        for(unsigned i=0;i<block_node_count;i++)
            if(visit(context,block_nodes[i].name,0)!=0)return -1;
        return 0;
    }
{
        char relative[YN_EXT2_PATH_MAX];
        int in_media = media_relative(full, relative, sizeof(relative));
        if (in_media < 0) return -1;
        if (in_media) {
            struct media_list_adapter adapter = {visit, context};
            int rc = media_kind == MEDIA_ISO
                ? yn_iso9660_list(&media_iso, relative, media_visit, &adapter)
                : media_kind == MEDIA_FAT
                ? yn_fat_list(&media_fat, relative, media_visit, &adapter) : -1;
            return rc == 0 ? 0 : -1;
        }
    }
    struct yn_ext2_inode inode;if(yn_ext2_lookup(&rootfs,full,&inode,NULL)!=0)return -1;
    struct list_ctx ctx={visit,context};int rc=yn_ext2_list_dir(&rootfs,&inode,ext2_visit,&ctx);if(rc!=0)return -1;
    if(!strcmp(full, "/dev")){
        static const char *const devices[]={"console","null","zero","cd0","usb0"};
        for(size_t i=0;i<sizeof(devices)/sizeof(devices[0]);i++)
            if(ctx.visit(ctx.context,devices[i],0)!=0)return -1;
    }
    return 0;
}
const char *yn_rootfs_cwd(void){return cwd;}
int yn_rootfs_chdir(const char *path){
    char full[YN_EXT2_PATH_MAX];if(!mounted||normalize(path,full,sizeof(full))!=0)return -1;
{   char relative[YN_EXT2_PATH_MAX];
        int in_media = media_relative(full, relative, sizeof(relative));
        if (in_media < 0) return -1;
        if (in_media) {
            if (!media_is_dir(relative)) return -1;
            strcpy(cwd, full);
            return 0;
        }
    }
    struct yn_ext2_inode inode;if(yn_ext2_lookup(&rootfs,full,&inode,NULL)!=0||(inode.mode&0xf000u)!=0x4000u)return -1;
    strcpy(cwd,full);return 0;
}

int yn_rootfs_exists(const char *path){
    char full[YN_EXT2_PATH_MAX];struct yn_ext2_inode inode;
if (mounted && normalize(path, full, sizeof(full)) == 0) {
        char relative[YN_EXT2_PATH_MAX];
        int in_media = media_relative(full, relative, sizeof(relative));
        if (in_media < 0) return 0;
        if (in_media) {
            struct yn_iso9660_entry iso_entry;
            struct yn_fat_entry fat_entry;
            return media_kind == MEDIA_ISO
                ? yn_iso9660_lookup(&media_iso, relative, &iso_entry) == 0
                : media_kind == MEDIA_FAT
                ? yn_fat_lookup(&media_fat, relative, &fat_entry) == 0 : 0;
        }
    }
    return mounted&&normalize(path,full,sizeof(full))==0&&
           (device_path(full)||ydv_is_path(full)||
            yn_ext2_lookup(&rootfs,full,&inode,NULL)==0);
}

int yn_rootfs_mkdir(const char *path){
    char full[YN_EXT2_PATH_MAX];struct yn_ext2_inode inode;uint32_t parent=0,number=0;
    if(!mounted||!path||!*path||normalize(path,full,sizeof(full))!=0)return -1;
{   char relative[YN_EXT2_PATH_MAX];
        int in_media = media_relative(full, relative, sizeof(relative));
        if (in_media < 0 || in_media) return -1; /* media is read-only */
    }
    if(yn_ext2_lookup(&rootfs,full,&inode,NULL)==0)return -1;
    char *slash=NULL;for(char *q=full;*q;q++)if(*q=='/')slash=q;
    if(!slash||!slash[1])return -1;
    *slash=0;
    if(yn_ext2_lookup(&rootfs,slash==full?"/":full,&inode,&parent)!=0)return -1;
    return yn_ext2_mkdir(&rootfs,parent,slash+1,&number);
}
