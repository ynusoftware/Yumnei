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
#if defined(CMD_cat) || defined(CMD_lsf) || defined(CMD_ypt) || defined(CMD_yex)
static char file[300000];
static long load(const char *path) { return sys(SYS_READ, (long)path, (long)file, sizeof(file)); }
#endif
#if defined(CMD_echo) || defined(CMD_whoami)
static const char *info(int what)
{
    static char value[512];
    sys(SYS_INFO, what, (long)value, sizeof(value));
    return value;
}
#endif

static int command(int argc)
{
    (void)argc;
#if defined(CMD_ls)
    static char names[32768];
    if (argc > 2) { print("Usage: ls [path]\n"); return 1; }
    long n = sys(SYS_LIST, (long)(argc == 2 ? argv[1] : "."), (long)names, sizeof(names));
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
    print("Yumnei 2.1 x86_64\n");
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
#elif defined(CMD_wrtf)
    if (argc != 2) { print("Usage: wrtf <file>\n"); return 1; }
    shell_wrtf(argv[1]);
#elif defined(CMD_raex)
    print("raex: denied: kernel credential and privilege service is unavailable.\n"
          "No command was executed and no privileges were changed.\n");
    return 1;
#elif defined(CMD_ypt)
    if (argc == 1 || (argc == 2 && streq(argv[1], "help"))) {
        print("YPT - Yumnei Package Tool\nUsage: ypt <status|db|help>\n");
    } else if (argc == 2 && streq(argv[1], "status")) {
        print("Database: /var/lib/ypt/installed.json\nRepositories: /etc/ypt/repos.d/\n"
              "Mode: read-only inspection\nInstall/remove/update are not implemented yet.\n");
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
          "  cat <file>            print a text file\n"
          "  wrtf <file>           edit or create a text file\n"
          "  yex [run|verify|info] <file>  manage native YEX programs\n"
          "  ypt [status|db|help]  inspect package manager state\n"
          "  raex <command>        privileged command frontend (fails closed)\n"
          "  ./<program>           execute a local YEX program\n"
          "  whoami, uname         show session and system identity\n"
          "  status                show memory map, disk, and network status\n"
          "  echo                  print text\n"
          "  clear                 clear the screen\n"
          "  help                  show this help\n"
          "  exit                  keep the system shell running (built-in)\n");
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
