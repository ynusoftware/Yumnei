#include "rootfs64.h"
#include "ata64.h"
#include "../../kernel/fs/ext2.h"
#ifdef YUMNEI_INSTALLER
#include "../../kernel/fs/iso9660.h"
#endif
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
#ifdef YUMNEI_INSTALLER
static struct yn_iso9660 installer_iso;
static char installer_iso_mount[YN_EXT2_PATH_MAX];
static struct yn_ext2_inode installer_iso_source;
static int installer_iso_mounted;
#endif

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
int yn_rootfs_init(void){
    mounted=0;
#ifdef YUMNEI_INSTALLER
    installer_iso_mounted=0;
#endif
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
#ifdef YUMNEI_INSTALLER
static int installer_iso_source_read(void *context, uint32_t offset, void *buffer, size_t length)
{
    const struct yn_ext2_inode *source = context;
    if (!source || offset > source->size ||
        length > (size_t)(source->size - offset)) return -1;
    return yn_ext2_read_file(&rootfs, source, offset, buffer, length);
}
static int installer_iso_relative(const char *full, char *relative, size_t capacity)
{
    if (!installer_iso_mounted) return 0;
    size_t prefix = strlen(installer_iso_mount);
    if (strncmp(full, installer_iso_mount, prefix) != 0) return 0;
    if (full[prefix] && full[prefix] != '/') return 0;
    const char *p = full + prefix;
    if (*p == '/') ++p;
    if (strlen(p) >= capacity) return -1;
    memcpy(relative, p, strlen(p) + 1u);
    return 1;
}
int yn_rootfs_mount_iso(const char *iso_path, const char *mountpoint)
{
    char iso_full[YN_EXT2_PATH_MAX], mount_full[YN_EXT2_PATH_MAX];
    if (!mounted || installer_iso_mounted ||
        normalize(iso_path, iso_full, sizeof(iso_full)) != 0 ||
        normalize(mountpoint, mount_full, sizeof(mount_full)) != 0 ||
        !strcmp(mount_full, "/") ||
        (mount_full[0] == '/' && mount_full[1] == 'e' &&
         mount_full[2] == 'x' && mount_full[3] == 'f' &&
         (!mount_full[4] || mount_full[4] == '/')) ||
        (mount_full[0] == '/' && mount_full[1] == 'h' &&
         mount_full[2] == 'o' && mount_full[3] == 'm' &&
         mount_full[4] == 'e' && (!mount_full[5] || mount_full[5] == '/')))
        return -1;
    struct yn_ext2_inode mount_inode;
    if (yn_ext2_lookup(&rootfs, mount_full, &mount_inode, NULL) != 0 ||
        (mount_inode.mode & 0xf000u) != 0x4000u) return -1;
    if (yn_ext2_lookup(&rootfs, iso_full, &installer_iso_source, NULL) != 0 ||
        (installer_iso_source.mode & 0xf000u) != 0x8000u) return -1;
    if (yn_iso9660_mount(&installer_iso, installer_iso_source_read,
                         &installer_iso_source, installer_iso_source.size) != 0)
        return -1;
    memcpy(installer_iso_mount, mount_full, strlen(mount_full) + 1u);
    installer_iso_mounted = 1;
    return 0;
}

struct update_entry {char name[256];uint32_t size;int directory;};
struct update_list_context {unsigned *count;struct update_entry *entries;};
static int update_collect(void *opaque, const char *name, uint32_t size,
                          int is_directory)
{
    struct update_list_context *list = opaque;
    if (*list->count >= 128u || strlen(name) >= 256u) return 1;
    struct update_entry *entry = &list->entries[*list->count];
    memcpy(entry->name, name, strlen(name) + 1u);
    entry->size = size;
    entry->directory = is_directory;
    ++*list->count;
    return 0;
}
static uint8_t updater_buffer[65536];
static int installer_update_copy_directory(const char *iso_path, const char *target_path,
                                           unsigned depth)
{
    if (depth > 8u) return -1;
    static struct update_entry entries[128];
    unsigned count = 0;
    struct update_list_context context = {&count, entries};
    if (yn_iso9660_list(&installer_iso, iso_path, update_collect, &context) < 0)
        return -1;
    for (unsigned i = 0; i < count; ++i) {
        char source[YN_EXT2_PATH_MAX], target[YN_EXT2_PATH_MAX];
        size_t source_n = strlen(iso_path), name_n = strlen(entries[i].name);
        size_t target_n = strlen(target_path);
        if (source_n + name_n + 2u >= sizeof(source) ||
            target_n + name_n + 2u >= sizeof(target)) return -1;
        memcpy(source, iso_path, source_n);
        if (source_n && source[source_n - 1u] != '/') source[source_n++] = '/';
        memcpy(source + source_n, entries[i].name, name_n + 1u);
        memcpy(target, target_path, target_n);
        if (target_n && target[target_n - 1u] != '/') target[target_n++] = '/';
        memcpy(target + target_n, entries[i].name, name_n + 1u);
        if (entries[i].directory) {
            if (yn_rootfs_mkdir(target) != 0) return -1;
            if (installer_update_copy_directory(source, target, depth + 1u) != 0)
                return -1;
        } else {
            size_t size = 0;
            if (entries[i].size > sizeof(updater_buffer)) continue;
            if (yn_iso9660_read_file(&installer_iso, source,
                                     updater_buffer, sizeof(updater_buffer),
                                     &size) != 0 ||
                yn_rootfs_write(target, updater_buffer, size) != 0)
                return -1;
        }
    }
    return 0;
}
int yn_rootfs_update_from_iso(const char *mountpoint)
{
    if (!mounted || !installer_iso_mounted) return -1;
    char mounted[YN_EXT2_PATH_MAX];
    if (normalize(mountpoint, mounted, sizeof(mounted)) != 0 ||
        strcmp(mounted, installer_iso_mount) != 0) return -1;
    static const char *const system_dirs[] = {
        "exf", "ess", "etc", "var"
    };
    for (unsigned i = 0; i < sizeof(system_dirs) / sizeof(system_dirs[0]); ++i) {
        char iso_dir[YN_EXT2_PATH_MAX], target_dir[YN_EXT2_PATH_MAX];
        memcpy(iso_dir, system_dirs[i], strlen(system_dirs[i]) + 1u);
        target_dir[0] = '/';
        memcpy(target_dir + 1u, system_dirs[i], strlen(system_dirs[i]) + 1u);
        struct yn_iso9660_entry entry;
        if (yn_iso9660_lookup(&installer_iso, iso_dir, &entry) != 0)
            continue;
        if (yn_rootfs_mkdir(target_dir) != 0 &&
            !yn_rootfs_exists(target_dir)) return -1;
        if (installer_update_copy_directory(iso_dir, target_dir, 0u) != 0)
            return -1;
    }
    return 0;
}
#endif
int yn_rootfs_read(const char *path,void *buffer,size_t capacity,size_t *size_out){
    if(size_out)*size_out=0;
    if(!mounted||(!buffer&&capacity))return -1;
    char full[YN_EXT2_PATH_MAX];if(normalize(path,full,sizeof(full))!=0)return -1;
#ifdef YUMNEI_INSTALLER
    char relative[YN_EXT2_PATH_MAX];
    int in_iso = installer_iso_relative(full, relative, sizeof(relative));
    if (in_iso < 0) return -1;
    if (in_iso) return yn_iso9660_read_file(&installer_iso, relative,
                                           buffer, capacity, size_out);
#endif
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
#ifdef YUMNEI_INSTALLER
    char relative[YN_EXT2_PATH_MAX];
    int in_iso = installer_iso_relative(full, relative, sizeof(relative));
    if (in_iso < 0) return -1;
    if (in_iso) return -1;
#endif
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
#ifdef YUMNEI_INSTALLER
    char relative[YN_EXT2_PATH_MAX];
    int in_iso = installer_iso_relative(full, relative, sizeof(relative));
    if (in_iso < 0 || in_iso) return -1;
#endif
    return remove_normalized(full,recursive!=0,0);
}

struct list_ctx {yn_rootfs_visit_fn visit;void *context;};
#ifdef YUMNEI_INSTALLER
struct installer_list_adapter {yn_rootfs_visit_fn visit;void *context;};
static int installer_iso_visit(void *opaque, const char *name, uint32_t size,
                               int is_directory)
{
    struct installer_list_adapter *adapter = opaque;
    (void)is_directory;
    return adapter->visit(adapter->context, name, size);
}
#endif
static int ext2_visit(void *opaque,const struct yn_ext2_dirent *entry){
    struct list_ctx *ctx=opaque;
    if(!strcmp(entry->name,".")||!strcmp(entry->name,".."))return 0;
    return ctx->visit(ctx->context,entry->name,0);
}
int yn_rootfs_list(const char *path,yn_rootfs_visit_fn visit,void *context){
    if(!mounted||!visit)return -1;char full[YN_EXT2_PATH_MAX];if(normalize(path,full,sizeof(full))!=0)return -1;
#ifdef YUMNEI_INSTALLER
    char relative[YN_EXT2_PATH_MAX];
    int in_iso = installer_iso_relative(full, relative, sizeof(relative));
    if (in_iso < 0) return -1;
    if (in_iso) {
        struct installer_list_adapter adapter = {visit, context};
        return yn_iso9660_list(&installer_iso, relative,
                               installer_iso_visit, &adapter) == 0 ? 0 : -1;
    }
#endif
    struct yn_ext2_inode inode;if(yn_ext2_lookup(&rootfs,full,&inode,NULL)!=0)return -1;
    struct list_ctx ctx={visit,context};int rc=yn_ext2_list_dir(&rootfs,&inode,ext2_visit,&ctx);if(rc!=0)return -1;
    if(!strcmp(full, "/dev")){
        static const char *const devices[]={"console","null","zero"};
        for(size_t i=0;i<sizeof(devices)/sizeof(devices[0]);i++)
            if(ctx.visit(ctx.context,devices[i],0)!=0)return -1;
    }
    return 0;
}
const char *yn_rootfs_cwd(void){return cwd;}
int yn_rootfs_chdir(const char *path){
    char full[YN_EXT2_PATH_MAX];if(!mounted||normalize(path,full,sizeof(full))!=0)return -1;
#ifdef YUMNEI_INSTALLER
    char relative[YN_EXT2_PATH_MAX];
    int in_iso = installer_iso_relative(full, relative, sizeof(relative));
    if (in_iso < 0) return -1;
    if (in_iso) {
        struct yn_iso9660_entry entry;
        if (yn_iso9660_lookup(&installer_iso, relative, &entry) != 0 ||
            !(entry.flags & 0x02u)) return -1;
        strcpy(cwd, full);
        return 0;
    }
#endif
    struct yn_ext2_inode inode;if(yn_ext2_lookup(&rootfs,full,&inode,NULL)!=0||(inode.mode&0xf000u)!=0x4000u)return -1;
    strcpy(cwd,full);return 0;
}

int yn_rootfs_exists(const char *path){
    char full[YN_EXT2_PATH_MAX];struct yn_ext2_inode inode;
#ifdef YUMNEI_INSTALLER
    if (mounted && normalize(path, full, sizeof(full)) == 0) {
        char relative[YN_EXT2_PATH_MAX];
        int in_iso = installer_iso_relative(full, relative, sizeof(relative));
        if (in_iso < 0) return 0;
        if (in_iso) {
            struct yn_iso9660_entry entry;
            return yn_iso9660_lookup(&installer_iso, relative, &entry) == 0;
        }
    }
#endif
    return mounted&&normalize(path,full,sizeof(full))==0&&
           (device_path(full)||yn_ext2_lookup(&rootfs,full,&inode,NULL)==0);
}

int yn_rootfs_mkdir(const char *path){
    char full[YN_EXT2_PATH_MAX];struct yn_ext2_inode inode;uint32_t parent=0,number=0;
    if(!mounted||!path||!*path||normalize(path,full,sizeof(full))!=0)return -1;
#ifdef YUMNEI_INSTALLER
    char relative[YN_EXT2_PATH_MAX];
    int in_iso = installer_iso_relative(full, relative, sizeof(relative));
    if (in_iso < 0 || in_iso) return -1;
#endif
    if(yn_ext2_lookup(&rootfs,full,&inode,NULL)==0)return -1;
    char *slash=NULL;for(char *q=full;*q;q++)if(*q=='/')slash=q;
    if(!slash||!slash[1])return -1;
    *slash=0;
    if(yn_ext2_lookup(&rootfs,slash==full?"/":full,&inode,&parent)!=0)return -1;
    return yn_ext2_mkdir(&rootfs,parent,slash+1,&number);
}
