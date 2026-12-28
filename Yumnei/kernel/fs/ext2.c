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
        return !*physical ? 1 : *physical < fs->blocks_count ? 0 : -1;
    }
    logical -= EXT2_DIRECT_BLOCKS;
    uint32_t per_block = fs->block_size / 4u;
    uint8_t indirect[4096];
    if (logical < per_block) {
        if (!inode->blocks[EXT2_IND_BLOCK]) { *physical = 0; return 1; }
        if (block_read(fs, inode->blocks[EXT2_IND_BLOCK], indirect) != 0) return -1;
        *physical = rd32(indirect + logical * 4u);
        return !*physical ? 1 : *physical < fs->blocks_count ? 0 : -1;
    }

    /* Follow the ext2 double-indirect tree for ordinary multi-hundred-KiB binaries. */
    logical -= per_block;
    if (logical >= per_block * per_block) return -1;
    if (!inode->blocks[13]) { *physical = 0; return 1; }
    if (block_read(fs, inode->blocks[13], indirect) != 0) return -1;
    uint32_t second = rd32(indirect + (logical / per_block) * 4u);
    if (!second) { *physical = 0; return 1; }
    if (second >= fs->blocks_count ||
        block_read(fs, second, indirect) != 0) return -1;
    *physical = rd32(indirect + (logical % per_block) * 4u);
    return !*physical ? 1 : *physical < fs->blocks_count ? 0 : -1;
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
        int mapped = file_block(fs, inode, logical, &physical);
        if (mapped < 0) return -1;
        if (mapped == 1) memset(block_buffer, 0, fs->block_size); /* sparse hole */
        else if (block_read(fs, physical, block_buffer) != 0) return -1;
        size_t chunk = fs->block_size - in_block;
        if (chunk > length) chunk = length;
        memcpy(out, block_buffer + in_block, chunk);
        out += chunk;
        offset += (uint32_t)chunk;
        length -= chunk;
    }
    return 0;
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

/* ---- Writing: allocation, file growth and file creation (1 KiB blocks). ---- */
#define BS 1024u
#define PER_BLOCK (BS / 4u)
#define MAX_WRITE_BLOCKS (EXT2_DIRECT_BLOCKS + PER_BLOCK)

static void wr16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { wr16(p, v); wr16(p + 2, v >> 16); }

/* Static scratch space keeps these off the kernel stack (single-threaded). */
static uint8_t super_buf[BS], group_buf[BS], map_buf[BS], data_buf[BS];
static uint8_t inode_buf[BS], indirect_buf[BS], dir_buf[BS];
static uint8_t remove_indirect[BS], remove_leaf[BS];

static uint32_t group_count(const struct yn_ext2 *fs)
{
    return (fs->blocks_count - fs->first_data_block + fs->blocks_per_group - 1u) /
           fs->blocks_per_group;
}

static uint8_t *load_group(struct yn_ext2 *fs, uint32_t group, uint32_t *block)
{
    *block = fs->group_desc_block + group / (BS / 32u);
    if (block_read(fs, *block, group_buf) != 0) return 0;
    return group_buf + (group % (BS / 32u)) * 32u;
}

static int adjust_super(struct yn_ext2 *fs, unsigned offset, int delta)
{
    if (block_read(fs, 1u, super_buf) != 0) return -1;
    wr32(super_buf + offset, rd32(super_buf + offset) + (uint32_t)delta);
    return block_write(fs, 1u, super_buf);
}

/* kind 0 = data block, 1 = inode. Returns the new number, or 0 if full. */
static uint32_t allocate(struct yn_ext2 *fs, int kind)
{
    if (block_read(fs, 1u, super_buf) != 0) return 0;
    uint32_t first_inode = rd32(super_buf + 76u) ? rd32(super_buf + 84u) : 11u;
    for (uint32_t g = 0; g < group_count(fs); ++g) {
        uint32_t gd_block;
        uint8_t *gd = load_group(fs, g, &gd_block);
        if (!gd) return 0;
        if (!rd16(gd + (kind ? 14u : 12u))) continue;
        uint32_t map = rd32(gd + (kind ? 4u : 0u));
        if (block_read(fs, map, map_buf) != 0) return 0;
        uint32_t per = kind ? fs->inodes_per_group : fs->blocks_per_group;
        for (uint32_t i = 0; i < per && i < BS * 8u; ++i) {
            uint32_t number = kind ? g * per + i + 1u : fs->first_data_block + g * per + i;
            if (kind ? (number < first_inode || number > fs->inodes_count)
                     : number >= fs->blocks_count) continue;
            if (map_buf[i / 8u] & (1u << (i % 8u))) continue;
            map_buf[i / 8u] |= (uint8_t)(1u << (i % 8u));
            if (block_write(fs, map, map_buf) != 0) return 0;
            wr16(gd + (kind ? 14u : 12u), rd16(gd + (kind ? 14u : 12u)) - 1u);
            if (block_write(fs, gd_block, group_buf) != 0 ||
                adjust_super(fs, kind ? 16u : 12u, -1) != 0) return 0;
            return number;
        }
    }
    return 0;
}

static int free_block(struct yn_ext2 *fs, uint32_t block)
{
    if (block < fs->first_data_block || block >= fs->blocks_count) return -1;
    uint32_t relative = block - fs->first_data_block;
    uint32_t i = relative % fs->blocks_per_group, gd_block;
    uint8_t *gd = load_group(fs, relative / fs->blocks_per_group, &gd_block);
    if (!gd) return -1;
    uint32_t map = rd32(gd);
    if (block_read(fs, map, map_buf) != 0) return -1;
    map_buf[i / 8u] &= (uint8_t)~(1u << (i % 8u));
    if (block_write(fs, map, map_buf) != 0) return -1;
    wr16(gd + 12u, rd16(gd + 12u) + 1u);
    if (block_write(fs, gd_block, group_buf) != 0) return -1;
    return adjust_super(fs, 12u, 1);
}

/* Load the table block holding an inode; returns its raw bytes in inode_buf. */
static uint8_t *load_inode_raw(struct yn_ext2 *fs, uint32_t number, uint32_t *block)
{
    if (!number || number > fs->inodes_count) return 0;
    uint32_t gd_block;
    uint8_t *gd = load_group(fs, (number - 1u) / fs->inodes_per_group, &gd_block);
    if (!gd) return 0;
    uint32_t byte = ((number - 1u) % fs->inodes_per_group) * fs->inode_size;
    *block = rd32(gd + 8u) + byte / BS;
    if (byte % BS + 128u > BS || block_read(fs, *block, inode_buf) != 0) return 0;
    return inode_buf + byte % BS;
}

int yn_ext2_write_file(struct yn_ext2 *fs, uint32_t inode_number,
                       const void *buffer, size_t length)
{
    if (!fs || !fs->mounted || !fs->write_block || (!buffer && length) ||
        length > MAX_WRITE_BLOCKS * BS) return -1;
    struct yn_ext2_inode inode;
    if (yn_ext2_read_inode(fs, inode_number, &inode) != 0 ||
        (inode.mode & EXT2_MODE_TYPE) != EXT2_MODE_REG ||
        inode.blocks[13] || inode.blocks[14]) return -1;

    uint32_t need = (uint32_t)((length + BS - 1u) / BS);
    uint32_t indirect = inode.blocks[EXT2_IND_BLOCK];
    memset(indirect_buf, 0, BS);
    if (indirect && block_read(fs, indirect, indirect_buf) != 0) return -1;

    /* Check for space before changing anything. */
    uint32_t wanted = (need > EXT2_DIRECT_BLOCKS && !indirect) ? 1u : 0u;
    for (uint32_t i = 0; i < need; ++i) {
        uint32_t have = i < EXT2_DIRECT_BLOCKS ? inode.blocks[i]
                        : rd32(indirect_buf + (i - EXT2_DIRECT_BLOCKS) * 4u);
        if (!have) ++wanted;
    }
    if (block_read(fs, 1u, super_buf) != 0 || wanted > rd32(super_buf + 12u)) return -1;

    if (need > EXT2_DIRECT_BLOCKS && !indirect) {
        indirect = allocate(fs, 0);
        if (!indirect) return -1;
    }
    const uint8_t *input = (const uint8_t *)buffer;
    uint32_t used = 0;
    for (uint32_t i = 0; i < MAX_WRITE_BLOCKS; ++i) {
        uint8_t *slot = i < EXT2_DIRECT_BLOCKS ? 0 : indirect_buf + (i - EXT2_DIRECT_BLOCKS) * 4u;
        uint32_t block = slot ? rd32(slot) : inode.blocks[i];
        if (i < need) {
            if (!block && !(block = allocate(fs, 0))) return -1;
            size_t offset = (size_t)i * BS;
            size_t chunk = length - offset < BS ? length - offset : BS;
            memset(data_buf, 0, BS);
            memcpy(data_buf, input + offset, chunk);
            if (block_write(fs, block, data_buf) != 0) return -1;
            ++used;
        } else if (block) {
            if (free_block(fs, block) != 0) return -1;
            block = 0;
        }
        if (slot) wr32(slot, block); else inode.blocks[i] = block;
    }
    if (need > EXT2_DIRECT_BLOCKS) {
        if (block_write(fs, indirect, indirect_buf) != 0) return -1;
        ++used;
    } else if (indirect) {
        if (free_block(fs, indirect) != 0) return -1;
        indirect = 0;
    }

    uint32_t table_block;
    uint8_t *raw = load_inode_raw(fs, inode_number, &table_block);
    if (!raw) return -1;
    wr32(raw + 4u, (uint32_t)length);
    wr32(raw + 28u, (used + (rd32(raw + 104u) ? 1u : 0u)) * (BS / 512u));
    for (unsigned i = 0; i < EXT2_DIRECT_BLOCKS; ++i) wr32(raw + 40u + i * 4u, inode.blocks[i]);
    wr32(raw + 40u + EXT2_IND_BLOCK * 4u, indirect);
    return block_write(fs, table_block, inode_buf);
}

static void set_entry(uint8_t *at, uint32_t inode, uint32_t record,
                      const char *name, size_t length, int type)
{
    wr32(at, inode);
    wr16(at + 4u, record);
    at[6] = (uint8_t)length;
    at[7] = (uint8_t)type;
    memcpy(at + 8u, name, length);
}

/* Link an inode into a directory, splitting a record or adding a block. */
static int add_entry_typed(struct yn_ext2 *fs, uint32_t directory, uint32_t child,
                           const char *name, int kind)
{
    struct yn_ext2_inode dir;
    if (yn_ext2_read_inode(fs, directory, &dir) != 0) return -1;
    size_t length = strlen(name);
    uint32_t need = (uint32_t)((8u + length + 3u) & ~3u);
    int typed = (fs->feature_incompat & EXT2_FEATURE_INCOMPAT_FILETYPE) ? kind : 0;
    uint32_t blocks = dir.size / BS;
    for (uint32_t logical = 0; logical < blocks; ++logical) {
        uint32_t physical;
        if (file_block(fs, &dir, logical, &physical) != 0 ||
            block_read(fs, physical, dir_buf) != 0) return -1;
        for (uint32_t pos = 0; pos + 8u <= BS;) {
            uint32_t record = rd16(dir_buf + pos + 4u);
            if (record < 8u || record > BS - pos) return -1;
            uint32_t used = rd32(dir_buf + pos) ? (8u + dir_buf[pos + 6u] + 3u) & ~3u : 0u;
            if (record >= used + need) {
                if (used) wr16(dir_buf + pos + 4u, used);
                set_entry(dir_buf + pos + used, child, record - used, name, length, typed);
                return block_write(fs, physical, dir_buf);
            }
            pos += record;
        }
    }
    if (blocks >= EXT2_DIRECT_BLOCKS) return -1;
    uint32_t fresh = allocate(fs, 0);
    if (!fresh) return -1;
    memset(dir_buf, 0, BS);
    set_entry(dir_buf, child, BS, name, length, typed);
    if (block_write(fs, fresh, dir_buf) != 0) return -1;
    uint32_t table_block;
    uint8_t *raw = load_inode_raw(fs, directory, &table_block);
    if (!raw) return -1;
    wr32(raw + 4u, dir.size + BS);
    wr32(raw + 28u, rd32(raw + 28u) + BS / 512u);
    wr32(raw + 40u + blocks * 4u, fresh);
    return block_write(fs, table_block, inode_buf);
}

int yn_ext2_create_file(struct yn_ext2 *fs, uint32_t directory, const char *name,
                        uint32_t *inode_number_out)
{
    if (!fs || !fs->mounted || !fs->write_block || !name || !*name ||
        strlen(name) > YN_EXT2_NAME_MAX || !inode_number_out) return -1;
    struct yn_ext2_inode dir;
    if (yn_ext2_read_inode(fs, directory, &dir) != 0 ||
        (dir.mode & EXT2_MODE_TYPE) != EXT2_MODE_DIR) return -1;
    uint32_t number = allocate(fs, 1);
    if (!number) return -1;
    uint32_t table_block;
    uint8_t *raw = load_inode_raw(fs, number, &table_block);
    if (!raw) return -1;
    memset(raw, 0, 128u);
    wr16(raw, 0x81A4u);      /* regular file, rw-r--r-- */
    wr16(raw + 26u, 1u);     /* link count */
    if (block_write(fs, table_block, inode_buf) != 0 ||
        add_entry_typed(fs, directory, number, name, 1) != 0) return -1;
    *inode_number_out = number;
    return 0;
}

int yn_ext2_mkdir(struct yn_ext2 *fs, uint32_t parent, const char *name,
                  uint32_t *inode_number_out)
{
    if (!fs || !fs->mounted || !fs->write_block || !name || !*name ||
        strlen(name) > YN_EXT2_NAME_MAX || !inode_number_out) return -1;
    struct yn_ext2_inode dir;
    if (yn_ext2_read_inode(fs, parent, &dir) != 0 ||
        (dir.mode & EXT2_MODE_TYPE) != EXT2_MODE_DIR) return -1;
    /* Room for the new directory's block and possibly one more in the parent. */
    if (block_read(fs, 1u, super_buf) != 0 || rd32(super_buf + 12u) < 2u) return -1;
    uint32_t number = allocate(fs, 1);
    if (!number) return -1;
    uint32_t block = allocate(fs, 0);
    if (!block) return -1;

    int typed = (fs->feature_incompat & EXT2_FEATURE_INCOMPAT_FILETYPE) != 0;
    memset(dir_buf, 0, BS);
    set_entry(dir_buf, number, 12u, ".", 1u, 0);
    set_entry(dir_buf + 12, parent, BS - 12u, "..", 2u, 0);
    if (typed) dir_buf[7] = dir_buf[19] = 2u;
    if (block_write(fs, block, dir_buf) != 0) return -1;

    uint32_t table_block;
    uint8_t *raw = load_inode_raw(fs, number, &table_block);
    if (!raw) return -1;
    memset(raw, 0, 128u);
    wr16(raw, 0x41EDu);          /* directory, rwxr-xr-x */
    wr32(raw + 4u, BS);
    wr16(raw + 26u, 2u);         /* "." and the parent's entry */
    wr32(raw + 28u, BS / 512u);
    wr32(raw + 40u, block);
    if (block_write(fs, table_block, inode_buf) != 0) return -1;

    if (add_entry_typed(fs, parent, number, name, 2u) != 0) return -1;
    raw = load_inode_raw(fs, parent, &table_block);
    if (!raw) return -1;
    wr16(raw + 26u, rd16(raw + 26u) + 1u); /* the child's ".." */
    if (block_write(fs, table_block, inode_buf) != 0) return -1;

    uint32_t gd_block;
    uint8_t *gd = load_group(fs, (number - 1u) / fs->inodes_per_group, &gd_block);
    if (!gd) return -1;
    wr16(gd + 16u, rd16(gd + 16u) + 1u); /* directories in this group */
    if (block_write(fs, gd_block, group_buf) != 0) return -1;
    *inode_number_out = number;
    return 0;
}

struct remove_lookup {
    const char *name;
    uint32_t number;
};

static int find_remove_entry(void *context, const struct yn_ext2_dirent *entry)
{
    struct remove_lookup *lookup = context;
    if (!strcmp(lookup->name, entry->name)) {
        lookup->number = entry->inode;
        return 1;
    }
    return 0;
}

static int directory_has_children(void *context, const struct yn_ext2_dirent *entry)
{
    int *has_children = context;
    if (strcmp(entry->name, ".") && strcmp(entry->name, "..")) {
        *has_children = 1;
        return 1;
    }
    return 0;
}

static int erase_directory_entry(struct yn_ext2 *fs, uint32_t parent,
                                 uint32_t child, const char *name)
{
    struct yn_ext2_inode dir;
    if (yn_ext2_read_inode(fs, parent, &dir) != 0 ||
        (dir.mode & EXT2_MODE_TYPE) != EXT2_MODE_DIR) return -1;
    for (uint32_t offset = 0; offset < dir.size;) {
        uint32_t logical = offset / BS, physical;
        if (file_block(fs, &dir, logical, &physical) != 0 ||
            block_read(fs, physical, dir_buf) != 0) return -1;
        uint32_t limit = dir.size - offset < BS ? dir.size - offset : BS;
        uint32_t pos = 0, previous = UINT32_MAX;
        while (pos + 8u <= limit) {
            uint32_t ino = rd32(dir_buf + pos);
            uint16_t record = rd16(dir_buf + pos + 4u);
            uint8_t name_len = dir_buf[pos + 6u];
            if (record < 8u || (record & 3u) || record > limit - pos ||
                name_len > record - 8u) return -1;
            if (ino == child && name_len == strlen(name) &&
                !memcmp(dir_buf + pos + 8u, name, name_len)) {
                if (previous != UINT32_MAX)
                    wr16(dir_buf + previous + 4u,
                         rd16(dir_buf + previous + 4u) + record);
                else
                    wr32(dir_buf + pos, 0);
                return block_write(fs, physical, dir_buf);
            }
            previous = pos;
            pos += record;
        }
        offset += limit;
    }
    return -1;
}

static int release_inode_blocks(struct yn_ext2 *fs, const struct yn_ext2_inode *inode)
{
    if (inode->blocks[14]) return -1;
    for (unsigned i = 0; i < EXT2_DIRECT_BLOCKS; ++i)
        if (inode->blocks[i] && free_block(fs, inode->blocks[i]) != 0) return -1;
    uint32_t single = inode->blocks[EXT2_IND_BLOCK];
    if (single) {
        if (single >= fs->blocks_count || block_read(fs, single, remove_indirect) != 0)
            return -1;
        for (uint32_t i = 0; i < PER_BLOCK; ++i) {
            uint32_t block = rd32(remove_indirect + i * 4u);
            if (block && free_block(fs, block) != 0) return -1;
        }
        if (free_block(fs, single) != 0) return -1;
    }
    uint32_t doubly = inode->blocks[13];
    if (doubly) {
        if (doubly >= fs->blocks_count || block_read(fs, doubly, remove_indirect) != 0)
            return -1;
        for (uint32_t i = 0; i < PER_BLOCK; ++i) {
            uint32_t leaf = rd32(remove_indirect + i * 4u);
            if (!leaf) continue;
            if (leaf >= fs->blocks_count || block_read(fs, leaf, remove_leaf) != 0)
                return -1;
            for (uint32_t j = 0; j < PER_BLOCK; ++j) {
                uint32_t block = rd32(remove_leaf + j * 4u);
                if (block && free_block(fs, block) != 0) return -1;
            }
            if (free_block(fs, leaf) != 0) return -1;
        }
        if (free_block(fs, doubly) != 0) return -1;
    }
    return 0;
}

static int release_inode_number(struct yn_ext2 *fs, uint32_t number, int is_directory)
{
    if (!number || number > fs->inodes_count) return -1;
    if (block_read(fs, 1u, super_buf) != 0) return -1;
    uint32_t first_inode = rd32(super_buf + 76u) ? rd32(super_buf + 84u) : 11u;
    if (number < first_inode) return -1;
    uint32_t group = (number - 1u) / fs->inodes_per_group;
    uint32_t index = (number - 1u) % fs->inodes_per_group, gd_block;
    uint8_t *gd = load_group(fs, group, &gd_block);
    if (!gd) return -1;
    if (is_directory && !rd16(gd + 16u)) return -1;
    uint32_t bitmap = rd32(gd + 4u);
    if (block_read(fs, bitmap, map_buf) != 0 ||
        !(map_buf[index / 8u] & (1u << (index % 8u)))) return -1;
    map_buf[index / 8u] &= (uint8_t)~(1u << (index % 8u));
    if (block_write(fs, bitmap, map_buf) != 0) return -1;
    wr16(gd + 14u, rd16(gd + 14u) + 1u);
    if (is_directory) wr16(gd + 16u, rd16(gd + 16u) - 1u);
    if (block_write(fs, gd_block, group_buf) != 0 ||
        adjust_super(fs, 16u, 1) != 0) return -1;
    return 0;
}

int yn_ext2_remove(struct yn_ext2 *fs, uint32_t parent, const char *name,
                   int allow_directory)
{
    if (!fs || !fs->mounted || !fs->write_block || !name || !*name ||
        !strcmp(name, ".") || !strcmp(name, "..") ||
        strlen(name) > YN_EXT2_NAME_MAX) return -1;
    for (const char *p = name; *p; ++p) if (*p == '/') return -1;
    struct yn_ext2_inode parent_inode, child_inode;
    if (yn_ext2_read_inode(fs, parent, &parent_inode) != 0 ||
        (parent_inode.mode & EXT2_MODE_TYPE) != EXT2_MODE_DIR) return -1;
    struct remove_lookup lookup = {name, 0};
    int rc = yn_ext2_list_dir(fs, &parent_inode, find_remove_entry, &lookup);
    if (rc < 0 || !lookup.number ||
        yn_ext2_read_inode(fs, lookup.number, &child_inode) != 0) return -1;
    int is_directory = (child_inode.mode & EXT2_MODE_TYPE) == EXT2_MODE_DIR;
    if (is_directory) {
        int has_children = 0;
        if (!allow_directory ||
            yn_ext2_list_dir(fs, &child_inode, directory_has_children, &has_children) < 0 ||
            has_children) return -1;
    } else if ((child_inode.mode & EXT2_MODE_TYPE) != EXT2_MODE_REG) {
        return -1;
    }

    uint32_t table_block;
    uint8_t *raw = load_inode_raw(fs, lookup.number, &table_block);
    if (!raw) return -1;
    uint16_t links = rd16(raw + 26u);
    if (!links) return -1;
    if (!is_directory && links > 1u) {
        wr16(raw + 26u, links - 1u);
        return block_write(fs, table_block, inode_buf);
    }
    if (erase_directory_entry(fs, parent, lookup.number, name) != 0) return -1;
    if (is_directory) {
        raw = load_inode_raw(fs, parent, &table_block);
        if (!raw || rd16(raw + 26u) < 3u) return -1;
        wr16(raw + 26u, rd16(raw + 26u) - 1u);
        if (block_write(fs, table_block, inode_buf) != 0) return -1;
    }
    if (release_inode_blocks(fs, &child_inode) != 0) return -1;
    raw = load_inode_raw(fs, lookup.number, &table_block);
    if (!raw) return -1;
    memset(raw, 0, 128u);
    if (block_write(fs, table_block, inode_buf) != 0) return -1;
    return release_inode_number(fs, lookup.number, is_directory);
}
