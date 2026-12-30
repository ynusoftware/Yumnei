#include "fat.h"
#include <string.h>

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int fat_read(struct yn_fat *fs, uint32_t offset, void *buffer, size_t length)
{
    if (offset > fs->image_size || length > fs->image_size - offset) return -1;
    return fs->read(fs->context, offset, buffer, length);
}
static uint32_t cluster_offset(struct yn_fat *fs, uint32_t cluster)
{
    return fs->data_start + (cluster - 2u) * fs->sectors_per_cluster * fs->bytes_per_sector;
}
static uint32_t next_cluster(struct yn_fat *fs, uint32_t cluster)
{
    uint32_t value = 0;
    if (fs->fat_bits == 32) {
        uint8_t b[4];
        if (fat_read(fs, fs->fat_start + cluster * 4u, b, 4)) return 0x0ffffff8u;
        value = le32(b) & 0x0fffffffu;
    } else if (fs->fat_bits == 16) {
        uint8_t b[2];
        if (fat_read(fs, fs->fat_start + cluster * 2u, b, 2)) return 0xffffu;
        value = le16(b);
    } else {
        uint8_t b[2];
        uint32_t off = cluster + cluster / 2u;
        if (fat_read(fs, fs->fat_start + off, b, 2)) return 0x0fffu;
        value = le16(b);
        value = (cluster & 1u) ? value >> 4 : value & 0x0fffu;
    }
    return value;
}
static int end_of_chain(struct yn_fat *fs, uint32_t cluster)
{
    if (fs->fat_bits == 32) return cluster >= 0x0ffffff8u;
    if (fs->fat_bits == 16) return cluster >= 0xfff8u;
    return cluster >= 0x0ff8u;
}
static void decode_name(const uint8_t *raw, char *out)
{
    /* raw is an 11-byte 8.3 name; produce lowercase name.ext */
    size_t n = 0;
    for (int i = 0; i < 8 && raw[i] != ' '; ++i) {
        uint8_t c = raw[i];
        out[n++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
    if (raw[8] != ' ') {
        out[n++] = '.';
        for (int i = 8; i < 11 && raw[i] != ' '; ++i) {
            uint8_t c = raw[i];
            out[n++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
        }
    }
    out[n] = 0;
}
/* Visit every 32-byte entry of a directory given by first cluster
   (FAT32/subdirs) or 0 with a byte offset (FAT12/16 root). */
typedef int (*dir_visit)(void *ctx, const struct yn_fat_entry *entry);
static int walk_dir(struct yn_fat *fs, uint32_t first_cluster, uint32_t byte_offset,
                    int use_offset, dir_visit visit, void *context)
{
    uint8_t sector[512];
    uint32_t cluster_bytes = fs->sectors_per_cluster * fs->bytes_per_sector;
    if (use_offset) {
        for (uint32_t at = 0; at < 512u * 1024u; at += 32u) {
            uint32_t off = byte_offset + at;
            if ((at % fs->bytes_per_sector) == 0) {
                if (fat_read(fs, off, sector, fs->bytes_per_sector)) return -1;
            }
            const uint8_t *e = sector + (at % fs->bytes_per_sector);
            if (e[0] == 0x00) return 0;
            struct yn_fat_entry entry;
            memset(&entry, 0, sizeof(entry));
            if (e[0] == 0xe5u || e[11] == 0x0fu || (e[11] & 0x08u)) continue; /* deleted / LFN / volume label */
            decode_name(e, entry.name);
            if (!strcmp(entry.name, ".") || !strcmp(entry.name, "..")) continue;
            entry.is_directory = (e[11] & 0x10u) != 0;
            entry.first_cluster = ((uint32_t)le16(e + 20u) << 16) | le16(e + 26u);
            entry.size = le32(e + 28u);
            if (visit(context, &entry) != 0) return 1;
        }
        return -1;
    }
    uint32_t cluster = first_cluster, guard = 0;
    while (cluster >= 2u && !end_of_chain(fs, cluster) && guard++ < 100000u) {
        uint32_t base = cluster_offset(fs, cluster);
        for (uint32_t at = 0; at < cluster_bytes; at += 32u) {
            uint32_t within = at % fs->bytes_per_sector;
            if (!within && fat_read(fs, base + at, sector, fs->bytes_per_sector)) return -1;
            const uint8_t *e = sector + within;
            if (e[0] == 0x00) return 0;
            if (e[0] == 0xe5u || e[11] == 0x0fu || (e[11] & 0x08u)) continue;
            struct yn_fat_entry entry;
            memset(&entry, 0, sizeof(entry));
            decode_name(e, entry.name);
            if (!strcmp(entry.name, ".") || !strcmp(entry.name, "..")) continue;
            entry.is_directory = (e[11] & 0x10u) != 0;
            entry.first_cluster = ((uint32_t)le16(e + 20u) << 16) | le16(e + 26u);
            entry.size = le32(e + 28u);
            if (visit(context, &entry) != 0) return 1;
        }
        cluster = next_cluster(fs, cluster);
    }
    return 0;
}
struct find_ctx { const char *name; struct yn_fat_entry *result; int found; };
static int find_visit(void *opaque, const struct yn_fat_entry *entry)
{
    struct find_ctx *ctx = opaque;
    if (!strcmp(entry->name, ctx->name)) { *ctx->result = *entry; ctx->found = 1; return 1; }
    return 0;
}
static int find_in(struct yn_fat *fs, const struct yn_fat_entry *dir,
                   const char *name, struct yn_fat_entry *result)
{
    struct find_ctx ctx = {name, result, 0};
    int rc;
    if (fs->fat_bits != 32 && dir->first_cluster == 0)
        rc = walk_dir(fs, 0, fs->root_dir_start, 1, find_visit, &ctx);
    else
        rc = walk_dir(fs, dir->first_cluster, 0, 0, find_visit, &ctx);
    return rc >= 0 && ctx.found ? 1 : rc < 0 ? -1 : 0;
}
int yn_fat_mount(struct yn_fat *fs, yn_fat_read_fn read, void *context,
                 uint32_t image_size, uint32_t partition_offset)
{
    if (!fs || !read) return -1;
    memset(fs, 0, sizeof(*fs));
    fs->read = read; fs->context = context; fs->image_size = image_size;
    uint8_t bs[512];
    if (fat_read(fs, partition_offset, bs, sizeof(bs)) != 0) return -1;
    if (bs[510] != 0x55 || bs[511] != 0xaau) return -1;
    uint32_t bps = le16(bs + 11u);
    uint32_t spc = bs[13];
    uint32_t reserved = le16(bs + 14u);
    uint32_t fats = bs[16];
    uint32_t root_entries = le16(bs + 17u);
    uint32_t total16 = le16(bs + 19u);
    uint32_t fat16_sectors = le16(bs + 22u);
    uint32_t total32 = le32(bs + 32u);
    uint32_t fat32_sectors = le32(bs + 36u);
    uint32_t root_cluster = le32(bs + 44u);
    uint32_t total = total16 ? total16 : total32;
    if (bps != 512u && bps != 1024u && bps != 2048u && bps != 4096u) return -1;
    if (!spc || (spc & (spc - 1u)) || !reserved || !fats || !total) return -1;
    uint32_t fat_sectors = fat16_sectors ? fat16_sectors : fat32_sectors;
    if (!fat_sectors) return -1;
    uint32_t root_sectors = ((root_entries * 32u) + bps - 1u) / bps;
    uint32_t data_sectors = total - (reserved + fats * fat_sectors + root_sectors);
    uint32_t clusters = data_sectors / spc;
    fs->fat_bits = clusters < 4085u ? 12 : clusters < 65525u ? 16 : 32;
    if (fat32_sectors && root_entries == 0 && clusters >= 65525u) fs->fat_bits = 32;
    else if (fat16_sectors) fs->fat_bits = clusters < 4085u ? 12 : 16;
    fs->bytes_per_sector = bps;
    fs->sectors_per_cluster = spc;
    fs->fat_sectors = fat_sectors;
    fs->fats = fats;
    fs->fat_start = partition_offset + reserved * bps;
    fs->root_dir_start = fs->fat_start + fats * fat_sectors * bps;
    fs->data_start = fs->root_dir_start + root_sectors * bps;
    fs->root_cluster = fs->fat_bits == 32 ? root_cluster : 0;
    memset(&fs->root, 0, sizeof(fs->root));
    fs->root.is_directory = 1;
    fs->root.first_cluster = fs->root_cluster;
    strcpy(fs->root.name, ".");
    return 0;
}
int yn_fat_lookup(struct yn_fat *fs, const char *path, struct yn_fat_entry *entry)
{
    if (!fs || !path || !entry) return -1;
    struct yn_fat_entry current = fs->root;
    const char *p = path;
    while (*p == '/') ++p;
    while (*p) {
        char component[YN_FAT_NAME_MAX + 1u];
        size_t length = 0;
        while (*p && *p != '/') {
            if (length == YN_FAT_NAME_MAX) return -1;
            char c = *p++;
            if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
            component[length++] = c;
        }
        component[length] = 0;
        while (*p == '/') ++p;
        if (!length || !current.is_directory ||
            find_in(fs, &current, component, &current) != 1) return -1;
    }
    *entry = current;
    return 0;
}
int yn_fat_read_file(struct yn_fat *fs, const char *path, void *buffer,
                     size_t capacity, size_t *size_out)
{
    if (size_out) *size_out = 0;
    struct yn_fat_entry entry;
    if ((!buffer && capacity) || yn_fat_lookup(fs, path, &entry) != 0 ||
        entry.is_directory || entry.size > capacity) return -1;
    uint32_t cluster = entry.first_cluster, done = 0, guard = 0;
    uint32_t cluster_bytes = fs->sectors_per_cluster * fs->bytes_per_sector;
    static uint8_t bounce[4096];
    while (done < entry.size && cluster >= 2u && !end_of_chain(fs, cluster) &&
           guard++ < 1000000u) {
        uint32_t chunk = cluster_bytes;
        if (chunk > sizeof(bounce)) chunk = sizeof(bounce);
        /* read cluster in <=4096-byte (one bounce) pieces */
        for (uint32_t at = 0; at < cluster_bytes && done < entry.size; at += chunk) {
            uint32_t want = cluster_bytes - at;
            if (want > chunk) want = chunk;
            if (want > entry.size - done) want = entry.size - done;
            if (fat_read(fs, cluster_offset(fs, cluster) + at, bounce, want)) return -1;
            memcpy((uint8_t *)buffer + done, bounce, want);
            done += want;
        }
        cluster = next_cluster(fs, cluster);
    }
    if (done < entry.size) return -1;
    if (size_out) *size_out = entry.size;
    return 0;
}
struct list_ctx { yn_fat_visit_fn visit; void *context; };
static int list_visit(void *opaque, const struct yn_fat_entry *entry)
{
    struct list_ctx *ctx = opaque;
    return ctx->visit(ctx->context, entry->name, entry->size, entry->is_directory) != 0;
}
int yn_fat_list(struct yn_fat *fs, const char *path, yn_fat_visit_fn visit,
                void *context)
{
    if (!visit) return -1;
    struct yn_fat_entry directory;
    if (yn_fat_lookup(fs, path, &directory) != 0 || !directory.is_directory) return -1;
    struct list_ctx ctx = {visit, context};
    int rc;
    if (fs->fat_bits != 32 && directory.first_cluster == 0)
        rc = walk_dir(fs, 0, fs->root_dir_start, 1, list_visit, &ctx);
    else
        rc = walk_dir(fs, directory.first_cluster, 0, 0, list_visit, &ctx);
    return rc < 0 ? -1 : 0;
}
