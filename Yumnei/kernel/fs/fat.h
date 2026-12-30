#ifndef YUMNEI_FAT_H
#define YUMNEI_FAT_H
#include <stddef.h>
#include <stdint.h>

/* Read-only FAT12/16/32 over a byte-addressable block reader (the same
   callback shape as iso9660). Names are matched lower-cased; LFN entries
   are skipped in favour of the 8.3 alias, lower-cased like the ISO9660
   driver, so /exf-style lowercase paths work on USB media. */
#define YN_FAT_NAME_MAX 255u
typedef int (*yn_fat_read_fn)(void *context, uint32_t offset, void *buffer, size_t length);
struct yn_fat_entry {
    uint32_t first_cluster;
    uint32_t size;
    int is_directory;
    char name[YN_FAT_NAME_MAX + 1u];
};
struct yn_fat {
    yn_fat_read_fn read;
    void *context;
    uint32_t image_size;
    uint32_t fat_start;      /* byte offset of FAT #1 */
    uint32_t root_dir_start; /* byte offset (FAT12/16) or 0 */
    uint32_t data_start;     /* byte offset of cluster 2 */
    uint32_t root_cluster;   /* FAT32 root directory cluster */
    uint32_t sectors_per_cluster;
    uint32_t fat_sectors;
    uint32_t bytes_per_sector;
    int fats;
    int fat_bits;            /* 12, 16 or 32 */
    struct yn_fat_entry root;
};
int yn_fat_mount(struct yn_fat *fs, yn_fat_read_fn read, void *context,
                 uint32_t image_size, uint32_t partition_offset);
int yn_fat_lookup(struct yn_fat *fs, const char *path, struct yn_fat_entry *entry);
int yn_fat_read_file(struct yn_fat *fs, const char *path, void *buffer,
                     size_t capacity, size_t *size_out);
typedef int (*yn_fat_visit_fn)(void *context, const char *name, uint32_t size,
                               int is_directory);
int yn_fat_list(struct yn_fat *fs, const char *path, yn_fat_visit_fn visit,
                void *context);
#endif
