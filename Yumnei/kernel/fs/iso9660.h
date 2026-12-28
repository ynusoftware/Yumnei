#ifndef YUMNEI_ISO9660_H
#define YUMNEI_ISO9660_H
#include <stddef.h>
#include <stdint.h>

#define YN_ISO9660_NAME_MAX 255u
typedef int (*yn_iso9660_read_fn)(void *context, uint32_t offset, void *buffer, size_t length);
struct yn_iso9660_entry {
    uint32_t extent;
    uint32_t size;
    uint8_t flags;
    char name[YN_ISO9660_NAME_MAX + 1u];
};
struct yn_iso9660 {
    yn_iso9660_read_fn read;
    void *context;
    uint32_t image_size;
    struct yn_iso9660_entry root;
};
int yn_iso9660_mount(struct yn_iso9660 *fs, yn_iso9660_read_fn read,
                     void *context, uint32_t image_size);
int yn_iso9660_lookup(struct yn_iso9660 *fs, const char *path,
                      struct yn_iso9660_entry *entry);
int yn_iso9660_read_file(struct yn_iso9660 *fs, const char *path,
                         void *buffer, size_t capacity, size_t *size_out);
typedef int (*yn_iso9660_visit_fn)(void *context, const char *name,
                                   uint32_t size, int is_directory);
int yn_iso9660_list(struct yn_iso9660 *fs, const char *path,
                    yn_iso9660_visit_fn visit, void *context);
#endif
