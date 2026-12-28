/* wrtf: a small nano-style editor. Included once by kernel64.c. */
#define WRTF_CAPACITY 65536u
#define WRTF_ROWS 21u     /* text rows 1..21 */
#define WRTF_TAB 4u
static char wrtf_buffer[WRTF_CAPACITY];
static char wrtf_clip[WRTF_CAPACITY];
static size_t wrtf_length, wrtf_cursor, wrtf_top, wrtf_clip_length;
static volatile uint16_t *const wrtf_vga = (volatile uint16_t *)0xb8000;

static void wrtf_memmove(char *to, const char *from, size_t n)
{
    if (to < from) while (n--) *to++ = *from++;
    else while (n--) to[n] = from[n];
}
static void wrtf_put(unsigned x, unsigned y, char c, uint8_t color)
{
    if (x < 80u && y < 25u) wrtf_vga[y * 80u + x] = (uint16_t)(uint8_t)c | ((uint16_t)color << 8);
}
static unsigned wrtf_text(unsigned x, unsigned y, const char *s, uint8_t color)
{
    while (*s && x < 80u) wrtf_put(x++, y, *s++, color);
    return x;
}
static void wrtf_fill(unsigned y, uint8_t color)
{
    for (unsigned x = 0; x < 80u; ++x) wrtf_put(x, y, ' ', color);
}
static void wrtf_cursor_at(unsigned x, unsigned y)
{
    uint16_t at = (uint16_t)(y * 80u + x);
    __asm__ volatile("outb %0,%1" :: "a"((uint8_t)0x0f), "Nd"((uint16_t)0x3d4));
    __asm__ volatile("outb %0,%1" :: "a"((uint8_t)at), "Nd"((uint16_t)0x3d5));
    __asm__ volatile("outb %0,%1" :: "a"((uint8_t)0x0e), "Nd"((uint16_t)0x3d4));
    __asm__ volatile("outb %0,%1" :: "a"((uint8_t)(at >> 8)), "Nd"((uint16_t)0x3d5));
}
static size_t wrtf_line_start(size_t pos)
{
    while (pos && wrtf_buffer[pos - 1u] != '\n') --pos;
    return pos;
}
static size_t wrtf_line_end(size_t pos)
{
    while (pos < wrtf_length && wrtf_buffer[pos] != '\n') ++pos;
    return pos;
}
/* Screen column of pos within its line, with tabs expanded. */
static size_t wrtf_column(size_t pos)
{
    size_t column = 0;
    for (size_t i = wrtf_line_start(pos); i < pos; ++i)
        column += wrtf_buffer[i] == '\t' ? WRTF_TAB - column % WRTF_TAB : 1u;
    return column;
}
static void wrtf_vertical(int direction, size_t preferred)
{
    size_t start = wrtf_line_start(wrtf_cursor), target;
    if (direction < 0) {
        if (!start) return;
        target = wrtf_line_start(start - 1u);
    } else {
        size_t end = wrtf_line_end(wrtf_cursor);
        if (end >= wrtf_length) return;
        target = end + 1u;
    }
    while (target < wrtf_line_end(target) && wrtf_column(target) < preferred) ++target;
    wrtf_cursor = target;
}
static void wrtf_draw(const char *path, int dirty, const char *status)
{
    size_t line_start = wrtf_line_start(wrtf_cursor);
    if (line_start < wrtf_top) wrtf_top = line_start;
    wrtf_top = wrtf_line_start(wrtf_top > wrtf_length ? wrtf_length : wrtf_top);
    size_t rows = 0;
    for (size_t i = wrtf_top; i < line_start; ++i) if (wrtf_buffer[i] == '\n') ++rows;
    while (rows >= WRTF_ROWS) { wrtf_top = wrtf_line_end(wrtf_top) + 1u; --rows; }

    wrtf_fill(0, 0x70);
    wrtf_text(2, 0, "Yumnei wrtf", 0x70);
    wrtf_text(wrtf_text(18, 0, "File: ", 0x70), 0, *path ? path : "New Buffer", 0x70);
    if (dirty) wrtf_text(70, 0, "Modified", 0x70);

    size_t column = wrtf_column(wrtf_cursor);
    size_t shift = column >= 79u ? column - 70u : 0u; /* scroll long cursor line */
    size_t pos = wrtf_top;
    int more = 1;
    for (unsigned row = 1; row <= WRTF_ROWS; ++row) {
        wrtf_fill(row, console_color());
        if (!more) continue;
        size_t end = wrtf_line_end(pos), c = 0;
        size_t skip = pos == line_start ? shift : 0u;
        for (size_t i = pos; i < end && c < skip + 80u; ++i) {
            size_t width = wrtf_buffer[i] == '\t' ? WRTF_TAB - c % WRTF_TAB : 1u;
            for (size_t k = 0; k < width; ++k, ++c)
                if (c >= skip && c - skip < 80u)
                    wrtf_put((unsigned)(c - skip), row, wrtf_buffer[i] == '\t' ? ' ' : wrtf_buffer[i], console_color());
        }
        if (c > skip + 79u) wrtf_put(79, row, '$', 0x70);
        more = end < wrtf_length;
        pos = end + 1u;
    }
    wrtf_fill(22, 0x07);
    if (*status) {
        unsigned x = wrtf_text(2, 22, "[ ", 0x70);
        wrtf_text(wrtf_text(x, 22, status, 0x70), 22, " ]", 0x70);
    }
    static const char *const keys[2][5][2] = {
        {{"^O", "Write Out"}, {"^W", "Where Is"}, {"^K", "Cut Line"}, {"^U", "Paste"}, {"^C", "Position"}},
        {{"^X", "Exit"}, {"^A", "Line Start"}, {"^E", "Line End"}, {"^Y", "Page Up"}, {"^V", "Page Down"}}};
    for (unsigned r = 0; r < 2; ++r) {
        wrtf_fill(23 + r, 0x07);
        for (unsigned i = 0; i < 5; ++i) {
            wrtf_text(i * 16u, 23 + r, keys[r][i][0], 0x70);
            wrtf_text(i * 16u + 3u, 23 + r, keys[r][i][1], 0x07);
        }
    }
    rows = 0;
    for (size_t i = wrtf_top; i < line_start; ++i) if (wrtf_buffer[i] == '\n') ++rows;
    wrtf_cursor_at((unsigned)(column - shift), (unsigned)(1u + rows));
}
static int wrtf_key(void)
{
    int key;
    while ((key = keyboard_poll_key()) < 0) __asm__ volatile("pause");
    return key;
}
/* One-line prompt on the status row. Returns 0 on Enter, -1 on Ctrl+C. */
static int wrtf_prompt(const char *label, char *value, size_t capacity)
{
    size_t n = strlen(value);
    for (;;) {
        wrtf_fill(22, 0x70);
        unsigned x = wrtf_text(wrtf_text(1, 22, label, 0x70), 22, value, 0x70);
        wrtf_cursor_at(x < 80u ? x : 79u, 22);
        int key = wrtf_key();
        if (key == 3) return -1;
        if (key == '\n' || key == '\r') return 0;
        if ((key == '\b' || key == 127) && n) value[--n] = 0;
        else if (key >= ' ' && key < 127 && n + 1u < capacity) { value[n++] = (char)key; value[n] = 0; }
    }
}
static void wrtf_insert(const char *data, size_t n)
{
    if (n > WRTF_CAPACITY - 1u - wrtf_length) return;
    wrtf_memmove(wrtf_buffer + wrtf_cursor + n, wrtf_buffer + wrtf_cursor, wrtf_length - wrtf_cursor);
    memcpy(wrtf_buffer + wrtf_cursor, data, n);
    wrtf_length += n;
    wrtf_cursor += n;
}
static void wrtf_remove(size_t at, size_t n)
{
    wrtf_memmove(wrtf_buffer + at, wrtf_buffer + at + n, wrtf_length - at - n);
    wrtf_length -= n;
}
static void shell_wrtf(const char *argument)
{
    static char path[128], search[64];
    size_t size = 0;
    const char *status = "";
    if (!argument || strlen(argument) >= sizeof(path)) { console_write("wrtf: path too long\n"); return; }
    memcpy(path, argument, strlen(argument) + 1u);
    if (*path && yn_rootfs_read(path, wrtf_buffer, sizeof(wrtf_buffer) - 1u, &size) != 0) {
        if (yn_rootfs_exists(path)) { console_write("wrtf: cannot open (not a file, or over 64 KiB)\n"); return; }
        status = "New File";
        size = 0;
    }
    wrtf_length = size;
    wrtf_cursor = wrtf_top = 0;
    int dirty = 0, last_cut = 0, leaving = 0;
    size_t preferred = 0;
    for (;;) {
        wrtf_draw(path, dirty, status);
        int key = wrtf_key();
        status = "";
        int vertical = key == KEY_UP || key == KEY_DOWN || key == KEY_PAGE_UP ||
                       key == KEY_PAGE_DOWN || key == 25 || key == 22;
        if (!vertical) preferred = wrtf_column(wrtf_cursor);
        if (key == 24) { /* Ctrl+X */
            if (!dirty) break;
            wrtf_fill(22, 0x70);
            wrtf_text(1, 22, "Save modified buffer?  Y: Yes   N: No   ^C: Cancel", 0x70);
            int answer;
            do answer = wrtf_key(); while (answer != 'y' && answer != 'Y' && answer != 'n' && answer != 'N' && answer != 3);
            if (answer == 'n' || answer == 'N') break;
            if (answer == 3) continue;
            leaving = 1;
            key = 15;
        }
        if (key == 15) { /* Ctrl+O */
            char name[128];
            memcpy(name, path, sizeof(name));
            if (wrtf_prompt("File Name to Write: ", name, sizeof(name)) != 0 || !*name) status = "Cancelled";
            else if (yn_rootfs_write(name, wrtf_buffer, wrtf_length) != 0) status = "Error: could not write file";
            else {
                memcpy(path, name, sizeof(path));
                dirty = 0;
                status = "Wrote file";
                if (leaving) break;
            }
            leaving = 0;
        } else if (key == 23) { /* Ctrl+W */
            if (wrtf_prompt("Search: ", search, sizeof(search)) == 0 && *search) {
                size_t n = strlen(search), found = wrtf_length;
                for (size_t step = 1; step <= wrtf_length && found == wrtf_length; ++step) {
                    size_t i = (wrtf_cursor + step) % wrtf_length, k = 0;
                    while (k < n && i + k < wrtf_length && wrtf_buffer[i + k] == search[k]) ++k;
                    if (k == n) found = i;
                }
                if (found < wrtf_length) wrtf_cursor = found; else status = "Not found";
            }
        } else if (key == 11) { /* Ctrl+K: repeated presses gather lines */
            size_t start = wrtf_line_start(wrtf_cursor), end = wrtf_line_end(wrtf_cursor);
            if (end < wrtf_length) ++end;
            if (!last_cut) wrtf_clip_length = 0;
            if (end > start && end - start <= WRTF_CAPACITY - wrtf_clip_length) {
                memcpy(wrtf_clip + wrtf_clip_length, wrtf_buffer + start, end - start);
                wrtf_clip_length += end - start;
                wrtf_remove(start, end - start);
                wrtf_cursor = start;
                dirty = 1;
            }
        } else if (key == 21) { /* Ctrl+U */
            if (wrtf_clip_length) { wrtf_insert(wrtf_clip, wrtf_clip_length); dirty = 1; }
        } else if (key == 3) { /* Ctrl+C */
            static char where[32];
            size_t line = 1;
            for (size_t i = 0; i < wrtf_cursor; ++i) if (wrtf_buffer[i] == '\n') ++line;
            size_t values[2] = {line, wrtf_column(wrtf_cursor) + 1u};
            char *out = where;
            for (unsigned v = 0; v < 2; ++v) {
                const char *label = v ? ", column " : "line ";
                while (*label) *out++ = *label++;
                char digits[20]; unsigned n = 0;
                do { digits[n++] = (char)('0' + values[v] % 10u); values[v] /= 10u; } while (values[v]);
                while (n) *out++ = digits[--n];
            }
            *out = 0;
            status = where;
        } else if (key == KEY_LEFT) {
            if (wrtf_cursor) --wrtf_cursor;
        } else if (key == KEY_RIGHT) {
            if (wrtf_cursor < wrtf_length) ++wrtf_cursor;
        } else if (key == KEY_UP) {
            wrtf_vertical(-1, preferred);
        } else if (key == KEY_DOWN) {
            wrtf_vertical(1, preferred);
        } else if (key == KEY_PAGE_UP || key == 25 || key == KEY_PAGE_DOWN || key == 22) {
            int direction = key == KEY_PAGE_UP || key == 25 ? -1 : 1;
            for (unsigned i = 0; i < WRTF_ROWS - 1u; ++i) wrtf_vertical(direction, preferred);
        } else if (key == KEY_HOME || key == 1) {
            wrtf_cursor = wrtf_line_start(wrtf_cursor);
        } else if (key == KEY_END || key == 5) {
            wrtf_cursor = wrtf_line_end(wrtf_cursor);
        } else if (key == '\b' || key == 127) {
            if (wrtf_cursor) { wrtf_remove(--wrtf_cursor, 1); dirty = 1; }
        } else if (key == KEY_DELETE) {
            if (wrtf_cursor < wrtf_length) { wrtf_remove(wrtf_cursor, 1); dirty = 1; }
        } else if (key == '\n' || key == '\r' || key == '\t' || (key >= ' ' && key < 127)) {
            char ch = key == '\r' ? '\n' : (char)key;
            size_t before = wrtf_length;
            wrtf_insert(&ch, 1);
            if (wrtf_length == before) status = "Buffer full (64 KiB)"; else dirty = 1;
        }
        last_cut = key == 11;
    }
    console_clear();
}
