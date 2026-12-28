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
int yn_rootfs_list(const char *path,yn_rootfs_visit_fn visit,void *context);
const char *yn_rootfs_cwd(void);
int yn_rootfs_chdir(const char *path);
#endif
