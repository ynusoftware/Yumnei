#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdbool.h>
#include "../../kernel/drivers/console.h"
#include "../../kernel/drivers/keyboard.h"
#include "rootfs64.h"
#include "ata64.h"
#ifdef YUMNEI_INSTALLER
#include "installer_ui.h"
#endif
#include "user_exec64.h"
#include "../../kernel/user/yex.h"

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
            console_write(buffer);
            continue;
        }

        if (key == 8 || key == 127) {
            if (length != 0u) {
                --length;
                buffer[length] = 0;
                console_write("\b \b");
            }
            continue;
        }

        if (key >= 32 && key < 127 && length < capacity - 1u) {
            buffer[length++] = (char)key;
            buffer[length] = 0;
            console_write_char((char)key);
        }
    }
}

static int account_exists(const char *username)
{
    size_t size=0;
    if(!username||!*username||
       yn_rootfs_read("/etc/passwd",yex_file,sizeof(yex_file)-1u,&size)!=0)
        return 0;
    yex_file[size]=0;
    const char *line=(const char *)yex_file;
    const char *end=line+size;
    while(line<end){
        const char *line_end=line;
        while(line_end<end&&*line_end!='\n')line_end++;
        const char *colon=line;
        while(colon<line_end&&*colon!=':')colon++;
        size_t name_len=(size_t)(colon-line);
        if(colon<line_end&&strlen(username)==name_len&&
           !memcmp(line,username,name_len))return 1;
        line=line_end<end?line_end+1u:end;
    }
    return 0;
}

static void shell_login(void)
{
    char username[sizeof(logged_in_user)];
    for(;;){
        int length=read_console_line("user: ",username,sizeof(username));
        if(length<=0){console_write("login: enter a username.\n");continue;}
        int valid=1;
        for(int i=0;i<length;i++){
            unsigned char ch=(unsigned char)username[i];
            if(!((ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||
                 (ch>='0'&&ch<='9')||ch=='_'||ch=='-')){valid=0;break;}
        }
        if(!valid||!account_exists(username)){
            console_write("login: unknown account.\n");
            continue;
        }
        memcpy(logged_in_user,username,(size_t)length+1u);
        break;
    }
    if(string_equal_ci(logged_in_user,"root")==0)
        (void)yn_rootfs_chdir("/home/root");
    console_write("Welcome, ");console_write(logged_in_user);console_write(".\n");
    console_write("Note: username-only login; password authentication is not enabled.\n");
}
static int list_entry(void *context,const char *name,uint32_t size){
    (void)context;console_write("  ");console_write(name);
    if(size){console_write("  (");console_u32(size);console_write(" bytes)");}
    console_write("\n");
    return 0;
}
static int has_suffix(const char *name,const char *suffix){
    size_t a=strlen(name),b=strlen(suffix);if(a<b)return 0;
    name+=a-b;for(size_t i=0;i<b;i++){char x=name[i],y=suffix[i];if(x>='A'&&x<='Z')x=(char)(x+32);if(y>='A'&&y<='Z')y=(char)(y+32);if(x!=y)return 0;}return 1;
}
static int tokenize(char *line,char **argv){
    int argc=0;char *p=line;
    while(*p&&argc<(int)SHELL_ARGS){while(*p==' '||*p=='\t')*p++=0;if(!*p)break;argv[argc++]=p;while(*p&&*p!=' '&&*p!='\t')p++;if(*p)*p++=0;}
    return argc;
}
static int yex_load(const char *argument, char *filename, size_t filename_capacity,
                     size_t *size_out, struct yn_yex_image *image)
{
    if (!argument || !*argument || strlen(argument) >= filename_capacity - 5u)
        return -1;
    size_t length = strlen(argument);
    memcpy(filename, argument, length + 1u);
    if (!has_suffix(filename, ".yex")) {
        memcpy(filename + length, ".yex", 5u);
    }
    if (yn_rootfs_read(filename, yex_file, sizeof(yex_file), size_out) != 0)
        return -2;
    if (yn_yex_validate(yex_file, *size_out, image) != 0)
        return -3;
    return 0;
}

static void yex_usage(void)
{
    console_write("YEX - Yumnei Executable launcher\n");
    console_write("Usage:\n");
    console_write("  yex run <file>       execute a .yex program\n");
    console_write("  yex verify <file>    validate a .yex executable\n");
    console_write("  yex info <file>      show executable metadata\n");
}

static void yex_command(int argc, char **argv)
{
    if (argc == 1 || (argc == 2 && string_equal_ci(argv[1], "help") == 0)) {
        yex_usage();
        return;
    }
    const char *operation = "run";
    const char *path = argv[1];
    if (argc == 3 && (string_equal_ci(argv[1], "run") == 0 ||
                      string_equal_ci(argv[1], "verify") == 0 ||
                      string_equal_ci(argv[1], "info") == 0)) {
        operation = argv[1];
        path = argv[2];
    } else if (argc != 2) {
        yex_usage();
        return;
    }

    char filename[160];
    size_t size = 0;
    struct yn_yex_image image;
    int loaded = yex_load(path, filename, sizeof(filename), &size, &image);
    if (loaded == -2) {
        console_write("yex: file not found or too large: ");
        console_write(path);
        console_write("\n");
        return;
    }
    if (loaded != 0) {
        console_write("yex: invalid or unsupported YEX v1 executable\n");
        return;
    }

    if (string_equal_ci(operation, "verify") == 0) {
        console_write("YEX verified: ");
        console_write(filename);
        console_write("\n");
        return;
    }
    if (string_equal_ci(operation, "info") == 0) {
        const struct yn_yex_header *h = image.header;
        console_write("File: "); console_write(filename); console_write("\n");
        console_write("Format: YEX v"); console_u32(h->version); console_write("\n");
        console_write("Architecture: x86-64\n");
        console_write("File size: "); console_u32((uint32_t)h->file_size); console_write(" bytes\n");
        console_write("Code size: "); console_u32((uint32_t)h->code_size); console_write(" bytes\n");
        console_write("Data size: "); console_u32((uint32_t)h->data_size); console_write(" bytes\n");
        console_write("Entry offset: "); console_u32((uint32_t)h->entry_offset); console_write("\n");
        console_write("BSS size: "); console_u32(h->bss_size); console_write(" bytes\n");
        console_write("Stack size: "); console_u32(h->stack_size); console_write(" bytes\n");
        return;
    }

    const struct yn_yex_header *header = image.header;
    uint64_t memory_size = header->code_size + header->data_size + header->bss_size;
    if (memory_size > 1024u * 1024u || header->stack_size > 64u * 1024u) {
        console_write("yex: executable exceeds the current runtime image or stack limit\n");
        return;
    }

    console_write("Starting "); console_write(filename); console_write("\n");
    int status = yn_yex_execute(yex_file, size);
    console_write("yex: process exited with status ");
    if (status < 0) console_write_char('-');
    console_u32(status < 0 ? 0u - (uint32_t)status : (uint32_t)status);
    console_write("\n");
}

static void shell_execute(const char *argument)
{
    if (!argument || strncmp(argument, "./", 2) != 0) {
        console_write("exec: only local ./program execution is supported.\n");
        return;
    }
    char *args[] = { "yex", "run", (char *)(argument + 2) };
    yex_command(3, args);
}

static void raex_command(int argc, char **argv){
    (void)argc; (void)argv;
    console_write("raex: denied: kernel credential and privilege service is unavailable.\n");
    console_write("No command was executed and no privileges were changed.\n");
}

static void ypt_command(int argc, char **argv){
    if(argc==1 || (argc==2 && string_equal_ci(argv[1],"help")==0)){
        console_write("YPT - Yumnei Package Tool\nUsage: ypt <status|db|help>\n");
        return;
    }
    if(argc==2 && string_equal_ci(argv[1],"status")==0){
        console_write("Database: /var/lib/ypt/installed.json\nRepositories: /etc/ypt/repos.d/\nMode: read-only inspection\n");
        console_write("Install/remove/update require writable filesystem and native network services.\n");
        return;
    }
    if(argc==2 && string_equal_ci(argv[1],"db")==0){
        size_t size=0;
        if(yn_rootfs_read("/var/lib/ypt/installed.json",yex_file,sizeof(yex_file),&size)!=0){console_write("ypt: cannot read package database\n");return;}
        yn_console_write((const char *)yex_file,size);
        if(!size || yex_file[size-1]!='\n') console_write("\n");
        return;
    }
    console_write("ypt: unsupported operation; run ypt help\n");
}
static void shell_help(void){
    console_write("Commands:\n");
    console_write("  ls [path]             list a directory\n");
    console_write("  cd <path>             change directory\n");
    console_write("  pwd                   print current directory\n");
    console_write("  cat <file>            print a text file\n");
    console_write("  wrtf <file>           edit an existing text file (Ctrl+O save, Ctrl+X exit)\n");
    console_write("  yex [run|verify|info] <file>  manage native YEX programs\n");
    console_write("  ypt [status|db|help]   inspect package manager state\n");
    console_write("  raex <command>         privileged command frontend (fails closed)\n");
    console_write("  ./<program>           execute a local YEX program\n");
    console_write("  whoami, uname         show session and system identity\n");
    console_write("  status                show memory map, disk, and network status\n");
    console_write("  echo                  print text\n");
    console_write("  clear                 clear the screen\n");
    console_write("  help                  show this help\n");
    console_write("  exit                  keep the system shell running\n");
}
static void shell_list(const char *path){
    if(yn_rootfs_list(path,list_entry,NULL)!=0)console_write("ls: cannot read directory\n");
}
static void shell_cat(const char *path){
    size_t size=0;if(yn_rootfs_read(path,yex_file,sizeof(yex_file),&size)!=0){console_write("cat: file not found or too large\n");return;}
    yn_console_write((const char *)yex_file,size);if(!size||yex_file[size-1]!='\n')console_write("\n");
}
static void shell_lsf(const char *path)
{
    size_t size = 0;
    if (yn_rootfs_read(path, yex_file, sizeof(yex_file), &size) != 0) {
        console_write("lsf: cannot read file\n");
        return;
    }

    uint32_t line_number = 1u;
    size_t start = 0;
    for (size_t i = 0; i < size; ++i) {
        if (yex_file[i] == '\n') {
            size_t line_length = i - start;
            if (line_length != 0u) {
                uint32_t digits = 1u;
                for (uint32_t n = line_number; n >= 10u; n /= 10u) ++digits;
                for (uint32_t pad = digits < 6u ? 6u - digits : 0u; pad; --pad)
                    console_write_char(' ');
                console_u32(line_number++);
                console_write_char('\t');
                yn_console_write((const char *)yex_file + start, line_length);
            } else {
                console_write("      ");
            }
            console_write_char('\n');
            start = i + 1u;
        }
    }
    if (start < size) {
        uint32_t digits = 1u;
        for (uint32_t n = line_number; n >= 10u; n /= 10u) ++digits;
        for (uint32_t pad = digits < 6u ? 6u - digits : 0u; pad; --pad)
            console_write_char(' ');
        console_u32(line_number);
        console_write_char('\t');
        yn_console_write((const char *)yex_file + start, size - start);
        console_write_char('\n');
    }
}

#define WRTF_BUFFER_CAPACITY 65536u
#define WRTF_SCREEN_ROWS 20u
static char wrtf_buffer[WRTF_BUFFER_CAPACITY];

/* Keep the editor independent of a hosted libc memmove implementation. */
static void *wrtf_memmove(void *destination, const void *source, size_t length)
{
    unsigned char *dst = (unsigned char *)destination;
    const unsigned char *src = (const unsigned char *)source;

    if (dst < src) {
        for (size_t i = 0; i < length; ++i) dst[i] = src[i];
    } else if (dst > src) {
        while (length) {
            --length;
            dst[length] = src[length];
        }
    }
    return destination;
}

static size_t wrtf_line_start(size_t pos)
{
    while (pos && wrtf_buffer[pos - 1u] != '\n') --pos;
    return pos;
}
static size_t wrtf_line_end(size_t pos, size_t length)
{
    while (pos < length && wrtf_buffer[pos] != '\n') ++pos;
    return pos;
}
static size_t wrtf_line_column(size_t pos)
{
    return pos - wrtf_line_start(pos);
}
static size_t wrtf_move_vertical(size_t pos, size_t length, int direction,
                                 size_t preferred_column)
{
    size_t start = wrtf_line_start(pos);
    if (direction < 0) {
        if (!start) return pos;
        size_t previous_end = start - 1u;
        size_t previous_start = wrtf_line_start(previous_end);
        size_t previous_length = previous_end - previous_start;
        return previous_start + (preferred_column < previous_length ? preferred_column : previous_length);
    }
    size_t end = wrtf_line_end(pos, length);
    if (end >= length) return pos;
    size_t next_start = end + 1u;
    size_t next_end = wrtf_line_end(next_start, length);
    size_t next_length = next_end - next_start;
    return next_start + (preferred_column < next_length ? preferred_column : next_length);
}
static void wrtf_render(const char *path, size_t length, size_t cursor, int dirty)
{
    size_t cursor_line = 0;
    for (size_t i = 0; i < cursor; ++i)
        if (wrtf_buffer[i] == '\n') ++cursor_line;
    size_t first_line = cursor_line >= WRTF_SCREEN_ROWS
        ? cursor_line - (WRTF_SCREEN_ROWS - 1u) : 0u;

    console_clear();
    console_write("Yumnei wrtf | ");
    console_write(path);
    console_write("\n");
    console_write("Ctrl+O Save  Ctrl+X Exit  Arrows Move  Home/End  Del/Backspace\n");

    size_t pos = 0;
    size_t line_number = 0;
    while (line_number < first_line && pos < length) {
        if (wrtf_buffer[pos++] == '\n') ++line_number;
    }

    size_t row = 0;
    while (row < WRTF_SCREEN_ROWS) {
        if (pos == cursor) console_write_char('_');
        if (pos >= length) {
            if (pos == cursor) { /* cursor marker already rendered */ }
            console_write_char('\n');
            ++row;
            if (pos >= length) break;
            continue;
        }
        char ch = wrtf_buffer[pos++];
        if (ch == '\n') {
            console_write_char('\n');
            ++row;
        } else {
            console_write_char(ch);
        }
    }
    while (row < WRTF_SCREEN_ROWS) {
        console_write_char('\n');
        ++row;
    }
    console_write("-------------------- ");
    console_write(dirty ? "Modified" : "Saved");
    console_write(" | ");
    console_u32((uint32_t)length);
    console_write(" bytes --------------------\n");
}

static void shell_wrtf(const char *path)
{
    size_t length = 0;
    if (!path || !*path ||
        yn_rootfs_read(path, wrtf_buffer, sizeof(wrtf_buffer) - 1u, &length) != 0) {
        console_write("wrtf: cannot open existing file (limit 65535 bytes).\n");
        return;
    }
    if (length >= sizeof(wrtf_buffer)) {
        console_write("wrtf: file exceeds the editor's 65535-byte limit.\n");
        return;
    }
    wrtf_buffer[length] = 0;
    size_t cursor = 0;
    int dirty = 0;
    int save_failed = 0;
    wrtf_render(path, length, cursor, dirty);
    for (;;) {
        int key = keyboard_poll_key();
        if (key < 0) { __asm__ volatile("pause"); continue; }
        if (key == 15) {
            if (yn_rootfs_write(path, wrtf_buffer, length) == 0) {
                dirty = 0;
            } else {
                save_failed = 1;
                /* Keep the edit buffer intact if ext2 cannot store its size. */
                dirty = 1;
            }
            goto wrtf_refresh;
        }
        if (key == 24) {
            console_clear();
            console_write(dirty ? "wrtf: changes not saved; leaving editor.\n" :
                                  "wrtf: closed.\n");
            return;
        }
        if (key == KEY_LEFT) {
            if (cursor) --cursor;
            goto wrtf_refresh;
        }
        if (key == KEY_RIGHT) {
            if (cursor < length) ++cursor;
            goto wrtf_refresh;
        }
        if (key == KEY_HOME) {
            cursor = wrtf_line_start(cursor);
            goto wrtf_refresh;
        }
        if (key == KEY_END) {
            cursor = wrtf_line_end(cursor, length);
            goto wrtf_refresh;
        }
        if (key == KEY_UP || key == KEY_DOWN) {
            size_t column = wrtf_line_column(cursor);
            cursor = wrtf_move_vertical(cursor, length,
                                        key == KEY_UP ? -1 : 1, column);
            goto wrtf_refresh;
        }
        if (key == 8 || key == 127) {
            if (cursor) {
                wrtf_memmove(wrtf_buffer + cursor - 1u, wrtf_buffer + cursor,
                        length - cursor + 1u);
                --cursor;
                --length;
                dirty = 1;
            }
            goto wrtf_refresh;
        }
        if (key == KEY_DELETE) {
            if (cursor < length) {
                wrtf_memmove(wrtf_buffer + cursor, wrtf_buffer + cursor + 1u,
                        length - cursor);
                --length;
                dirty = 1;
            }
            goto wrtf_refresh;
        }
        if (key == '\r' || key == '\n' || (key >= 32 && key < 127)) {
            if (length + 1u >= sizeof(wrtf_buffer)) goto wrtf_refresh;
            wrtf_memmove(wrtf_buffer + cursor + 1u, wrtf_buffer + cursor,
                    length - cursor + 1u);
            wrtf_buffer[cursor++] = (char)(key == '\r' ? '\n' : key);
            ++length;
            dirty = 1;
        }
    wrtf_refresh:
        wrtf_render(path, length, cursor, dirty);
        if (save_failed) {
            console_write("SAVE FAILED: file may be too large for its disk blocks.\n");
            save_failed = 0;
        }
    }
}

static void shell_echo(char **argv,int argc){
    for(int i=1;i<argc;i++){if(i>1)console_write_char(' ');console_write(argv[i]);}
    console_write("\n");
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

    console_write("Network: unavailable (network driver is not implemented)\n");
}

static void shell_loop(void)
{
    char line[SHELL_LINE_MAX];
    char *argv[SHELL_ARGS];

    console_write("\nYumnei V2.1\nDistributed by YNU Systems\n");
    shell_login();
    console_write("Native x86-64 shell. Type help.\n");

    for (;;) {
        char prompt[48]="";
        size_t user_len=strlen(logged_in_user);
        if(user_len>31u)user_len=31u;
        memcpy(prompt,logged_in_user,user_len);
        memcpy(prompt+user_len,"$user: ",8u);
        (void)read_shell_command(prompt,line,sizeof(line));
        int argc = tokenize(line, argv);
        if (!argc) continue;
        if (!string_equal_ci(argv[0], "help")) {
            shell_help();
        } else if (!string_equal_ci(argv[0], "ls")) {
            if (argc > 2) console_write("Usage: ls [path]\n");
            else shell_list(argc == 2 ? argv[1] : yn_rootfs_cwd());
        } else if (!string_equal_ci(argv[0], "pwd")) {
            if (argc != 1) console_write("Usage: pwd\n");
            else { console_write(yn_rootfs_cwd()); console_write("\n"); }
        } else if (!string_equal_ci(argv[0], "cd")) {
            if (argc != 2 || yn_rootfs_chdir(argv[1]) != 0)
                console_write("cd: directory not found\n");
        } else if (!string_equal_ci(argv[0], "cat")) {
            if (argc != 2) console_write("Usage: cat <file>\n");
            else shell_cat(argv[1]);
        } else if (!string_equal_ci(argv[0], "wrtf")) {
            if (argc != 2) console_write("Usage: wrtf <file>\n");
            else shell_wrtf(argv[1]);
        } else if (!string_equal_ci(argv[0], "lsf")) {
            if (argc != 2) console_write("Usage: lsf <file>\n");
            else shell_lsf(argv[1]);
        } else if (!string_equal_ci(argv[0], "yex")) {
            yex_command(argc, argv);
        } else if (!string_equal_ci(argv[0], "ypt")) {
            ypt_command(argc, argv);
        } else if (!string_equal_ci(argv[0], "raex")) {
            raex_command(argc, argv);
        } else if (!string_equal_ci(argv[0], "status")) {
            if (argc != 1) console_write("Usage: status\n");
            else device_status();
        } else if (!string_equal_ci(argv[0], "whoami")) {
            console_write(logged_in_user);console_write("\n");
        } else if (!string_equal_ci(argv[0], "uname")) {
            console_write("Yumnei 2.1 x86_64\n");
        } else if (!string_equal_ci(argv[0], "echo")) {
            shell_echo(argv, argc);
        } else if (!string_equal_ci(argv[0], "clear")) {
            console_clear();
        } else if (!string_equal_ci(argv[0], "exit")) {
            console_write("The system shell cannot be exited.\n");
        } else if (!strncmp(argv[0], "./", 2)) {
            if (argc != 1) console_write("Usage: ./<program>\n");
            else shell_execute(argv[0]);
        } else {
            console_write("Unknown command: ");
            console_write(argv[0]);
            console_write("\n");
        }
    }
}
void kernel64_main(uint32_t multiboot_magic,uint32_t multiboot_info){
    console_init();keyboard_init();console_write("\nYumnei V2.1\nDistributed by YNU Systems\n");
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
    shell_loop();
    for(;;)__asm__ volatile("cli; hlt");
}
