/* Minimal runtime for Yumnei user programs: system calls and string helpers. */
#ifndef YUMNEI_USER_LIB_H
#define YUMNEI_USER_LIB_H
#include <stddef.h>
#include <stdint.h>
enum { SYS_EXIT, SYS_WRITE, SYS_ARGS, SYS_READ, SYS_SAVE, SYS_LIST, SYS_KEY, SYS_INFO,
       SYS_CLEAR, SYS_EXISTS, SYS_SCREEN, SYS_EXEC, SYS_COLOR, SYS_STATUS, SYS_MKDIR,
       SYS_REMOVE,
       SYS_MOUNT, SYS_UPDATE,
       SYS_DOWNLOAD = 18,
       SYS_YPKG_INSTALL = 19,
       SYS_BLOCKS = 20,
       SYS_CDCHK = 21
};
static long sys(long n, long a, long b, long c)
{
    long r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c) : "memory");
    return r;
}
void *memcpy(void *to, const void *from, size_t n)
{
    char *d = to; const char *s = from;
    while (n--) *d++ = *s++;
    return to;
}
void *memmove(void *to, const void *from, size_t n)
{
    char *d = to; const char *s = from;
    if (d < s) while (n--) *d++ = *s++;
    else while (n--) d[n] = s[n];
    return to;
}
void *memset(void *to, int v, size_t n)
{
    char *d = to;
    while (n--) *d++ = (char)v;
    return to;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static int streq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static void write_bytes(const char *s, size_t n)
{
    while (n) { size_t c = n > 4096 ? 4096 : n; sys(SYS_WRITE, 1, (long)s, (long)c); s += c; n -= c; }
}
static void print(const char *s) { write_bytes(s, strlen(s)); }
static void print_number(long v)
{
    char b[24]; int i = 24; unsigned long u = v < 0 ? 0UL - (unsigned long)v : (unsigned long)v;
    do { b[--i] = (char)('0' + u % 10); u /= 10; } while (u);
    if (v < 0) b[--i] = '-';
    write_bytes(b + i, (size_t)(24 - i));
}
#endif
