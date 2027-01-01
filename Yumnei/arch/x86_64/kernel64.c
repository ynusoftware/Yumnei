#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdbool.h>
#include "../../kernel/drivers/console.h"
#include "../../kernel/drivers/keyboard.h"
#include "rootfs64.h"
#include "../../kernel/fs/ext2.h"
#include "ata64.h"
#ifdef YUMNEI_INSTALLER
#include "installer_ui.h"
#endif
#include "user_exec64.h"
#include "../../kernel/user/yex.h"
#include "net64.h"
#include "media64.h"
#include "physmap64.h"

#define MB2_BOOT_MAGIC 0x36d76289u
#define MB2_TAG_END 0u
#define MB2_TAG_MODULE 3u
#define MB2_TAG_MMAP 6u
#define MB2_MAX_INFO_SIZE (1024u * 1024u)
#define BOOTSTRAP_IDENTITY_LIMIT (1ull << 30)
#define YEX_FILE_MAX (1024u * 1024u + 80u)
#define SHELL_LINE_MAX 160u
#define SHELL_ARGS (SHELL_LINE_MAX / 2u)

struct mb2_info_header { uint32_t total_size; uint32_t reserved; };
struct mb2_tag { uint32_t type; uint32_t size; };
struct mb2_mmap_tag { uint32_t type,size,entry_size,entry_version; };
struct mb2_mmap_entry { uint64_t base,length; uint32_t type,reserved; } __attribute__((packed));

struct mb2_module_tag { uint32_t type,size,start,end; } __attribute__((packed));

/* The installer ISO carries exactly one raw, prebuilt target-disk image as a
   Multiboot2 module. Only low identity-mapped memory is accepted. */
static int find_installer_module(uint32_t address,const uint8_t **module,uint32_t *length){
    if(!address||(address&7u)||(uint64_t)address+8u>BOOTSTRAP_IDENTITY_LIMIT)return -1;
    const struct mb2_info_header *info=(const struct mb2_info_header *)(uintptr_t)address;
    uint32_t total=info->total_size;
    if(total<16u||total>MB2_MAX_INFO_SIZE||(uint64_t)address+total>BOOTSTRAP_IDENTITY_LIMIT)return -1;
    const uint8_t *bytes=(const uint8_t *)(uintptr_t)address;
    uint32_t offset=8u;int found=0;
    while(offset<=total-8u){
        const struct mb2_tag *tag=(const struct mb2_tag *)(bytes+offset);
        if(tag->size<8u||tag->size>total-offset)return -1;
        if(tag->type==MB2_TAG_END)break;
        if(tag->type==MB2_TAG_MODULE){
            if(found||tag->size<17u)return -1;
            const struct mb2_module_tag *m=(const struct mb2_module_tag *)tag;
            if(m->end<=m->start||m->start>=BOOTSTRAP_IDENTITY_LIMIT||
               m->end>BOOTSTRAP_IDENTITY_LIMIT)return -1;
            *module=(const uint8_t *)(uintptr_t)m->start;
            *length=m->end-m->start;
            found=1;
        }
        uint32_t aligned=(tag->size+7u)&~7u;
        if(aligned<tag->size||aligned>total-offset)return -1;
        offset+=aligned;
    }
    return found?0:-1;
}


void yn_console_write(const char *data,size_t length){if(!data)return;for(size_t i=0;i<length;i++)console_write_char(data[i]);}
static char keyboard_read_char(void) { return keyboard_getchar(); }
static int string_equal_ci(const char *a,const char *b)
{
    while (*a && *b) {
        char x=*a++, y=*b++;
        if (x>='A'&&x<='Z') x=(char)(x+('a'-'A'));
        if (y>='A'&&y<='Z') y=(char)(y+('a'-'A'));
        if (x!=y) return 1;
    }
    return *a==*b ? 0 : 1;
}
static uint32_t read_le32(const uint8_t *p){
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static uint64_t read_le64(const uint8_t *p){
    return (uint64_t)read_le32(p)|((uint64_t)read_le32(p+4u)<<32);
}
static void console_u32(uint32_t value){
    char digits[10];uint32_t count=0;
    if(!value){console_write_char('0');return;}
    while(value&&count<sizeof(digits)){digits[count++]=(char)('0'+value%10u);value/=10u;}
    while(count)console_write_char(digits[--count]);
}
static void console_u64(uint64_t value)
{
    char digits[20];
    uint32_t count = 0;
    if (!value) {
        console_write_char('0');
        return;
    }
    while (value && count < sizeof(digits)) {
        digits[count++] = (char)('0' + value % 10u);
        value /= 10u;
    }
    while (count) console_write_char(digits[--count]);
}
static const char *memory_type_name(uint32_t type){
    switch(type){case 1:return "available";case 2:return "reserved";case 3:return "ACPI-reclaimable";case 4:return "ACPI-NVS";case 5:return "bad";default:return "unknown";}
}
static uint32_t boot_mmap_regions;
static uint32_t boot_mmap_usable_regions;
static int boot_mmap_valid;

static int parse_multiboot2_memory_map(uint32_t address){
    console_write("MMAP: A entry\n");
    if(!address||(address&7u)||(uint64_t)address+sizeof(struct mb2_info_header)>BOOTSTRAP_IDENTITY_LIMIT){
        console_write("Yumnei: invalid Multiboot2 information address.\n");return -1;
    }
    console_write("MMAP: B info pointer accepted\n");
    const struct mb2_info_header *info=(const struct mb2_info_header *)(uintptr_t)address;
    uint32_t total=info->total_size;
    console_write("MMAP: C header read\n");
    if(total<16u||total>MB2_MAX_INFO_SIZE||(uint64_t)address+total>BOOTSTRAP_IDENTITY_LIMIT){
        console_write("Yumnei: invalid Multiboot2 information size.\n");return -1;
    }
    const uint8_t *bytes=(const uint8_t *)(uintptr_t)address;
    uint32_t offset=8,usable=0,regions=0;int found_map=0,found_end=0;
    while(offset<=total-8u){
        console_write("MMAP: D tag pointer\n");
        const struct mb2_tag *tag=(const struct mb2_tag *)(bytes+offset);
        uint32_t tag_type=tag->type;
        uint32_t tag_size=tag->size;
        console_write("MMAP: E tag header read\n");
        if(tag_size<8u||tag_size>total-offset){console_write("MMAP: invalid tag bounds\n");return -1;}
        if(tag_type==MB2_TAG_END){if(tag_size!=8u)return -1;found_end=1;break;}
        if(tag_type==MB2_TAG_MMAP){
            console_write("MMAP: F mmap tag found\n");
            const uint8_t *map_bytes=bytes+offset;
            uint32_t map_size=read_le32(map_bytes+4u);
            uint32_t entry_size=read_le32(map_bytes+8u);
            console_write("MMAP: G mmap header read\n");
            if(map_size<16u||entry_size<sizeof(struct mb2_mmap_entry)||(map_size-16u)%entry_size)return -1;
            found_map=1;uint32_t count=(map_size-16u)/entry_size;
            const uint8_t *entries=map_bytes+16u;
            for(uint32_t i=0;i<count;i++){
                console_write("MMAP: H entry pointer\n");
                const uint8_t *raw=entries+(size_t)i*entry_size;
                uint64_t base=read_le64(raw);
                uint64_t length=read_le64(raw+8u);
                uint32_t type=read_le32(raw+16u);
                console_write("MMAP: I entry fields read\n");
                console_write("  mmap region ");console_u32(regions);
                console_write(": type=");console_write(memory_type_name(type));
                console_write(", base-low=");console_u32((uint32_t)base);
                console_write(", length-low=");console_u32((uint32_t)length);
                console_write("\n");
                regions++;if(type==1u)usable++;
            }
        }
        uint32_t aligned=(tag_size+7u)&~7u;
        if(aligned<tag_size||aligned>total-offset)return -1;
        offset+=aligned;
    }
    if(!found_end||!found_map)return -1;
    boot_mmap_regions=regions;
    boot_mmap_usable_regions=usable;
    boot_mmap_valid=1;
    console_write("Yumnei: validated memory map; regions=");console_u32(regions);
    console_write(", usable=");console_u32(usable);console_write(".\n");
    return 0;
}

static uint8_t yex_file[YEX_FILE_MAX] __attribute__((aligned(16)));
static char logged_in_user[32];

static int read_console_line(const char *prompt,char *buffer,size_t capacity)
{
    if(!buffer||capacity<2u)return -1;
    console_write(prompt);
    size_t pos=0;
    for(;;){
        char ch=keyboard_read_char();
        if(ch==13||ch==10){console_write_char(10);buffer[pos]=0;return (int)pos;}
        if(ch==8||(uint8_t)ch==0x7fu){
            if(pos){--pos;console_write("\b \b");}
            continue;
        }
        if((uint8_t)ch>=32u&&(uint8_t)ch<127u&&pos<capacity-1u){
            buffer[pos++]=ch;console_write_char(ch);
        }
    }
}

#define SHELL_HISTORY_COUNT 16u
static char shell_history[SHELL_HISTORY_COUNT][SHELL_LINE_MAX];
static size_t shell_history_count;
static size_t shell_history_next;

static int read_shell_command(const char *prompt, char *buffer, size_t capacity)
{
    if (!buffer || capacity < 2u) return -1;
    console_write(prompt);
    size_t length = 0;
    size_t cursor = 0;
    buffer[0] = 0;
    size_t history_pos = shell_history_count;
    char draft[SHELL_LINE_MAX] = {0};

    for (;;) {
        int key = keyboard_poll_key();
        if (key < 0) { __asm__ volatile("pause"); continue; }

        if (key == '\n' || key == '\r') {
            console_write_char('\n');
            buffer[length] = 0;
            if (length != 0u) {
                size_t newest = (shell_history_next + SHELL_HISTORY_COUNT - 1u) % SHELL_HISTORY_COUNT;
                if (shell_history_count == 0u || strcmp(shell_history[newest], buffer) != 0) {
                    size_t copy = length < SHELL_LINE_MAX - 1u ? length : SHELL_LINE_MAX - 1u;
                    memcpy(shell_history[shell_history_next], buffer, copy);
                    shell_history[shell_history_next][copy] = 0;
                    shell_history_next = (shell_history_next + 1u) % SHELL_HISTORY_COUNT;
                    if (shell_history_count < SHELL_HISTORY_COUNT) ++shell_history_count;
                }
            }
            return (int)length;
        }

        if (key == KEY_UP || key == KEY_DOWN) {
            if (key == KEY_UP) {
                if (history_pos == 0u || shell_history_count == 0u) continue;
                if (history_pos == shell_history_count) {
                    memcpy(draft, buffer, length + 1u);
                }
                --history_pos;
            } else {
                if (history_pos >= shell_history_count) continue;
                ++history_pos;
            }

            /* History recall replaces the whole line: move to the end
               first so the erase loop below lands at the line start. */
            while (cursor < length) console_write_char(buffer[cursor++]);
            size_t old_length = length;
            for (size_t i = 0; i < old_length; ++i) console_write("\b \b");
            if (history_pos == shell_history_count) {
                memcpy(buffer, draft, strlen(draft) + 1u);
            } else {
                size_t oldest = (shell_history_next + SHELL_HISTORY_COUNT - shell_history_count) % SHELL_HISTORY_COUNT;
                size_t slot = (oldest + history_pos) % SHELL_HISTORY_COUNT;
                memcpy(buffer, shell_history[slot], strlen(shell_history[slot]) + 1u);
            }
            length = strlen(buffer);
            cursor = length;
            console_write(buffer);
            continue;
        }

        if (key == KEY_LEFT) {
            if (cursor > 0u) { console_cursor_move(-1); --cursor; }
            continue;
        }
        if (key == KEY_RIGHT) {
            if (cursor < length) { console_cursor_move(1); ++cursor; }
            continue;
        }
        if (key == KEY_HOME) {
            console_cursor_move(-(int)cursor);
            cursor = 0;
            continue;
        }
        if (key == KEY_END) {
            while (cursor < length) console_write_char(buffer[cursor++]);
            continue;
        }

        if (key == 8 || key == 127) {
            if (cursor > 0u) {
                for (size_t i = cursor - 1u; i + 1u < length; ++i)
                    buffer[i] = buffer[i + 1u];
                --length;
                buffer[length] = 0;
                --cursor;
                console_cursor_move(-1);
                for (size_t i = cursor; i < length; ++i) console_write_char(buffer[i]);
                console_write_char(' ');
                console_cursor_move(-((int)(length - cursor) + 1));
            }
            continue;
        }

        if (key == KEY_DELETE) {
            if (cursor < length) {
                for (size_t i = cursor; i + 1u < length; ++i)
                    buffer[i] = buffer[i + 1u];
                --length;
                buffer[length] = 0;
                for (size_t i = cursor; i < length; ++i) console_write_char(buffer[i]);
                console_write_char(' ');
                console_cursor_move(-((int)(length - cursor) + 1));
            }
            continue;
        }

        if (key >= 32 && key < 127 && length < capacity - 1u) {
            for (size_t i = length; i > cursor; --i)
                buffer[i] = buffer[i - 1u];
            buffer[cursor] = (char)key;
            ++length;
            buffer[length] = 0;
            ++cursor;
            console_write_char((char)key);
            for (size_t i = cursor; i < length; ++i) console_write_char(buffer[i]);
            console_cursor_move(-(int)(length - cursor));
        }
    }
}

#include "accounts64.h"
#include "tls64.h"

static void shell_login(void)
{
    char username[sizeof(logged_in_user)];
    for(;;){
        int length=read_console_line("user: ",username,sizeof(username));
        if(length<=0){console_write("login: enter a username.\n");continue;}
        if(!account_exists(username)){console_write("login: unknown account.\n");continue;}
        if(!authenticate(username,0)){console_write("login: authentication failure.\n");continue;}
        break;
    }
    enter_account(username);
    console_write("Welcome, ");console_write(logged_in_user);console_write(".\n");
}
static int tokenize(char *line,char **argv){
    int argc=0;char *p=line;
    while(*p&&argc<(int)SHELL_ARGS){while(*p==' '||*p=='\t')*p++=0;if(!*p)break;argv[argc++]=p;while(*p&&*p!=' '&&*p!='\t')p++;if(*p)*p++=0;}
    return argc;
}
/* The colour theme comes from -|/.thmconf, a line such as theme=amber. */
static void apply_theme(void)
{
    static const struct { const char *name; uint8_t color; } themes[] = {
        {"green", 0x0A}, {"amber", 0x0E}, {"blue", 0x0B}, {"pink", 0x0D}, {"white", 0x0F}};
    static char config[512];
    uint8_t color = themes[0].color;
    size_t size = 0;
    if (yn_rootfs_read("-|/.thmconf", config, sizeof(config) - 1u, &size) != 0) size = 0;
    config[size] = 0;
    for (const char *line = config; *line;) {
        if (strlen(line) > 6u && line[0] == 't' && line[1] == 'h' && line[2] == 'e' &&
            line[3] == 'm' && line[4] == 'e' && line[5] == '=') {
            for (size_t i = 0; i < sizeof(themes) / sizeof(themes[0]); ++i) {
                const char *a = themes[i].name, *b = line + 6;
                while (*a && *a == *b) { ++a; ++b; }
                if (!*a && (!*b || *b == '\n' || *b == '\r' || *b == ' ')) color = themes[i].color;
            }
        }
        while (*line && *line != '\n') ++line;
        if (*line) ++line;
    }
    console_set_color(color);
}



static void device_status(void)
{
    console_write("Yumnei device status\n");
    console_write("Memory map: ");
    if (boot_mmap_valid) {
        console_write("validated; regions=");
        console_u32(boot_mmap_regions);
        console_write(", usable=");
        console_u32(boot_mmap_usable_regions);
        console_write("\n");
    } else {
        console_write("unavailable\n");
    }

    uint64_t sectors = yn_ata64_sector_count();
    console_write("Primary-master disk: ");
    if (sectors) {
        console_write("detected; sectors=");
        console_u64(sectors);
        console_write("; LBA48=");
        console_write(yn_ata64_has_lba48() ? "yes\n" : "no\n");
    } else {
        console_write("not detected\n");
    }

    console_write(!net_regs ? "Network: no supported Ethernet card\n"
                            : net_ip ? "Network: Ethernet connected\n"
                                     : "Network: Ethernet card found, no address\n");
}

#include "syscalls64.h"

static int cmd_eq(const char *a, const char *b)
{
    return string_equal_ci(a, b) == 0;
}

/* Run one command line with the current identity. Built-ins that must
   change shell state (swusr/regpw/shd/raex/cd/exit) are handled by the
   caller or here; everything else is a program in /exf (or ./local). */
static void run_command(int argc, char **argv)
{
    if (cmd_eq(argv[0], "swusr")) { command_swusr(argc, argv); return; }
    if (cmd_eq(argv[0], "regpw")) { command_regpw(argc, argv); return; }
    if (cmd_eq(argv[0], "shd")) { command_shd(argc, argv); return; }
    char path[SHELL_LINE_MAX + 16u];
    size_t n = strlen(argv[0]);
    if (!strncmp(argv[0], "./", 2)) { /* local program */
        memcpy(path, argv[0] + 2, n - 1u);
        if (n < 6u || strcmp(argv[0] + n - 4u, ".yex")) memcpy(path + n - 2u, ".yex", 5u);
        if (!may_access(path, 0) || run_program(path, argc, argv, 1) != 0)
            console_write("yex: cannot run program\n");
        return;
    }
    memcpy(path, "/exf/", 5u);
    for (size_t i = 0; i < n; ++i)
        path[5u + i] = argv[0][i] >= 'A' && argv[0][i] <= 'Z' ? (char)(argv[0][i] + 32) : argv[0][i];
    memcpy(path + 5u + n, ".yex", 5u);
    if (run_program(path, argc, argv, 0) != 0) {
        console_write("Unknown command: ");
        console_write(argv[0]);
        console_write("\n");
    }
}

/* raex -s / -i push the previous identity here; exit returns to it. */
#define SHELL_DEPTH 8
static char shell_stack[SHELL_DEPTH][32];
static int shell_depth;

/* raex is this system's sudo: authenticate the invoking user (listed in
   /etc/raexers, cached 5 minutes), then run the command with the target
   user's identity; the kernel enforces that identity in syscalls, so a
   program run this way really runs with those privileges. */
static void command_raex(int argc, char **argv)
{
    const char *target = "root";
    int at = 1, shell = 0, login = 0, validate = 0, list = 0, forget = 0, non_interactive = 0;
    for (; at < argc && argv[at][0] == '-'; at++) {
        if (!strcmp(argv[at], "--")) { at++; break; }
        if (!strcmp(argv[at], "-u") && at + 1 < argc) target = argv[++at];
        else if (!strcmp(argv[at], "-s")) shell = 1;
        else if (!strcmp(argv[at], "-i")) shell = login = 1;
        else if (!strcmp(argv[at], "-v")) validate = 1;
        else if (!strcmp(argv[at], "-l")) list = 1;
        else if (!strcmp(argv[at], "-n")) non_interactive = 1;
        else if (!strcmp(argv[at], "-k") || !strcmp(argv[at], "-K")) forget = 1;
        else { console_write("Usage: raex [-n] [-k] [-u user] <command> [args]\n       raex [-u user] -s | -i    start a shell (exit returns)\n       raex -v | -l | -k         refresh, list or forget access\n"); return; }
    }
    if (forget) {
        raex_cached_until = 0;
        raex_cached_user[0] = 0;
        if (at >= argc && !shell && !validate && !list) return;
    }
    if (at >= argc && !shell && !validate && !list) {
        console_write("Usage: raex [-n] [-k] [-u user] <command> [args]\n"
                      "       raex [-u user] -s | -i    start a shell (exit returns)\n"
                      "       raex -v | -l | -k         refresh, list or forget access\n");
        return;
    }
    if (!account_exists(target)) { console_write("raex: unknown user\n"); return; }
    if (!raex_authorize(non_interactive)) return;
    if (list) { console_write(logged_in_user); console_write(" may run ALL commands as any user.\n"); }
    if (validate || (list && at >= argc && !shell)) return;
    if (shell) {
        if (shell_depth >= SHELL_DEPTH) { console_write("raex: too many nested shells\n"); return; }
        memcpy(shell_stack[shell_depth++], logged_in_user, 32);
        if (login) enter_account(target); else become(target);
        return;
    }
    if (cmd_eq(argv[at], "cd") || cmd_eq(argv[at], "exit") || cmd_eq(argv[at], "raex")) {
        console_write("raex: ");
        console_write(argv[at]);
        console_write(" is a shell built-in (use raex -s)\n");
        return;
    }
    static char previous[32];
    memcpy(previous, logged_in_user, 32);
    become(target);
    run_command(argc - at, argv + at);
    become(previous);
}

static void shell_loop(void)
{
    char line[SHELL_LINE_MAX];
    char *argv[SHELL_ARGS];

    console_write("\n");
    {
        size_t motd_size = 0;
        if (yn_rootfs_read("/etc/motd", yex_file, sizeof(yex_file), &motd_size) == 0 && motd_size) {
            yn_console_write((const char *)yex_file, motd_size);
            if (yex_file[motd_size - 1u] != '\n') console_write("\n");
        }
    }
    shell_login();
    console_write("Native x86-64 shell. Type help.\n");

    for (;;) {
        char prompt[48] = "local#";
        size_t user_len = strlen(logged_in_user);
        if (user_len > 31u) user_len = 31u;
        memcpy(prompt + 6, logged_in_user, user_len);
        memcpy(prompt + 6 + user_len, "|", 2u);
        apply_theme();
        (void)read_shell_command(prompt, line, sizeof(line));
        int argc = tokenize(line, argv);
        if (!argc) continue;
        /* Only what must change the shell itself is built in. */
        if (cmd_eq(argv[0], "cd")) {
            const char *to = argc == 2 ? argv[1] : yn_rootfs_home();
            if (argc > 2 || !may_access(to, 0) || yn_rootfs_chdir(to) != 0)
                console_write("cd: directory not found or permission denied\n");
            continue;
        }
        if (cmd_eq(argv[0], "exit")) {
            if (shell_depth) become(shell_stack[--shell_depth]);
            else console_write("The system shell cannot be exited.\n");
            continue;
        }
        if (cmd_eq(argv[0], "raex")) command_raex(argc, argv);
        else run_command(argc, argv);
    }
}
void kernel64_main(uint32_t multiboot_magic,uint32_t multiboot_info){
    console_init();keyboard_init();console_write("\nYumnei V2.2.9\nDistributed by YNU Systems\n");
    console_write("Yumnei: entered x86-64 long mode.\n");
    if(multiboot_magic!=MB2_BOOT_MAGIC){console_write("Yumnei: fatal: invalid Multiboot2 boot magic.\n");for(;;)__asm__ volatile("cli; hlt");}
    console_write("Yumnei: Multiboot2 handoff verified.\n");
    if(parse_multiboot2_memory_map(multiboot_info)!=0){console_write("Yumnei: unsafe boot memory map.\n");for(;;)__asm__ volatile("cli; hlt");}
#ifdef YUMNEI_INSTALLER
    const uint8_t *install_image=NULL;uint32_t install_image_size=0;
    if(find_installer_module(multiboot_info,&install_image,&install_image_size)!=0){
        console_write("Yumnei installer: installation image module missing or outside mapped memory.\\n");
    }
    yn_installer_ui(install_image,install_image_size);
    for(;;)__asm__ volatile("cli; hlt");
#endif
    console_write("Yumnei: probing primary-master disk and mounting ext2 root...\n");
    if(yn_rootfs_init()!=0){console_write("Yumnei: fatal: cannot mount ext2 root filesystem. Attach a Yumnei disk image.\n");for(;;)__asm__ volatile("cli; hlt");}
    console_write("Yumnei: mounted ext2 root; /exf and /home/root available.\n");
    if(yn_user_init()!=0){console_write("Yumnei: fatal: cannot initialize user-mode execution.\n");for(;;)__asm__ volatile("cli; hlt");}
    console_write("Yumnei: YEX v1 x86-64 user execution enabled.\n");
    net_calibrate();
    write_sys_files();
    shell_loop();
    for(;;)__asm__ volatile("cli; hlt");
}
