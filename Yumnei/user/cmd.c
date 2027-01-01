/* Every command in /exf is built from this file with one -DCMD_<name>. */
#include "lib.h"
#ifdef CMD_wrtf
#include "kernel/drivers/keyboard.h"
static void console_write(const char *s) { print(s); }
static void console_clear(void) { sys(SYS_CLEAR, 0, 0, 0); }
static uint8_t console_color(void) { return (uint8_t)sys(SYS_COLOR, 0, 0, 0); }
int keyboard_poll_key(void) { return (int)sys(SYS_KEY, 0, 0, 0); }
static int yn_rootfs_read(const char *path, void *buffer, size_t capacity, size_t *size)
{
    long n = sys(SYS_READ, (long)path, (long)buffer, (long)capacity);
    if (n < 0) return -1;
    *size = (size_t)n;
    return 0;
}
static int yn_rootfs_write(const char *path, const void *buffer, size_t n)
{
    return (int)sys(SYS_SAVE, (long)path, (long)buffer, (long)n);
}
static int yn_rootfs_exists(const char *path) { return (int)sys(SYS_EXISTS, (long)path, 0, 0); }
#include "wrtf64.h"
#endif
#ifdef CMD_yex
#include "kernel/user/yex.h"
int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
    return 0;
}
#include "kernel/user/yex.c"
#endif

static char arg_text[512];
static char *argv[81];
#if defined(CMD_cat) || defined(CMD_lsf) || defined(CMD_ypt) || defined(CMD_yex) || defined(CMD_cfl) || defined(CMD_rnv) || defined(CMD_glp) || defined(CMD_sysfetch)
static char file[300000];
static long load(const char *path) { return sys(SYS_READ, (long)path, (long)file, sizeof(file)); }
#endif

#ifdef CMD_cfl
/* cfl is Yumnei's cp: cfl <source> <dest>, or cfl <source>... <dir>.
   Directories are not copied recursively (like cp without -r). */
static char cfl_dest[256];
static char cfl_list[2048];
static const char *cfl_base(const char *p)
{
    const char *b = p;
    for (const char *q = p; *q; ++q) if (*q == '/') b = q + 1;
    return b;
}
static int cfl_is_dir(const char *p)
{
    return sys(SYS_LIST, (long)p, (long)cfl_list, sizeof(cfl_list)) >= 0;
}
static int cfl_copy(const char *src, const char *dst)
{
    if (cfl_is_dir(src)) {
        print("cfl: -r not supported; omitting directory "); print(src); print("\n");
        return 1;
    }
    long n = load(src);
    if (n < 0) { print("cfl: cannot read "); print(src); print("\n"); return 1; }
    const char *target = dst;
    if (cfl_is_dir(dst) || dst[strlen(dst) - 1] == '/') {
        const char *base = cfl_base(src);
        size_t dl = strlen(dst), bl = strlen(base), at = 0;
        if (dl + 1u + bl + 1u > sizeof(cfl_dest)) {
            print("cfl: destination path too long\n"); return 1;
        }
        memcpy(cfl_dest, dst, dl);
        at = dl;
        if (at && cfl_dest[at - 1] != '/') cfl_dest[at++] = '/';
        memcpy(cfl_dest + at, base, bl + 1u);
        target = cfl_dest;
    }
    if (sys(SYS_SAVE, (long)target, (long)file, n) != 0) {
        print("cfl: cannot create "); print(target); print("\n"); return 1;
    }
    return 0;
}
static int cfl_command(int argc, char **argv)
{
    if (argc < 3) {
        print("Usage: cfl <source> <destination>\n"
              "       cfl <source>... <directory>\n");
        return 1;
    }
    int failed = 0;
    if (argc == 3) {
        failed = cfl_copy(argv[1], argv[2]);
    } else {
        const char *dir = argv[argc - 1];
        if (!cfl_is_dir(dir)) {
            print("cfl: target "); print(dir);
            print(" is not a directory (multiple sources need one)\n");
            return 1;
        }
        for (int i = 1; i < argc - 1; ++i)
            if (cfl_copy(argv[i], dir)) failed = 1;
    }
    return failed;
}
#endif
#if defined(CMD_echo) || defined(CMD_whoami)
static const char *info(int what)
{
    static char value[512];
    sys(SYS_INFO, what, (long)value, sizeof(value));
    return value;
}
#endif

/* ---- rnv (move/rename, Yumnei's mv) and glp (line grep) ---- */
#if defined(CMD_rnv)
static char rnv_lists[4][4096];
static int rnv_is_dir(const char *p)
{
    static char probe[64];
    return sys(SYS_LIST, (long)p, (long)probe, sizeof(probe)) >= 0;
}
static int rnv_join(char *out, size_t cap, const char *dir, const char *name)
{
    size_t at = 0;
    for (const char *p = dir; *p && at + 1u < cap; ++p) out[at++] = *p;
    if (at && out[at - 1] != '/' && at + 1u < cap) out[at++] = '/';
    for (const char *p = name; *p && at + 1u < cap; ++p) out[at++] = *p;
    if (at + 1u >= cap && name[0]) return -1;
    out[at] = 0;
    return 0;
}
static const char *rnv_base(const char *p)
{
    const char *b = p;
    for (const char *q = p; *q; ++q) if (*q == '/') b = q + 1;
    return b;
}
static int rnv_copy_file(const char *src, const char *dst)
{
    long n = load(src);
    if (n < 0) { print("rnv: cannot read "); print(src); print("\n"); return 1; }
    if (sys(SYS_SAVE, (long)dst, (long)file, n) != 0) {
        print("rnv: cannot create "); print(dst); print("\n"); return 1;
    }
    return 0;
}
static int rnv_copy_tree(const char *src, const char *dst, unsigned depth)
{
    if (depth >= 4u) { print("rnv: directory too deep\n"); return 1; }
    long listed = sys(SYS_LIST, (long)src, (long)rnv_lists[depth], sizeof(rnv_lists[depth]));
    if (listed < 0) { print("rnv: cannot list "); print(src); print("\n"); return 1; }
    int failed = 0;
    char *buf = rnv_lists[depth];
    size_t at = 0;
    while (at < (size_t)listed) {
        while (at < (size_t)listed && buf[at] == ' ') ++at;
        char name[256];
        size_t nl = 0;
        while (at < (size_t)listed && buf[at] != '\n' && nl + 1u < sizeof(name))
            name[nl++] = buf[at++];
        name[nl] = 0;
        while (at < (size_t)listed && buf[at] != '\n') ++at;
        if (at < (size_t)listed) ++at;
        if (!nl) continue;
        char child_src[512], child_dst[512];
        if (rnv_join(child_src, sizeof(child_src), src, name) != 0 ||
            rnv_join(child_dst, sizeof(child_dst), dst, name) != 0) {
            print("rnv: path too long\n"); return 1;
        }
        if (rnv_is_dir(child_src)) {
            if (sys(SYS_MKDIR, (long)child_dst, 0, 0) != 0 && !rnv_is_dir(child_dst)) {
                print("rnv: cannot create directory "); print(child_dst); print("\n");
                failed = 1;
                continue;
            }
            if (rnv_copy_tree(child_src, child_dst, depth + 1u)) failed = 1;
        } else if (rnv_copy_file(child_src, child_dst)) {
            failed = 1;
        }
    }
    return failed;
}
static int rnv_command(int argc, char **argv)
{
    if (argc != 3) {
        print("Usage: rnv <source> <destination>\n");
        return 1;
    }
    const char *src = argv[1], *dst = argv[2];
    if (!sys(SYS_EXISTS, (long)src, 0, 0) && !rnv_is_dir(src)) {
        print("rnv: cannot stat "); print(src); print("\n");
        return 1;
    }
    static char target_buf[512];
    const char *target = dst;
    if (rnv_is_dir(src)) {
        if (rnv_is_dir(dst) || dst[strlen(dst) - 1] == '/') {
            if (rnv_join(target_buf, sizeof(target_buf), dst, rnv_base(src)) != 0) {
                print("rnv: destination path too long\n"); return 1;
            }
            target = target_buf;
        }
        if (rnv_copy_tree(src, target, 0)) return 1;
        if (sys(SYS_REMOVE, (long)src, 1, 0) != 0) {
            print("rnv: copied but could not remove "); print(src); print("\n");
            return 1;
        }
        return 0;
    }
    if (rnv_is_dir(dst) || dst[strlen(dst) - 1] == '/') {
        if (rnv_join(target_buf, sizeof(target_buf), dst, rnv_base(src)) != 0) {
            print("rnv: destination path too long\n"); return 1;
        }
        target = target_buf;
    }
    if (rnv_copy_file(src, target)) return 1;
    if (sys(SYS_REMOVE, (long)src, 0, 0) != 0) {
        print("rnv: copied but could not remove "); print(src); print("\n");
        return 1;
    }
    return 0;
}
#endif

#if defined(CMD_glp)
static int glp_fold(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int glp_contains(const char *line, size_t len, const char *pat, size_t plen, int fold)
{
    if (!plen) return 1;
    if (plen > len) return 0;
    for (size_t i = 0; i + plen <= len; ++i) {
        size_t k = 0;
        while (k < plen) {
            int a = (uint8_t)line[i + k], b = (uint8_t)pat[k];
            if (fold) { a = glp_fold(a); b = glp_fold(b); }
            if (a != b) break;
            ++k;
        }
        if (k == plen) return 1;
    }
    return 0;
}
static int glp_command(int argc, char **argv)
{
    int fold = 0, first = 1;
    if (argc > 1 && streq(argv[1], "-i")) { fold = 1; first = 2; }
    if (argc - first < 2) {
        print("Usage: glp [-i] <pattern> <file>...\n");
        return 1;
    }
    const char *pat = argv[first];
    size_t plen = strlen(pat);
    int many = argc - first > 2;
    int found = 0, failed = 0;
    for (int a = first + 1; a < argc; ++a) {
        long n = load(argv[a]);
        if (n < 0) {
            print("glp: cannot read "); print(argv[a]); print("\n");
            failed = 1;
            continue;
        }
        size_t start = 0;
        for (long i = 0; i <= n; ++i) {
            if (i < n && file[i] != '\n') continue;
            if (i == n && start == (size_t)n) break;
            if (glp_contains(file + start, (size_t)i - start, pat, plen, fold)) {
                if (many) { print(argv[a]); print(":"); }
                write_bytes(file + start, (size_t)i - start);
                print("\n");
                found = 1;
            }
            start = (size_t)i + 1u;
        }
    }
    return found ? 0 : (failed ? 2 : 1);
}
#endif

#if defined(CMD_sysfetch)
/* sysfetch: Yumnei's neofetch. Not part of the base COMMANDS list; it is
   shipped as the `sysfetch` package from YumneiPKG (ypt ins sysfetch). */
static void sysfetch_copy(unsigned char *dst, unsigned cap, const char *src)
{
    unsigned at = 0;
    while (src[at] && at + 1u < cap) { dst[at] = src[at]; ++at; }
    dst[at] = 0;
}
static void sysfetch_info(unsigned what, char *buf, unsigned cap)
{
    buf[0] = 0;
    sys(SYS_INFO, what, (long)buf, cap);
}
/* First line of a small system file into out (out is NUL terminated). */
static void sysfetch_first_line(const char *path, char *out, unsigned cap)
{
    out[0] = 0;
    long n = load(path);
    if (n < 0) return;
    unsigned at = 0;
    while (at < (unsigned)n && file[at] != '\n' && at + 1u < cap) {
        out[at] = file[at];
        ++at;
    }
    out[at] = 0;
    while (at && (out[at - 1] == ' ' || out[at - 1] == '\r')) out[--at] = 0;
}
/* Value after "<key>" in the first line of a /sys-style file. */
static void sysfetch_field(const char *path, const char *key, char *out, unsigned cap)
{
    static char line[256];
    sysfetch_first_line(path, line, sizeof(line));
    const char *found = 0;
    unsigned kl = strlen(key);
    for (const char *p = line; *p; ++p) {
        unsigned i = 0;
        while (key[i] && p[i] == key[i]) ++i;
        if (!key[i] && i == kl) { found = p + kl; break; }
    }
    if (!found) { out[0] = 0; return; }
    while (*found == ' ') ++found;
    sysfetch_copy((unsigned char *)out, cap, found);
}
static int sysfetch_command(int argc, char **argv)
{
    (void)argv;
    if (argc != 1) { print("Usage: sysfetch\n"); return 1; }
    static char user[64], host[128], os[128], cpu[128], disk[128], net[160];
    static char memline[256], uptime[32], pkgs[16];
    sysfetch_info(0, user, sizeof(user));
    sysfetch_first_line("/etc/hostname", host, sizeof(host));
    sysfetch_first_line("/sys/version", os, sizeof(os));
    sysfetch_field("/sys/cpu", "model:", cpu, sizeof(cpu));
    sysfetch_first_line("/sys/memory", memline, sizeof(memline));
    sysfetch_field("/sys/disk", "size MiB:", disk, sizeof(disk));
    if (disk[0]) {
        unsigned at = strlen(disk);
        const char *unit = " MiB";
        while (*unit && at + 1u < sizeof(disk)) disk[at++] = *unit++;
        disk[at] = 0;
    }
    sysfetch_first_line("/sys/network", net, sizeof(net));
    /* uptime: milliseconds -> "Xh Ym" / "Xm Ys" / "Ys" */
    sysfetch_info(3, uptime, sizeof(uptime));
    {
        unsigned long ms = 0;
        for (const char *p = uptime; *p >= '0' && *p <= '9'; ++p)
            ms = ms * 10ul + (unsigned long)(*p - '0');
        unsigned long secs = ms / 1000ul;
        static char up[48];
        unsigned at = 0;
        char num[24];
        unsigned long parts[3] = {secs / 3600ul, (secs / 60ul) % 60ul, secs % 60ul};
        int started = 0;
        for (unsigned part = 0; part < 3; ++part) {
            if (!started && !parts[part] && part < 2) continue;
            if (started) up[at++] = ' ';
            started = 1;
            unsigned v = (unsigned)parts[part], rn = 0;
            char rev[12];
            if (!v) rev[rn++] = '0';
            while (v) { rev[rn++] = (char)('0' + v % 10u); v /= 10u; }
            while (rn) up[at++] = rev[--rn];
            up[at++] = part == 0 ? 'h' : part == 1 ? 'm' : 's';
        }
        up[at] = 0;
        sysfetch_copy((unsigned char *)uptime, sizeof(uptime), up);
        (void)num;
    }
    /* package count: one "version":"..." entry per installed package */
    {
        unsigned count = 0;
        long n = load("/var/lib/ypt/installed.json");
        if (n > 0) {
            const char *needle = "\"version\":\"";
            unsigned nl = strlen(needle);
            for (long i = 0; i + (long)nl <= n; ++i) {
                unsigned k = 0;
                while (k < nl && file[i + (long)k] == needle[k]) ++k;
                if (k == nl) { ++count; i += (long)nl - 1; }
            }
        }
        unsigned v = count, rn = 0;
        char rev[12];
        if (!v) rev[rn++] = '0';
        while (v) { rev[rn++] = (char)('0' + v % 10u); v /= 10u; }
        unsigned at = 0;
        while (rn) pkgs[at++] = rev[--rn];
        pkgs[at] = 0;
    }
    static const char *const art[] = {
        "   Y     Y  ",
        "    Y   Y   ",
        "     Y Y    ",
        "      Y     ",
        "      Y     ",
        "      Y     ",
        "            ",
    };
    static char rows[14][160];
    unsigned ri = 0;
    /* row 0: user@host */
    {
        unsigned at = 0;
        for (const char *p = user; *p && at + 1u < sizeof(rows[0]); ++p) rows[ri][at++] = *p;
        if (at + 1u < sizeof(rows[0])) rows[ri][at++] = '@';
        for (const char *p = host; *p && at + 1u < sizeof(rows[0]); ++p) rows[ri][at++] = *p;
        rows[ri][at] = 0;
        ++ri;
    }
    sysfetch_copy((unsigned char *)rows[ri], sizeof(rows[ri]), "-------------");
    ++ri;
    const char *labels[11];
    const char *values[11];
    labels[0] = "OS: ";       values[0] = os;
    labels[1] = "Uptime: ";   values[1] = uptime;
    labels[2] = "Packages: "; values[2] = pkgs;
    labels[3] = "Shell: ";    values[3] = "yumnei-sh";
    labels[4] = "Resolution: "; values[4] = "80x25 (text)";
    labels[5] = "CPU: ";      values[5] = cpu;
    labels[6] = "Memory: ";   values[6] = memline;
    labels[7] = "Disk: ";     values[7] = disk;
    labels[8] = "Network: ";  values[8] = net;
    labels[9] = "Theme: ";    values[9] = "see home .thmconf";
    labels[10] = 0;           values[10] = 0;
    for (unsigned i = 0; labels[i]; ++i) {
        unsigned at = 0;
        for (const char *p = labels[i]; *p && at + 1u < sizeof(rows[ri]); ++p) rows[ri][at++] = *p;
        for (const char *p = values[i]; *p && at + 1u < sizeof(rows[ri]); ++p) rows[ri][at++] = *p;
        rows[ri][at] = 0;
        ++ri;
    }
    unsigned art_n = sizeof(art) / sizeof(art[0]);
    unsigned total = ri > art_n ? ri : art_n;
    for (unsigned i = 0; i < total; ++i) {
        if (i < art_n) { print(art[i]); print("  "); }
        else print("              ");
        if (i < ri) print(rows[i]);
        print("\n");
    }
    (void)disk;
    return 0;
}
#endif

#if defined(CMD_dns)
static int dns_valid_ip(const char *s)
{
    int oct = 0, digits = 0, dots = 0;
    for (const char *p = s;; ++p) {
        if (*p >= '0' && *p <= '9') {
            oct = oct * 10 + (*p - '0');
            if (++digits > 3 || oct > 255) return 0;
        } else if (*p == '.' && digits) {
            if (++dots > 3 || oct > 255) return 0;
            oct = 0; digits = 0;
        } else if (!*p) {
            return dots == 3 && digits && oct <= 255;
        } else return 0;
    }
}
#endif

static int command(int argc)
{
    (void)argc;
#if defined(CMD_ls)
    static char names[32768];
    if (argc > 2) { print("Usage: ls [path]\n"); return 1; }
    const char *path = argc == 2 ? argv[1] : ".";
    long n = sys(SYS_LIST, (long)path, (long)names, sizeof(names));
    if (n < 0) { print("ls: cannot read directory\n"); return 1; }
    write_bytes(names, (size_t)n);
#elif defined(CMD_pwd)
    static char cwd[512];
    sys(SYS_INFO, 1, (long)cwd, sizeof(cwd));
    print(cwd); print("\n");
#elif defined(CMD_cat)
    if (argc != 2) { print("Usage: cat <file>\n"); return 1; }
    long n = load(argv[1]);
    if (n < 0) { print("cat: file not found or too large\n"); return 1; }
    write_bytes(file, (size_t)n);
    if (!n || file[n - 1] != '\n') print("\n");
#elif defined(CMD_lsf)
    if (argc != 2) { print("Usage: lsf <file>\n"); return 1; }
    long n = load(argv[1]), line = 1;
    if (n < 0) { print("lsf: cannot read file\n"); return 1; }
    for (long start = 0, i = 0; i <= n; i++) {
        if (i < n && file[i] != '\n') continue;
        if (i == n && start == n) break;
        if (i > start) {
            for (long p = line; p < 100000; p *= 10) print(" ");
            print_number(line++); print("\t"); write_bytes(file + start, (size_t)(i - start));
        }
        print("\n");
        start = i + 1;
    }
#elif defined(CMD_echo)
    for (int i = 1; i < argc; i++) {
        const char *word = argv[i];
        if (i > 1) print(" ");
        if (word[0] == '-' && word[1] == '|' && (!word[2] || word[2] == '/')) { print(info(2)); word += 2; }
        print(word);
    }
    print("\n");
#elif defined(CMD_whoami)
    print(info(0)); print("\n");
#elif defined(CMD_uname)
    print("Yumnei 2.2.9 x86_64\n");
#elif defined(CMD_clear)
    sys(SYS_CLEAR, 0, 0, 0);
#elif defined(CMD_status)
    if (argc != 1) { print("Usage: status\n"); return 1; }
    sys(SYS_STATUS, 0, 0, 0);
#elif defined(CMD_dircrt)
    if (argc < 2) { print("Usage: dircrt <directory>...\n"); return 1; }
    int failed = 0;
    for (int i = 1; i < argc; i++)
        if (sys(SYS_MKDIR, (long)argv[i], 0, 0) != 0) {
            print("dircrt: cannot create "); print(argv[i]);
            print(" (it exists, or the parent directory is missing)\n");
            failed = 1;
        }
    return failed;
#elif defined(CMD_wp)
    if (argc != 3 || argv[1][0] != '-') {
        print("Usage: wp [-n] [-f] <path>\n"
              "  -n  remove without confirmation\n"
              "  -f  remove a directory and its contents\n");
        return 1;
    }
    int force = 0, recursive = 0;
    for (const char *flag = argv[1] + 1; *flag; ++flag) {
        if (*flag == 'n') force = 1;
        else if (*flag == 'f') recursive = 1;
        else { print("wp: unknown option\n"); return 1; }
    }
    if (!force) {
        print("Remove "); print(argv[2]); print("? [y/N] ");
        long key = sys(SYS_KEY, 0, 0, 0);
        print("\n");
        if (key != 'y' && key != 'Y') { print("wp: cancelled\n"); return 1; }
    }
    if (sys(SYS_REMOVE, (long)argv[2], recursive, 0) != 0) {
        print("wp: could not remove file or directory (check path, type, and permissions)\n");
        return 1;
    }
    return 0;
#elif defined(CMD_mntu)
    if (argc == 2 && streq(argv[1], "-u")) {
        if (sys(SYS_MOUNT, (long)"", (long)"", 0) != 0) { print("mntu: nothing mounted, or permission denied\n"); return 1; }
        return 0;
    }
    if (argc != 3) { print("Usage: raex mntu <cd0|usb0> <directory>\n       raex mntu -u\n"); return 1; }
    long result = sys(SYS_MOUNT, (long)argv[1], (long)argv[2], 0);
    if (result == -2) print("mntu: no drive or disc found\n");
    else if (result == -3) print("mntu: no ISO9660, FAT12/16/32 filesystem on the media\n");
    else if (result == -4) print("mntu: the mount point must be an existing directory\n");
    else if (result == -5) print("mntu: something is already mounted (raex mntu -u)\n");
    else if (result) print("mntu: failed (root only; devices are cd0 and usb0)\n");
    else { print("Mounted "); print(argv[1]); print(" read-only on "); print(argv[2]); print("\n"); }
    return result != 0;
#elif defined(CMD_upd)
    if (argc != 2) { print("Usage: raex upd <mountpoint>\n"); return 1; }
    if (sys(SYS_UPDATE, (long)argv[1], 0, 0) != 0) {
        print("upd: update failed (root only; media needs exf, ess, etc or var)\n");
        return 1;
    }
    print("upd: system update complete; /home and accounts were preserved\n");
#elif defined(CMD_cfl)
    return cfl_command(argc, argv);
#elif defined(CMD_rnv)
    return rnv_command(argc, argv);
#elif defined(CMD_glp)
    return glp_command(argc, argv);
#elif defined(CMD_cdchk)
    /* cdchk: print raw IDE signatures and AHCI port dump for CD debugging. */
    if (argc != 1) { print("Usage: cdchk\n"); return 1; }
    static char diag[2048];
    long dn = sys(SYS_CDCHK, 0, (long)diag, sizeof(diag));
    if (dn < 0) { print("cdchk: diagnostics unavailable\n"); return 1; }
    write_bytes(diag, (size_t)dn);
    return 0;
#elif defined(CMD_dvls)
    /* dvls: lsblk-style block device listing from the kernel inventory. */
    if (argc != 1) { print("Usage: dvls\n"); return 1; }
    static char blocks[4096];
    long bn = sys(SYS_BLOCKS, 0, (long)blocks, sizeof(blocks));
    if (bn < 0) { print("dvls: cannot list block devices\n"); return 1; }
    write_bytes(blocks, (size_t)bn);
    return 0;
#elif defined(CMD_dns)
    /* dns                 show configured nameservers
       dns <ip1> [ip2]     write /etc/resolv.conf (root; e.g. Cloudflare) */
    if (argc == 1) {
        static char rc[512];
        long n = sys(SYS_READ, (long)"/etc/resolv.conf", (long)rc, sizeof(rc) - 1);
        if (n <= 0) {
            print("No /etc/resolv.conf; using DHCP DNS, then 10.0.2.3 and\n"
                  "Cloudflare 1.1.1.1 / 1.0.0.1.\n"
                  "Set with: raex dns 1.1.1.1 1.0.0.1\n");
            return 0;
        }
        rc[n] = 0;
        print(rc);
        return 0;
    }
    if (argc > 3) { print("Usage: dns [primary-ip] [secondary-ip]\n"); return 1; }
    if (!dns_valid_ip(argv[1]) || (argc == 3 && !dns_valid_ip(argv[2]))) {
        print("dns: invalid IPv4 address\n");
        return 1;
    }
    static char conf[160];
    unsigned at = 0;
    const char *l1 = "nameserver ";
    while (*l1 && at + 1u < sizeof(conf)) conf[at++] = *l1++;
    for (const char *p = argv[1]; *p && at + 1u < sizeof(conf);) conf[at++] = *p++;
    conf[at++] = '\n';
    if (argc == 3) {
        const char *l2 = "nameserver ";
        while (*l2 && at + 1u < sizeof(conf)) conf[at++] = *l2++;
        for (const char *p = argv[2]; *p && at + 1u < sizeof(conf);) conf[at++] = *p++;
        conf[at++] = '\n';
    }
    if (sys(SYS_SAVE, (long)"/etc/resolv.conf", (long)conf, at) != 0) {
        print("dns: cannot write /etc/resolv.conf (try: raex dns ...)\n");
        return 1;
    }
    print("DNS set to ");
    print(argv[1]);
    if (argc == 3) { print(" and "); print(argv[2]); }
    print("\n");
    return 0;
#elif defined(CMD_chkif) || defined(CMD_ckif)
    /* chkif <name>: report whether /exf/<name>.yex exists.
       Prints the full path on success, "no <name>.yex in /exf" otherwise.
       ckif is a short alias with identical behaviour. */
    if (argc != 2) { print("Usage: chkif <command-name>\n"); return 1; }
    static char chk_path[256];
    {
        const char *name = argv[1];
        size_t nl = strlen(name), at = 0;
        int has_ext = nl > 4u && streq(name + nl - 4u, ".yex");
        const char *prefix = "/exf/";
        while (*prefix && at < sizeof(chk_path) - 6u) chk_path[at++] = *prefix++;
        for (size_t i = 0; i < nl && at < sizeof(chk_path) - 6u; ++i) chk_path[at++] = name[i];
        if (!has_ext) {
            const char *ext = ".yex";
            while (*ext && at < sizeof(chk_path) - 1u) chk_path[at++] = *ext++;
        }
        chk_path[at] = 0;
    }
    if (sys(SYS_EXISTS, (long)chk_path, 0, 0)) {
        print(chk_path); print("\n");
        return 0;
    }
    print("no ");
    print(chk_path + 5); /* skip "/exf/" */
    print(" in /exf\n");
    return 1;
#elif defined(CMD_sysfetch)
    return sysfetch_command(argc, argv);
#elif defined(CMD_wrtf)
    if (argc != 2) { print("Usage: wrtf <file>\n"); return 1; }
    shell_wrtf(argv[1]);
#elif defined(CMD_fetin)
    if (argc < 2 || argc > 3) { print("Usage: fetin <http(s)-url> [file]\n"); return 1; }
    const char *target = argc == 3 ? argv[2] : "index.html";
    if (!((argv[1][0] == 'h' && argv[1][1] == 't' && argv[1][2] == 't' &&
           argv[1][3] == 'p' && argv[1][4] == ':' && argv[1][5] == '/' &&
           argv[1][6] == '/') ||
          (argv[1][0] == 'h' && argv[1][1] == 't' && argv[1][2] == 't' &&
           argv[1][3] == 'p' && argv[1][4] == 's' && argv[1][5] == ':' &&
           argv[1][6] == '/' && argv[1][7] == '/'))) {
        print("fetin: only http:// and https:// URLs are supported\n");
        return 1;
    }
    long n = sys(SYS_DOWNLOAD, (long)argv[1], (long)target, 0);
    if (n >= 0) {
        print("Saved "); print_number(n); print(" bytes to "); print(target); print("\n");
        return 0;
    }
    if (n == -1) print("fetin: no supported Ethernet card");
    else if (n == -2) print("fetin: no network address (DHCP failed; check cable/adapter type e1000)");
    else if (n == -3) print("fetin: bad URL");
    else if (n == -4) print("fetin: cannot resolve the host name");
    else if (n == -5) print("fetin: cannot connect");
    else if (n == -6) print("fetin: transfer incomplete or over 268 KiB");
    else if (n == -7) print("fetin: cannot write the file");
    else if (n == -101) print("fetin: TLS handshake failed");
    else if (n == -102) print("fetin: TLS certificate verification failed");
    else { print("fetin: HTTP "); print_number(-n); }
    print("\n");
    return 1;
#elif defined(CMD_raex)
    print("raex: this is a shell built-in (run: raex <command>)\n");
    return 1;
#elif defined(CMD_ypt)
    if (argc == 1 || (argc == 2 && streq(argv[1], "help"))) {
        print("YPT - Yumnei Package Tool\n"
              "Usage: ypt <status|fetch|list|db|ins|help>\n"
              "       ypt fetch       download pkgdb.list from YumneiPKG\n"
              "       ypt ins <name|file.ypkg>  install (auto-fetches from YumneiPKG)\n");
    } else if (argc == 2 && streq(argv[1], "status")) {
        print("Database: /var/lib/ypt/installed.json\nRepositories: /etc/ypt/repos.d/\n"
              "Package list: /var/lib/ypt/pkgdb.list (ypt fetch)\n"
              "Repository: https://github.com/ynusoftware/YumneiPKG\n");
    } else if (argc == 2 && (streq(argv[1], "fetch") || streq(argv[1], "update"))) {
        long n = sys(SYS_DOWNLOAD,
                     (long)"https://raw.githubusercontent.com/ynusoftware/YumneiPKG/main/pkgdb.list",
                     (long)"/var/lib/ypt/pkgdb.list", 0);
        if (n < 0) {
            print("ypt: fetch failed: ");
            if (n == -1) print("no supported Ethernet card (Intel PRO/1000 e1000 required)");
            else if (n == -2) print("no network address (DHCP failed; check cable/adapter type)");
            else if (n == -4) {
                print("cannot resolve the host name (DNS)\n");
                static char dnsdiag[192];
                if (sys(SYS_INFO, 4, (long)dnsdiag, sizeof(dnsdiag)) > 0) {
                    print("dns: ");
                    print(dnsdiag);
                }
            }
            else if (n == -101) print("TLS handshake failed");
            else if (n == -102) print("TLS certificate verification failed");
            else { print("("); print_number(-n); print(")"); }
            print("\n");
            return 1;
        }
        print("ypt: fetched ");
        print_number(n);
        print(" bytes to /var/lib/ypt/pkgdb.list\n");
    } else if (argc == 2 && streq(argv[1], "list")) {
        long n = load("/var/lib/ypt/pkgdb.list");
        if (n < 0) { print("ypt: no pkgdb.list yet; run ypt fetch\n"); return 1; }
        write_bytes(file, (size_t)n);
        if (!n || file[n - 1] != '\n') print("\n");
    } else if (argc == 3 && streq(argv[1], "ins")) {
        static char resolved[256];
        static char repo_archive[256];
        static char query[128];
        const char *path = argv[2];
        int has_slash = 0;
        for (const char *p = argv[2]; *p; ++p) if (*p == '/') has_slash = 1;
        if (!has_slash) {
            const char *pre = "/var/cache/ypt/packages/";
            unsigned at = 0;
            while (*pre && at + 1u < sizeof(resolved)) resolved[at++] = *pre++;
            for (const char *p = argv[2]; *p && at + 1u < sizeof(resolved); ++p)
                resolved[at++] = *p;
            resolved[at] = 0;
            path = resolved;
            if (!sys(SYS_EXISTS, (long)resolved, 0, 0)) {
                /* Not local: fetch pkgdb.list if needed, find the package,
                   download its archive from YumneiPKG, then install it. */
                long ln = load("/var/lib/ypt/pkgdb.list");
                if (ln < 0) {
                    print("ypt: fetching package list...\n");
                    ln = sys(SYS_DOWNLOAD,
                             (long)"https://raw.githubusercontent.com/ynusoftware/YumneiPKG/main/pkgdb.list",
                             (long)"/var/lib/ypt/pkgdb.list", 0);
                    if (ln < 0) {
                        print("ypt: could not fetch package list (");
                        print_number(-ln);
                        print(")\n");
                        return 1;
                    }
                    ln = load("/var/lib/ypt/pkgdb.list");
                }
                if (ln < 0) { print("ypt: cannot read package list\n"); return 1; }
                /* package name to match: the argument minus a .ypkg suffix */
                {
                    unsigned qn = 0;
                    for (const char *p = argv[2]; *p && qn + 1u < sizeof(query); ++p)
                        query[qn++] = *p;
                    query[qn] = 0;
                    if (qn > 5u && streq(query + qn - 5u, ".ypkg"))
                        query[qn - 5u] = 0;
                }
                int found = 0;
                size_t pos = 0;
                while (pos < (size_t)ln && !found) {
                    size_t line_start = pos;
                    while (pos < (size_t)ln && file[pos] != '\n') ++pos;
                    size_t line_len = pos - line_start;
                    if (pos < (size_t)ln) ++pos;
                    if (!line_len || file[line_start] == '#') continue;
                    char tok[4][256];
                    int ntok = 0;
                    size_t tp = line_start, tend = line_start + line_len;
                    while (tp < tend && ntok < 4) {
                        while (tp < tend && (file[tp] == ' ' || file[tp] == '\t')) ++tp;
                        if (tp >= tend) break;
                        size_t ta = 0;
                        while (tp < tend && file[tp] != ' ' && file[tp] != '\t' &&
                               ta + 1u < sizeof(tok[ntok]))
                            tok[ntok][ta++] = file[tp++];
                        tok[ntok][ta] = 0;
                        ++ntok;
                        while (tp < tend && file[tp] != ' ' && file[tp] != '\t') ++tp;
                    }
                    if (ntok < 4) continue;
                    const char *base = tok[3];
                    for (const char *q = tok[3]; *q; ++q) if (*q == '/') base = q + 1;
                    if (streq(tok[0], query) || streq(base, argv[2])) {
                        unsigned aa = 0;
                        for (const char *p = tok[3]; *p && aa + 1u < sizeof(repo_archive); ++p)
                            repo_archive[aa++] = *p;
                        repo_archive[aa] = 0;
                        found = 1;
                    }
                }
                if (!found) {
                    print("ypt: package '");
                    print(argv[2]);
                    print("' not found in pkgdb.list\n");
                    return 1;
                }
                print("ypt: downloading ");
                print(query);
                print("...\n");
                static char dlurl[512];
                {
                    const char *baseurl =
                        "https://raw.githubusercontent.com/ynusoftware/YumneiPKG/main/repository/stable/x86_64/";
                    unsigned at2 = 0;
                    for (const char *p = baseurl; *p && at2 + 1u < sizeof(dlurl); ++p)
                        dlurl[at2++] = *p;
                    for (const char *p = repo_archive; *p && at2 + 1u < sizeof(dlurl); ++p)
                        dlurl[at2++] = *p;
                    dlurl[at2] = 0;
                }
                /* destination: /var/cache/ypt/packages/<archive basename> */
                {
                    const char *base = repo_archive;
                    for (const char *q = repo_archive; *q; ++q) if (*q == '/') base = q + 1;
                    const char *pre2 = "/var/cache/ypt/packages/";
                    unsigned at2 = 0;
                    while (*pre2 && at2 + 1u < sizeof(resolved)) resolved[at2++] = *pre2++;
                    for (const char *p = base; *p && at2 + 1u < sizeof(resolved); ++p)
                        resolved[at2++] = *p;
                    resolved[at2] = 0;
                }
                long dn = sys(SYS_DOWNLOAD, (long)dlurl, (long)resolved, 0);
                if (dn < 0) {
                    print("ypt: download failed (");
                    print_number(-dn);
                    print(")\n");
                    return 1;
                }
                path = resolved;
            }
        }
        long r = sys(SYS_YPKG_INSTALL, (long)path, 0, 0);
        if (r == 0) return 0; /* kernel printed getting/installing/triggers */
        print("ypt: install failed: ");
        if (r == -1) print("package not found\n");
        else if (r == -2) print("invalid or unsupported package\n");
        else if (r == -3) print("package architecture is not x86_64/any\n");
        else if (r == -4) print("missing dependency (see above)\n");
        else if (r == -5) print("payload checksum mismatch\n");
        else if (r == -6) print("permission denied (try: raex ypt ins ...)\n");
        else if (r == -8) print("package too large\n");
        else print("write failure\n");
        return 1;
    } else if (argc == 2 && streq(argv[1], "db")) {
        long n = load("/var/lib/ypt/installed.json");
        if (n < 0) { print("ypt: cannot read package database\n"); return 1; }
        write_bytes(file, (size_t)n);
        if (!n || file[n - 1] != '\n') print("\n");
    } else { print("ypt: unsupported operation; run ypt help\n"); return 1; }
#elif defined(CMD_help)
    print("Commands (programs in /exf unless marked built-in):\n"
          "  ls [path]             list a directory\n"
          "  cd <path>             change directory (built-in)\n"
          "  pwd                   print current directory\n"
          "  dircrt <dir>...       make directories\n"
          "  wp [-n] [-f] <path>   remove a file or directory\n"
          "  cfl <src> <dst>       copy a file (like cp); cfl <src>... <dir>\n"
          "  rnv <src> <dst>       move/rename a file or directory (like mv)\n"
          "  glp [-i] <pat> <file> print lines matching <pat> (like grep)\n"
          "  dns [ip1] [ip2]       show or set nameservers (e.g. raex dns 1.1.1.1 1.0.0.1)\n"
          "  dvls                  list drives/partitions (lsblk-style; see /ydv)\n"
          "  cdchk                 dump IDE/AHCI optical signatures (debugging)\n"
          "  chkif <name>          check for /exf/<name>.yex (ckif alias)\n"
          "  fetin <url> [file]    download an HTTP file\n"
          "  raex mntu <cd0|usb0> <dir>  mount a CD or USB drive read-only\n"
          "  raex mntu -u          unmount it\n"
          "  raex upd <dir>        update system files from mounted media\n"
          "  swusr [user]          switch user (default root)\n"
          "  regpw [user]          register or change a password\n"
          "  raex <command>        run as root; raex alone shows options\n"
          "  raex shd [-rs]        shut down, or restart with -rs\n"
          "  cat <file>            print a text file\n"
          "  wrtf <file>           edit or create a text file\n"
          "  yex [run|verify|info] <file>  manage native YEX programs\n"
          "  ypt [status|db|help]  inspect package manager state\n"
          "  ./<program>           execute a local YEX program\n"
          "  whoami, uname         show session and system identity\n"
          "  status                show memory map, disk, and network status\n"
          "  echo                  print text\n"
          "  clear                 clear the screen\n"
          "  help                  show this help\n"
          "  exit                  leave a raex -s shell (built-in)\n");
#elif defined(CMD_yex)
    const char *operation = "run", *path = argc > 1 ? argv[1] : "";
    if (argc == 3 && (streq(argv[1], "run") || streq(argv[1], "verify") || streq(argv[1], "info"))) {
        operation = argv[1]; path = argv[2];
    } else if (argc != 2 || streq(path, "help")) {
        print("YEX - Yumnei Executable launcher\nUsage:\n"
              "  yex run <file>       execute a .yex program\n"
              "  yex verify <file>    validate a .yex executable\n"
              "  yex info <file>      show executable metadata\n");
        return 0;
    }
    static char name[200];
    size_t length = strlen(path);
    if (!length || length > 190) { print("yex: bad file name\n"); return 1; }
    memcpy(name, path, length + 1);
    if (length < 4 || !streq(name + length - 4, ".yex")) memcpy(name + length, ".yex", 5);
    long n = load(name);
    if (n < 0) { print("yex: file not found or too large: "); print(path); print("\n"); return 1; }
    struct yn_yex_image image;
    if (yn_yex_validate(file, (size_t)n, &image) != 0) {
        print("yex: invalid or unsupported YEX v1 executable\n"); return 1;
    }
    if (streq(operation, "verify")) { print("YEX verified: "); print(name); print("\n"); }
    else if (streq(operation, "info")) {
        const struct yn_yex_header *h = image.header;
        print("File: "); print(name); print("\nFormat: YEX v"); print_number(h->version);
        print("\nArchitecture: x86-64\nFile size: "); print_number((long)h->file_size);
        print(" bytes\nCode size: "); print_number((long)h->code_size);
        print(" bytes\nData size: "); print_number((long)h->data_size);
        print(" bytes\nEntry offset: "); print_number((long)h->entry_offset);
        print("\nBSS size: "); print_number(h->bss_size);
        print(" bytes\nStack size: "); print_number(h->stack_size); print(" bytes\n");
    } else {
        print("Starting "); print(name); print("\n");
        sys(SYS_EXEC, (long)name, 0, 0);
    }
#endif
    return 0;
}

__attribute__((section(".text.start"), noreturn)) void _start(void)
{
    long argc = sys(SYS_ARGS, (long)arg_text, sizeof(arg_text), 0);
    if (argc < 0 || argc > 80) argc = 0;
    char *p = arg_text;
    for (long i = 0; i < argc; i++) { argv[i] = p; p += strlen(p) + 1; }
    sys(SYS_EXIT, command((int)argc), 0, 0);
    for (;;) {}
}
