#include "ext2.h"

#include <string.h>

#define EXT2_SUPER_OFFSET 1024u
#define EXT2_SUPER_MAGIC 0xEF53u
#define EXT2_FEATURE_INCOMPAT_FILETYPE 0x0002u
#define EXT2_MODE_TYPE 0xF000u
#define EXT2_MODE_DIR 0x4000u
#define EXT2_MODE_REG 0x8000u
#define EXT2_DIRECT_BLOCKS 12u
#define EXT2_IND_BLOCK 12u

struct ext2_super_disk {
    uint32_t inodes_count, blocks_count, reserved_blocks, free_blocks, free_inodes;
    uint32_t first_data_block, log_block_size, log_frag_size;
    uint32_t blocks_per_group, frags_per_group, inodes_per_group;
    uint32_t mtime, wtime;
    uint16_t mount_count, max_mount_count, magic, state, errors, minor_revision;
    uint32_t lastcheck, checkinterval, creator_os;
    uint32_t revision;
    uint16_t default_uid, default_gid;
    uint32_t first_ino;
    uint16_t inode_size, block_group_number;
    uint32_t feature_compat, feature_incompat, feature_ro_compat;
} __attribute__((packed));

struct ext2_group_disk {
    uint32_t block_bitmap, inode_bitmap, inode_table;
    uint16_t free_blocks, free_inodes, used_dirs, pad;
    uint8_t reserved[12];
} __attribute__((packed));

struct ext2_inode_disk {
    uint16_t mode, uid;
    uint32_t size, atime, ctime, mtime, dtime;
    uint16_t gid, links_count;
    uint32_t blocks_512, flags, osd1;
    uint32_t block[15];
    uint32_t generation, file_acl, dir_acl, faddr;
    uint8_t osd2[12];
} __attribute__((packed));

struct ext2_dir_disk {
    uint32_t inode;
    uint16_t rec_len;
    uint8_t name_len;
    uint8_t file_type;
} __attribute__((packed));

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static int block_read(struct yn_ext2 *fs, uint32_t block, void *buffer)
{
    if (!fs || !fs->mounted || block >= fs->blocks_count ||
        block >= fs->partition_blocks) return -1;
    return fs->read_block(fs->context, block, buffer, fs->block_size);
}

static int block_write(struct yn_ext2 *fs, uint32_t block, const void *buffer)
{
    if (!fs || !fs->mounted || !fs->write_block ||
        block >= fs->blocks_count || block >= fs->partition_blocks) return -1;
    return fs->write_block(fs->context, block, buffer, fs->block_size);
}

int yn_ext2_mount(struct yn_ext2 *fs, yn_ext2_read_block_fn read_block,
                  yn_ext2_write_block_fn write_block, void *context,
                  uint32_t partition_blocks)
{
    if (!fs || !read_block || partition_blocks < 16u) return -1;
    memset(fs, 0, sizeof(*fs));
    fs->read_block = read_block;
    fs->write_block = write_block;
    fs->context = context;
    fs->partition_blocks = partition_blocks;

    uint8_t super_block[1024];
    /* ext2 superblock begins 1024 bytes into the partition. */
    uint32_t first_block = 1024u / 1024u;
    uint32_t first_offset = 1024u % 1024u;
    if (read_block(context, first_block, super_block, sizeof(super_block)) != 0)
        return -1;
    const struct ext2_super_disk *sb =
        (const struct ext2_super_disk *)(super_block + first_offset);
    if (rd16((const uint8_t *)&sb->magic) != EXT2_SUPER_MAGIC) return -1;
    uint32_t log_size = rd32((const uint8_t *)&sb->log_block_size);
    /* The first x86-64 disk driver deliberately supports 1 KiB ext2 blocks. */
    if (log_size != 0u) return -1;
    fs->block_size = 1024u << log_size;
    fs->blocks_count = rd32((const uint8_t *)&sb->blocks_count);
    fs->inodes_count = rd32((const uint8_t *)&sb->inodes_count);
    fs->blocks_per_group = rd32((const uint8_t *)&sb->blocks_per_group);
    fs->inodes_per_group = rd32((const uint8_t *)&sb->inodes_per_group);
    fs->first_data_block = rd32((const uint8_t *)&sb->first_data_block);
    fs->inode_size = rd16((const uint8_t *)&sb->inode_size);
    fs->feature_incompat = rd32((const uint8_t *)&sb->feature_incompat);
    if (!fs->blocks_count || fs->blocks_count > partition_blocks ||
        !fs->inodes_count || !fs->blocks_per_group || !fs->inodes_per_group ||
        fs->inode_size < sizeof(struct ext2_inode_disk) ||
        fs->inode_size > fs->block_size ||
        (fs->feature_incompat & ~EXT2_FEATURE_INCOMPAT_FILETYPE) != 0)
        return -1;
    fs->group_desc_block = fs->first_data_block + 1u;
    fs->mounted = 1u;
    return 0;
}

int yn_ext2_read_inode(struct yn_ext2 *fs, uint32_t inode_number,
                       struct yn_ext2_inode *inode)
{
    if (!fs || !fs->mounted || !inode || inode_number == 0 ||
        inode_number > fs->inodes_count) return -1;
    uint32_t group = (inode_number - 1u) / fs->inodes_per_group;
    uint32_t index = (inode_number - 1u) % fs->inodes_per_group;
    uint8_t group_buffer[4096];
    if (fs->block_size > sizeof(group_buffer)) return -1;
    uint64_t descriptor_byte = (uint64_t)group * sizeof(struct ext2_group_disk);
    uint64_t descriptor_block_offset = descriptor_byte / fs->block_size;
    if (descriptor_block_offset > UINT32_MAX - fs->group_desc_block) return -1;
    uint32_t descriptor_block = fs->group_desc_block + (uint32_t)descriptor_block_offset;
    if (block_read(fs, descriptor_block, group_buffer) != 0) return -1;
    uint32_t desc_offset = (uint32_t)(descriptor_byte % fs->block_size);
    if (desc_offset + sizeof(struct ext2_group_disk) > fs->block_size) return -1;
    const struct ext2_group_disk *gd =
        (const struct ext2_group_disk *)(group_buffer + desc_offset);
    uint32_t table = rd32((const uint8_t *)&gd->inode_table);
    uint64_t byte_offset = (uint64_t)index * fs->inode_size;
    uint64_t inode_block_offset = byte_offset / fs->block_size;
    if (table >= fs->blocks_count || inode_block_offset >= fs->blocks_count - table) return -1;
    uint32_t inode_block = table + (uint32_t)inode_block_offset;
    uint32_t inode_offset = (uint32_t)(byte_offset % fs->block_size);
    uint8_t inode_buffer[4096];
    if (block_read(fs, inode_block, inode_buffer) != 0 ||
        inode_offset + sizeof(struct ext2_inode_disk) > fs->block_size) return -1;
    const uint8_t *raw = inode_buffer + inode_offset;
    /* Decode from byte offsets: ext2 fields are little-endian and may be unaligned. */
    inode->mode = rd16(raw);
    inode->size = rd32(raw + 4u);
    for (unsigned i = 0; i < 15u; ++i)
        inode->blocks[i] = rd32(raw + 40u + i * 4u);
    return 0;
}

static int file_block(struct yn_ext2 *fs, const struct yn_ext2_inode *inode,
                      uint32_t logical, uint32_t *physical)
{
    if (logical < EXT2_DIRECT_BLOCKS) {
        *physical = inode->blocks[logical];
        return *physical && *physical < fs->blocks_count ? 0 : -1;
    }
    logical -= EXT2_DIRECT_BLOCKS;
    uint32_t per_block = fs->block_size / 4u;
    uint8_t indirect[4096];
    if (logical < per_block) {
        if (!inode->blocks[EXT2_IND_BLOCK] ||
            block_read(fs, inode->blocks[EXT2_IND_BLOCK], indirect) != 0) return -1;
        *physical = rd32(indirect + logical * 4u);
        return *physical && *physical < fs->blocks_count ? 0 : -1;
    }

    /* Follow the ext2 double-indirect tree for ordinary multi-hundred-KiB binaries. */
    logical -= per_block;
    if (!inode->blocks[13] || logical >= per_block * per_block ||
        block_read(fs, inode->blocks[13], indirect) != 0) return -1;
    uint32_t second = rd32(indirect + (logical / per_block) * 4u);
    if (!second || second >= fs->blocks_count ||
        block_read(fs, second, indirect) != 0) return -1;
    *physical = rd32(indirect + (logical % per_block) * 4u);
    return *physical && *physical < fs->blocks_count ? 0 : -1;
}

int yn_ext2_read_file(struct yn_ext2 *fs, const struct yn_ext2_inode *inode,
                      uint32_t offset, void *buffer, size_t length)
{
    if (!fs || !fs->mounted || !inode || (!buffer && length) ||
        (inode->mode & EXT2_MODE_TYPE) != EXT2_MODE_REG ||
        offset > inode->size || length > (size_t)(inode->size - offset)) return -1;
    uint8_t block_buffer[4096];
    uint8_t *out = (uint8_t *)buffer;
    while (length) {
        uint32_t logical = offset / fs->block_size;
        uint32_t in_block = offset % fs->block_size;
        uint32_t physical;
        if (file_block(fs, inode, logical, &physical) != 0 ||
            block_read(fs, physical, block_buffer) != 0) return -1;
        size_t chunk = fs->block_size - in_block;
        if (chunk > length) chunk = length;
        memcpy(out, block_buffer + in_block, chunk);
        out += chunk;
        offset += (uint32_t)chunk;
        length -= chunk;
    }
    return 0;
}

int yn_ext2_write_file(struct yn_ext2 *fs, uint32_t inode_number,
                       const void *buffer, size_t length)
{
    if (!fs || !fs->mounted || !fs->write_block || (!buffer && length) ||
        length > UINT32_MAX) return -1;

    struct yn_ext2_inode inode;
    if (yn_ext2_read_inode(fs, inode_number, &inode) != 0 ||
        (inode.mode & EXT2_MODE_TYPE) != EXT2_MODE_REG) return -1;

    /* This first writer deliberately reuses existing blocks only. It never
       changes allocation bitmaps or directory entries. */
    uint32_t allocated = 0;
    uint32_t physical = 0;
    while (allocated < 12u + fs->block_size / 4u &&
           file_block(fs, &inode, allocated, &physical) == 0)
        ++allocated;
    uint64_t capacity = (uint64_t)allocated * fs->block_size;
    if ((uint64_t)length > capacity) return -1;

    const uint8_t *input = (const uint8_t *)buffer;
    size_t remaining = length;
    uint8_t block_buffer[4096];
    if (fs->block_size > sizeof(block_buffer)) return -1;
    for (uint32_t logical = 0; remaining; ++logical) {
        if (file_block(fs, &inode, logical, &physical) != 0 ||
            block_read(fs, physical, block_buffer) != 0) return -1;
        size_t chunk = remaining < fs->block_size ? remaining : fs->block_size;
        memcpy(block_buffer, input, chunk);
        if (chunk < fs->block_size)
            memset(block_buffer + chunk, 0, fs->block_size - chunk);
        if (block_write(fs, physical, block_buffer) != 0) return -1;
        input += chunk;
        remaining -= chunk;
    }

    /* Update only i_size in the existing inode-table record. */
    uint32_t group = (inode_number - 1u) / fs->inodes_per_group;
    uint32_t index = (inode_number - 1u) % fs->inodes_per_group;
    uint8_t descriptor[4096];
    uint64_t descriptor_byte = (uint64_t)group * sizeof(struct ext2_group_disk);
    uint32_t descriptor_block = fs->group_desc_block +
        (uint32_t)(descriptor_byte / fs->block_size);
    uint32_t descriptor_offset = (uint32_t)(descriptor_byte % fs->block_size);
    if (block_read(fs, descriptor_block, descriptor) != 0 ||
        descriptor_offset + sizeof(struct ext2_group_disk) > fs->block_size)
        return -1;
    uint32_t table = rd32(descriptor + descriptor_offset + 8u);
    uint64_t inode_byte = (uint64_t)index * fs->inode_size;
    uint32_t inode_block = table + (uint32_t)(inode_byte / fs->block_size);
    uint32_t inode_offset = (uint32_t)(inode_byte % fs->block_size);
    if (inode_offset + 8u > fs->block_size ||
        block_read(fs, inode_block, block_buffer) != 0) return -1;
    block_buffer[inode_offset + 4u] = (uint8_t)length;
    block_buffer[inode_offset + 5u] = (uint8_t)(length >> 8);
    block_buffer[inode_offset + 6u] = (uint8_t)(length >> 16);
    block_buffer[inode_offset + 7u] = (uint8_t)(length >> 24);
    return block_write(fs, inode_block, block_buffer);
}

int yn_ext2_list_dir(struct yn_ext2 *fs, const struct yn_ext2_inode *inode,
                     int (*visit)(void *, const struct yn_ext2_dirent *),
                     void *context)
{
    if (!fs || !inode || !visit || (inode->mode & EXT2_MODE_TYPE) != EXT2_MODE_DIR)
        return -1;
    uint8_t block_buffer[4096];
    uint32_t offset = 0;
    while (offset < inode->size) {
        uint32_t logical = offset / fs->block_size;
        uint32_t physical;
        if (file_block(fs, inode, logical, &physical) != 0 ||
            block_read(fs, physical, block_buffer) != 0) return -1;
        uint32_t limit = fs->block_size;
        if (limit > inode->size - offset) limit = inode->size - offset;
        uint32_t pos = 0;
        while (pos < limit) {
            if (limit - pos < sizeof(struct ext2_dir_disk)) return -1;
            const struct ext2_dir_disk *raw =
                (const struct ext2_dir_disk *)(block_buffer + pos);
            uint32_t child = rd32((const uint8_t *)&raw->inode);
            uint16_t rec_len = rd16((const uint8_t *)&raw->rec_len);
            uint8_t name_len = raw->name_len;
            if (rec_len < 8u || (rec_len & 3u) || rec_len > limit - pos ||
                name_len > rec_len - 8u) return -1;
            if (child) {
                struct yn_ext2_dirent entry;
                memset(&entry, 0, sizeof(entry));
                entry.inode = child;
                entry.file_type = raw->file_type;
                memcpy(entry.name, block_buffer + pos + 8u, name_len);
                entry.name[name_len] = '\0';
                if (visit(context, &entry) != 0) return 1;
            }
            pos += rec_len;
        }
        offset += limit;
    }
    return 0;
}

struct lookup_context {
    const char *name;
    uint32_t inode;
};

static int lookup_visit(void *context, const struct yn_ext2_dirent *entry)
{
    struct lookup_context *lookup = (struct lookup_context *)context;
    if (strcmp(lookup->name, entry->name) == 0) {
        lookup->inode = entry->inode;
        return 1;
    }
    return 0;
}

int yn_ext2_lookup(struct yn_ext2 *fs, const char *path,
                   struct yn_ext2_inode *inode_out, uint32_t *inode_number_out)
{
    if (!fs || !fs->mounted || !path || path[0] != '/' || !inode_out) return -1;
    struct yn_ext2_inode current;
    uint32_t current_number = 2u; /* ext2 root inode */
    if (yn_ext2_read_inode(fs, current_number, &current) != 0) return -1;
    const char *p = path;
    while (*p == '/') ++p;
    while (*p) {
        char component[YN_EXT2_NAME_MAX + 1u];
        size_t length = 0;
        while (*p && *p != '/') {
            if (length >= YN_EXT2_NAME_MAX) return -1;
            component[length++] = *p++;
        }
        component[length] = '\0';
        while (*p == '/') ++p;
        if ((current.mode & EXT2_MODE_TYPE) != EXT2_MODE_DIR) return -1;
        struct lookup_context lookup = { component, 0 };
        int rc = yn_ext2_list_dir(fs, &current, lookup_visit, &lookup);
        if (rc < 0 || !lookup.inode) return -1;
        current_number = lookup.inode;
        if (yn_ext2_read_inode(fs, current_number, &current) != 0) return -1;
    }
    *inode_out = current;
    if (inode_number_out) *inode_number_out = current_number;
    return 0;
}
