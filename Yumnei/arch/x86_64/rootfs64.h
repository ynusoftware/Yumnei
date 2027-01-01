#ifndef YUMNEI_ROOTFS64_H
#define YUMNEI_ROOTFS64_H
#include <stddef.h>
#include <stdint.h>
typedef int (*yn_rootfs_visit_fn)(void *context,const char *name,uint32_t size);
int yn_rootfs_init(void);
int yn_rootfs_read(const char *path,void *buffer,size_t capacity,size_t *size_out);
void yn_rootfs_set_home(const char *user);
const char *yn_rootfs_home(void);
int yn_rootfs_mkdir(const char *path);
int yn_rootfs_exists(const char *path);
int yn_rootfs_write(const char *path,const void *buffer,size_t length);
int yn_rootfs_remove(const char *path,int recursive);
int yn_rootfs_normalize(const char *path,char *out,size_t capacity);
/* Removable media (mntu): device is "cd0" (ATAPI) or "usb0" (xHCI USB
   mass storage). Mounts read-only at an existing directory. Returns 0,
   -2 no drive/media, -3 no ISO9660/FAT filesystem, -4 bad mountpoint,
   -5 already mounted. Empty device name unmounts (see syscall layer). */
int yn_rootfs_mount_media(const char *device,const char *mountpoint);
int yn_rootfs_unmount_media(void);
int yn_rootfs_update_from_media(const char *mountpoint);
int yn_rootfs_list(const char *path,yn_rootfs_visit_fn visit,void *context);
/* lsblk-style block-device inventory text for dvls. */
int yn_block_inventory(char *buf,size_t cap);
const char *yn_rootfs_cwd(void);
int yn_rootfs_chdir(const char *path);
#endif
