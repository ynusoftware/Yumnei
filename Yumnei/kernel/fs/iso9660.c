#include "iso9660.h"
#include <string.h>

#define ISO_SECTOR_SIZE 2048u
#define ISO_PVD_SECTOR 16u
#define ISO_DIRECTORY 0x02u
static uint8_t iso_sector[ISO_SECTOR_SIZE];

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}
static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}
static int iso_read(struct yn_iso9660 *fs, uint32_t offset, void *buffer, size_t length)
{
    if (offset > fs->image_size || length > fs->image_size - offset) return -1;
    return fs->read(fs->context, offset, buffer, length);
}
static int decode_record(struct yn_iso9660 *fs, const uint8_t *record,
                         size_t available, struct yn_iso9660_entry *entry)
{
    size_t length = record[0];
    if (length < 34u || length > available || 33u + record[32] > length ||
        record[26] != 0 || record[27] != 0) return -1;
    uint32_t extent_le = le32(record + 2u), extent_be = be32(record + 6u);
    uint32_t size_le = le32(record + 10u), size_be = be32(record + 14u);
    if (extent_le != extent_be || size_le != size_be ||
        (uint64_t)extent_le * ISO_SECTOR_SIZE + size_le > fs->image_size) return -1;
    memset(entry, 0, sizeof(*entry));
    entry->extent = extent_le;
    entry->size = size_le;
    entry->flags = record[25];
    size_t name_length = record[32];
    if (name_length == 1u && (record[33] == 0u || record[33] == 1u)) {
        entry->name[0] = record[33] == 0u ? '.' : '.';
        entry->name[1] = record[33] == 0u ? 0 : '.';
        return 0;
    }
    size_t visible = name_length;
    for (size_t i = 0; i < name_length; ++i)
        if (record[33u + i] == ';') { visible = i; break; }
    if (visible && record[33u + visible - 1u] == '.') --visible;
    if (!visible) return -1;
    for (size_t i = 0; i < visible; ++i) {
        uint8_t c = record[33u + i];
        if (c == '/' || c == '\\' || c < 0x20u || c > 0x7eu) return -1;
        if (c >= 'A' && c <= 'Z') c = (uint8_t)(c + ('a' - 'A'));
        entry->name[i] = (char)c;
    }
    entry->name[visible] = 0;
    return 0;
}
int yn_iso9660_mount(struct yn_iso9660 *fs, yn_iso9660_read_fn read,
                     void *context, uint32_t image_size)
{
    if (!fs || !read || image_size < (ISO_PVD_SECTOR + 1u) * ISO_SECTOR_SIZE) return -1;
    memset(fs, 0, sizeof(*fs));
    fs->read = read;
    fs->context = context;
    fs->image_size = image_size;
    uint32_t pvd = ISO_PVD_SECTOR * ISO_SECTOR_SIZE;
    if (iso_read(fs, pvd, iso_sector, sizeof(iso_sector)) != 0 ||
        iso_sector[0] != 1u || memcmp(iso_sector + 1u, "CD001", 5u) != 0 ||
        iso_sector[6] != 1u || le16(iso_sector + 128u) != ISO_SECTOR_SIZE ||
        be16(iso_sector + 130u) != ISO_SECTOR_SIZE) return -1;
    uint32_t sectors = le32(iso_sector + 80u);
    if (sectors < ISO_PVD_SECTOR + 1u ||
        (uint64_t)sectors * ISO_SECTOR_SIZE > image_size) return -1;
    fs->image_size = sectors * ISO_SECTOR_SIZE;
    if (decode_record(fs, iso_sector + 156u,
                      sizeof(iso_sector) - 156u, &fs->root) != 0 ||
        !(fs->root.flags & ISO_DIRECTORY)) return -1;
    return 0;
}
static int find_in_directory(struct yn_iso9660 *fs,
                             const struct yn_iso9660_entry *directory,
                             const char *name, struct yn_iso9660_entry *result)
{
    if (!(directory->flags & ISO_DIRECTORY)) return -1;
    for (uint32_t at = 0, sector_at = 0; at < directory->size;) {
        sector_at = at % ISO_SECTOR_SIZE;
        uint32_t want = ISO_SECTOR_SIZE - sector_at;
        if (want > directory->size - at) want = directory->size - at;
        uint64_t file_offset = (uint64_t)directory->extent * ISO_SECTOR_SIZE + at;
        if (file_offset > UINT32_MAX ||
            iso_read(fs, (uint32_t)file_offset, iso_sector + sector_at, want) != 0)
            return -1;
        uint32_t limit = sector_at + want, pos = sector_at;
        while (pos < limit) {
            uint8_t n = iso_sector[pos];
            if (!n) break;
            if (n > limit - pos) return -1;
            struct yn_iso9660_entry entry;
            if (decode_record(fs, iso_sector + pos, n, &entry) != 0) return -1;
            if (strcmp(entry.name, ".") && strcmp(entry.name, "..") &&
                strcmp(entry.name, name) == 0) { *result = entry; return 1; }
            pos += n;
            at += n;
        }
        if (pos >= limit) {
            uint32_t next = ((at / ISO_SECTOR_SIZE) + 1u) * ISO_SECTOR_SIZE;
            if (next <= at) return -1;
            at = next;
        }
    }
    return 0;
}
int yn_iso9660_lookup(struct yn_iso9660 *fs, const char *path,
                      struct yn_iso9660_entry *entry)
{
    if (!fs || !path || !entry) return -1;
    struct yn_iso9660_entry current = fs->root;
    const char *p = path;
    while (*p == '/') ++p;
    while (*p) {
        char component[YN_ISO9660_NAME_MAX + 1u];
        size_t length = 0;
        while (*p && *p != '/') {
            if (length == YN_ISO9660_NAME_MAX) return -1;
            char c = *p++;
            if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
            component[length++] = c;
        }
        component[length] = 0;
        while (*p == '/') ++p;
        if (!length || find_in_directory(fs, &current, component, &current) != 1)
            return -1;
    }
    *entry = current;
    return 0;
}
int yn_iso9660_read_file(struct yn_iso9660 *fs, const char *path,
                         void *buffer, size_t capacity, size_t *size_out)
{
    if (size_out) *size_out = 0;
    struct yn_iso9660_entry entry;
    if ((!buffer && capacity) ||
        yn_iso9660_lookup(fs, path, &entry) != 0 ||
        (entry.flags & ISO_DIRECTORY) || entry.size > capacity) return -1;
    uint64_t offset = (uint64_t)entry.extent * ISO_SECTOR_SIZE;
    if (offset > UINT32_MAX ||
        iso_read(fs, (uint32_t)offset, buffer, entry.size) != 0) return -1;
    if (size_out) *size_out = entry.size;
    return 0;
}
int yn_iso9660_list(struct yn_iso9660 *fs, const char *path,
                    yn_iso9660_visit_fn visit, void *context)
{
    if (!visit) return -1;
    struct yn_iso9660_entry directory;
    if (yn_iso9660_lookup(fs, path, &directory) != 0 ||
        !(directory.flags & ISO_DIRECTORY)) return -1;
    for (uint32_t at = 0; at < directory.size;) {
        uint32_t sector_at = at % ISO_SECTOR_SIZE;
        uint32_t want = ISO_SECTOR_SIZE - sector_at;
        if (want > directory.size - at) want = directory.size - at;
        uint64_t file_offset = (uint64_t)directory.extent * ISO_SECTOR_SIZE + at;
        if (file_offset > UINT32_MAX ||
            iso_read(fs, (uint32_t)file_offset, iso_sector + sector_at, want) != 0)
            return -1;
        uint32_t limit = sector_at + want, pos = sector_at;
        while (pos < limit) {
            uint8_t n = iso_sector[pos];
            if (!n) break;
            if (n > limit - pos) return -1;
            struct yn_iso9660_entry entry;
            if (decode_record(fs, iso_sector + pos, n, &entry) != 0) return -1;
            if (strcmp(entry.name, ".") && strcmp(entry.name, "..") &&
                visit(context, entry.name, entry.size,
                      !!(entry.flags & ISO_DIRECTORY)) != 0) return 1;
            pos += n;
            at += n;
        }
        if (pos >= limit) {
            uint32_t next = ((at / ISO_SECTOR_SIZE) + 1u) * ISO_SECTOR_SIZE;
            if (next <= at) return -1;
            at = next;
        }
    }
    return 0;
}
