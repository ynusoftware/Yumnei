/* System calls used by the programs in /exf. Included once by kernel64.c. */
#include "net64.h"
#include "ypkg64.h"
static char exec_args[512];
static size_t exec_args_size;
static int exec_argc;
static char exec_next[200];

static int user_string(uint64_t address, char *out, size_t capacity)
{
    for (size_t i = 0; i < capacity; ++i) {
        if (!yn_user_range(address + i, 1)) return -1;
        out[i] = *(const char *)(uintptr_t)(address + i);
        if (!out[i]) return 0;
    }
    return -1;
}

struct list_buffer { char *out; size_t used, capacity; };
static int list_collect(void *context, const char *name, uint32_t size)
{
    struct list_buffer *list = context;
    size_t n = strlen(name);
    (void)size;
    if (!strcmp(name, ".") || !strcmp(name, "..")) return 0;
    if (list->used + n + 3u > list->capacity) return 1;
    memcpy(list->out + list->used, "  ", 2u);
    memcpy(list->out + list->used + 2u, name, n);
    list->out[list->used + n + 2u] = '\n';
    list->used += n + 3u;
    return 0;
}

int64_t yn_syscall(uint64_t number, uint64_t a, uint64_t b, uint64_t c)
{
    char path[256];
    char second_path[256];
    switch (number) {
    case 2: /* arguments: NUL-separated strings, returns argc */
        if (exec_args_size > b || !yn_user_range(a, exec_args_size)) return -1;
        memcpy((void *)(uintptr_t)a, exec_args, exec_args_size);
        return exec_argc;
    case 3: { /* read whole file */
        size_t size = 0;
        if (user_string(a, path, sizeof(path)) || !may_access(path, 0) || !yn_user_range(b, c) ||
            yn_rootfs_read(path, (void *)(uintptr_t)b, (size_t)c, &size)) return -1;
        return (int64_t)size;
    }
    case 4: /* replace or create a file */
        if (user_string(a, path, sizeof(path)) || !may_access(path, 1) || !yn_user_range(b, c)) return -1;
        return yn_rootfs_write(path, (const void *)(uintptr_t)b, (size_t)c);
    case 5: { /* list a directory as text */
        if (user_string(a, path, sizeof(path)) || !may_access(path, 0) || !yn_user_range(b, c)) return -1;
        {
            char full[YN_EXT2_PATH_MAX];
            if (yn_rootfs_normalize(path, full, sizeof(full)) || (!is_root() && inside(full, "/sys"))) return -1;
        }
        struct list_buffer list = {(char *)(uintptr_t)b, 0, (size_t)c};
        if (yn_rootfs_list(path, list_collect, &list) != 0) return -1;
        return (int64_t)list.used;
    }
    case 6: { /* wait for a key */
        int key;
        while ((key = keyboard_poll_key()) < 0) __asm__ volatile("pause");
        return key;
    }
    case 7: { /* 0 user, 1 cwd, 2 home, 3 uptime ms, 4 DNS diagnostics */
        static char info_text[192];
        const char *text;
        if (a == 3) { /* uptime in milliseconds as decimal (for sysfetch) */
            char rev[20];
            unsigned rn = 0;
            uint64_t v = net_ms();
            if (!v) rev[rn++] = '0';
            while (v) { rev[rn++] = (char)('0' + v % 10u); v /= 10u; }
            unsigned at = 0;
            while (rn) info_text[at++] = rev[--rn];
            info_text[at] = 0;
            text = info_text;
        } else if (a == 4) {
            /* "srv=a.b.c.d q=N arpfail=N reply=N parsed=N" */
            unsigned at = 0;
            const char *pre = "srv=";
            while (*pre && at + 1u < sizeof(info_text)) info_text[at++] = *pre++;
            uint32_t s = net_dns_last_server;
            for (int oct = 3; oct >= 0; --oct) {
                unsigned v = (s >> (8 * oct)) & 255u;
                char num[4]; unsigned nn = 0;
                if (!v) num[nn++] = '0';
                while (v) { num[nn++] = (char)('0' + v % 10u); v /= 10u; }
                while (nn && at + 1u < sizeof(info_text)) info_text[at++] = num[--nn];
                if (oct && at + 1u < sizeof(info_text)) info_text[at++] = '.';
            }
            const char *fields[4] = {" q=", " arpfail=", " reply=", " parsed="};
            uint32_t vals[4] = {net_dns_queries, net_dns_arpfail,
                                net_dns_replies, net_dns_parsed};
            for (unsigned f = 0; f < 4u; ++f) {
                for (const char *p = fields[f]; *p && at + 1u < sizeof(info_text);)
                    info_text[at++] = *p++;
                char num[12]; unsigned nn = 0;
                uint32_t v = vals[f];
                if (!v) num[nn++] = '0';
                while (v) { num[nn++] = (char)('0' + v % 10u); v /= 10u; }
                while (nn && at + 1u < sizeof(info_text)) info_text[at++] = num[--nn];
            }
            info_text[at] = 0;
            text = info_text;
        } else {
            text = a == 0 ? logged_in_user : a == 1 ? yn_rootfs_cwd() : yn_rootfs_home();
        }
        size_t n = strlen(text) + 1u;
        if (n > c || !yn_user_range(b, n)) return -1;
        memcpy((void *)(uintptr_t)b, text, n);
        return (int64_t)n;
    }
    case 8: console_clear(); return 0;
    case 9: return !user_string(a, path, sizeof(path)) && yn_rootfs_exists(path);
    case 10: /* draw an 80x25 screen and place the cursor */
        if (!yn_user_range(a, 4000u) || b >= 2000u) return -1;
        memcpy((void *)0xb8000, (const void *)(uintptr_t)a, 4000u);
        __asm__ volatile("outb %0,%1" :: "a"((uint8_t)0x0f), "Nd"((uint16_t)0x3d4));
        __asm__ volatile("outb %0,%1" :: "a"((uint8_t)b), "Nd"((uint16_t)0x3d5));
        __asm__ volatile("outb %0,%1" :: "a"((uint8_t)0x0e), "Nd"((uint16_t)0x3d4));
        __asm__ volatile("outb %0,%1" :: "a"((uint8_t)(b >> 8)), "Nd"((uint16_t)0x3d5));
        return 0;
    case 11: /* run another program after this one exits */
        return user_string(a, exec_next, sizeof(exec_next));
    case 12: return console_color();
    case 13: device_status(); return 0;
    case 14: return user_string(a, path, sizeof(path)) || !may_access(path, 2) ? -1 : yn_rootfs_mkdir(path);
    case 15:
        if (b > 1u || user_string(a, path, sizeof(path)) || !may_access(path, 2)) return -1;
        return yn_rootfs_remove(path, (int)b);
    case 16: /* mount removable media (cd0/usb0); empty device unmounts */
        if (!is_root() || user_string(a, path, sizeof(path)) ||
            user_string(b, second_path, sizeof(second_path))) return -1;
        if (!path[0]) return yn_rootfs_unmount_media();
        return yn_rootfs_mount_media(path, second_path);
    case 17:
        if (!is_root() || user_string(a, path, sizeof(path))) return -1;
        return yn_rootfs_update_from_media(path);
    case 18: {
        char url[512];
        if (user_string(a, url, sizeof(url)) || user_string(b, path, sizeof(path)))
            return -3;
        if (!may_access(path, 1)) return -7;
        return net_download(url, path);
    }
    case 19: /* install a .ypkg package (root only, kernel-verified) */
        if (user_string(a, path, sizeof(path))) return -1;
        if (!is_root()) return -6;
        return ypkg_install(path);
    case 20: /* block-device inventory text for dvls */
        if (!yn_user_range(b, c)) return -1;
        return yn_block_inventory((char *)(uintptr_t)b, (size_t)c);
    case 21: /* CD/IDE/AHCI probe diagnostics for cdchk */
        if (!yn_user_range(b, c)) return -1;
        return yn_cdchk((char *)(uintptr_t)b, (size_t)c);
    default: return -1;
    }
}

static void print_status(int status)
{
    console_write("yex: process exited with status ");
    if (status < 0) console_write_char('-');
    console_u32(status < 0 ? 0u - (uint32_t)status : (uint32_t)status);
    console_write("\n");
}

/* Run a program with arguments. report: print its exit status. */
static int run_program(const char *path, int argc, char **argv, int report)
{
    size_t used = 0;
    for (int i = 0; i < argc; ++i) {
        size_t n = strlen(argv[i]) + 1u;
        if (used + n > sizeof(exec_args)) return -1;
        memcpy(exec_args + used, argv[i], n);
        used += n;
    }
    exec_args_size = used;
    exec_argc = argc;
    exec_next[0] = 0;
    size_t size = 0;
    if (yn_rootfs_read(path, yex_file, sizeof(yex_file), &size) != 0) return -1;
    int status = yn_yex_execute(yex_file, size);
    if (report) print_status(status);
    if (exec_next[0]) { /* yex run: start the requested program */
        static char next[200];
        memcpy(next, exec_next, sizeof(next));
        char *arguments[] = {next};
        if (run_program(next, 1, arguments, 1) != 0) console_write("yex: cannot run program\n");
    }
    return 0;
}

/* Real files describing this machine, rewritten at every boot. */
static void sys_file(const char *path, const char *text)
{
    if (yn_rootfs_write(path, text, strlen(text)) != 0) {
        console_write("Yumnei: cannot write ");
        console_write(path);
        console_write("\n");
    }
}
static char *append(char *to, const char *text) { while (*text) *to++ = *text++; *to = 0; return to; }
static char *append_number(char *to, uint64_t v)
{
    char digits[21];
    int n = 0;
    do { digits[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) *to++ = digits[--n];
    *to = 0;
    return to;
}
static void write_sys_files(void)
{
    static char text[256];
    sys_file("/sys/version", "Yumnei 2.2.9 x86_64\n");

    uint32_t words[13] = {0}, max, b, c, d;
    __asm__ volatile("cpuid" : "=a"(max), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u));
    if (max >= 0x80000004u)
        for (uint32_t i = 0; i < 3u; ++i)
            __asm__ volatile("cpuid" : "=a"(words[i * 4]), "=b"(words[i * 4 + 1]),
                             "=c"(words[i * 4 + 2]), "=d"(words[i * 4 + 3]) : "a"(0x80000002u + i));
    char *p = append(text, "model: ");
    p = append(p, words[0] ? (const char *)words : "unknown");
    append(p, "\n");
    sys_file("/sys/cpu", text);

    p = append(text, "regions: ");
    p = append_number(p, boot_mmap_regions);
    p = append(p, "\nusable regions: ");
    p = append_number(p, boot_mmap_usable_regions);
    append(p, "\n");
    sys_file("/sys/memory", text);

    p = append(text, "primary-master sectors: ");
    p = append_number(p, yn_ata64_sector_count());
    p = append(p, "\nsize MiB: ");
    p = append_number(p, yn_ata64_sector_count() / 2048u);
    append(p, "\n");
    sys_file("/sys/disk", text);

    if (net_init()) {
        sys_file("/sys/network", "unavailable: no supported Ethernet card\n");
    } else if (dhcp()) {
        /* Diagnostics: link state, MAC, and DHCP offer/ack/nak counts. */
        static const char hexd[] = "0123456789abcdef";
        p = append(text, "e1000: no address (check cable or DHCP) link=");
        p = append(p, net_link_up ? "up" : "down");
        p = append(p, " mac=");
        for (unsigned i = 0; i < 6u; i++) {
            char octet[3];
            octet[0] = hexd[net_mac[i] >> 4];
            octet[1] = hexd[net_mac[i] & 15u];
            octet[2] = 0;
            p = append(p, octet);
            if (i < 5u) p = append(p, ":");
        }
        p = append(p, " offers=");
        p = append_number(p, (uint64_t)net_dhcp_offers);
        p = append(p, " acks=");
        p = append_number(p, (uint64_t)net_dhcp_acks);
        p = append(p, " naks=");
        p = append_number(p, (uint64_t)net_dhcp_naks);
        p = append(p, " frames=");
        p = append_number(p, (uint64_t)net_frames_seen);
        p = append(p, " udp68=");
        p = append_number(p, (uint64_t)net_udp68_seen);
        p = append(p, " status=");
        {
            uint32_t status = net_regs ? net_regs[0x0008/4] : 0;
            for (int shift = 28; shift >= 0; shift -= 4) {
                char nib[2];
                nib[0] = hexd[(status >> shift) & 15u];
                nib[1] = 0;
                p = append(p, nib);
            }
        }
        append(p, "\n");
        sys_file("/sys/network", text);
    } else {
        p = append(text, "e1000: connected (DHCP, DNS ");
        p = append_number(p, (net_dns >> 24) & 255u);
        p = append(p, ".");
        p = append_number(p, (net_dns >> 16) & 255u);
        p = append(p, ".");
        p = append_number(p, (net_dns >> 8) & 255u);
        p = append(p, ".");
        p = append_number(p, net_dns & 255u);
        append(p, ")\n");
        sys_file("/sys/network", text);
    }
}
