#ifndef YUMNEI_EXT2_H
#define YUMNEI_EXT2_H

#include <stddef.h>
#include <stdint.h>

#define YN_EXT2_NAME_MAX 255u
#define YN_EXT2_PATH_MAX 512u

typedef int (*yn_ext2_read_block_fn)(void *context, uint32_t block,
                                     void *buffer, size_t length);
typedef int (*yn_ext2_write_block_fn)(void *context, uint32_t block,
                                      const void *buffer, size_t length);

struct yn_ext2 {
    yn_ext2_read_block_fn read_block;
    yn_ext2_write_block_fn write_block;
    void *context;
    uint32_t partition_blocks;
    uint32_t block_size;
    uint32_t blocks_count;
    uint32_t inodes_count;
    uint32_t blocks_per_group;
    uint32_t inodes_per_group;
    uint32_t first_data_block;
    uint32_t inode_size;
    uint32_t feature_incompat;
    uint32_t group_desc_block;
    uint8_t mounted;
};

struct yn_ext2_inode {
    uint16_t mode;
    uint32_t size;
    uint32_t blocks[15];
};

struct yn_ext2_dirent {
    char name[YN_EXT2_NAME_MAX + 1u];
    uint32_t inode;
    uint8_t file_type;
};

int yn_ext2_mount(struct yn_ext2 *fs, yn_ext2_read_block_fn read_block,
                  yn_ext2_write_block_fn write_block, void *context,
                  uint32_t partition_blocks);
int yn_ext2_read_inode(struct yn_ext2 *fs, uint32_t inode_number,
                       struct yn_ext2_inode *inode);
int yn_ext2_lookup(struct yn_ext2 *fs, const char *absolute_path,
                   struct yn_ext2_inode *inode_out, uint32_t *inode_number_out);
/* Remove a regular file, or an empty directory when allow_directory is set. */
int yn_ext2_remove(struct yn_ext2 *fs, uint32_t parent, const char *name,
                    int allow_directory);
int yn_ext2_read_file(struct yn_ext2 *fs, const struct yn_ext2_inode *inode,
                      uint32_t offset, void *buffer, size_t length);
/* Replace a regular file's contents, allocating or freeing blocks as needed. */
int yn_ext2_write_file(struct yn_ext2 *fs, uint32_t inode_number,
                       const void *buffer, size_t length);
int yn_ext2_create_file(struct yn_ext2 *fs, uint32_t directory,
                        const char *name, uint32_t *inode_number_out);
int yn_ext2_mkdir(struct yn_ext2 *fs, uint32_t parent,
                  const char *name, uint32_t *inode_number_out);
int yn_ext2_list_dir(struct yn_ext2 *fs, const struct yn_ext2_inode *inode,
                     int (*visit)(void *context, const struct yn_ext2_dirent *entry),
                     void *context);

#endif
