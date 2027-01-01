#include "kernel/types.h"
#include "kernel/arch/io.h"
#include "kernel/drivers/console.h"

#define VGA_TEXT_BUFFER ((volatile uint16_t *)0xB8000)
#define VGA_WIDTH 80u
#define VGA_HEIGHT 25u
#define VGA_CELLS (VGA_WIDTH * VGA_HEIGHT)
static uint8_t vga_color = 0x0Au;
#define TAB_WIDTH 4u
#define COM1 0x3F8u

/* COM1 is a bounded diagnostic mirror; VGA is the primary console. */
static void serial_init(void)
{
    outb(COM1 + 1u, 0u);
    outb(COM1 + 3u, 0x80u);
    outb(COM1, 3u);
    outb(COM1 + 1u, 0u);
    outb(COM1 + 3u, 3u);
    outb(COM1 + 2u, 0xC7u);
    outb(COM1 + 4u, 0x0Bu);
}

static void serial_putc(char c)
{
    for (uint32_t timeout = 0; timeout < 10000u; ++timeout) {
        if (inb(COM1 + 5u) & 0x20u) {
            outb(COM1, (uint8_t)c);
            return;
        }
        __asm__ volatile("pause");
    }
}

static uint16_t cursor_pos;

static void update_cursor(void)
{
    outb(0x3D4u, 0x0Fu);
    outb(0x3D5u, (uint8_t)(cursor_pos & 0xFFu));
    outb(0x3D4u, 0x0Eu);
    outb(0x3D5u, (uint8_t)(cursor_pos >> 8));
}

static void scroll_up(void)
{
    for (uint32_t i = 0; i < VGA_WIDTH * (VGA_HEIGHT - 1u); ++i)
        VGA_TEXT_BUFFER[i] = VGA_TEXT_BUFFER[i + VGA_WIDTH];

    for (uint32_t i = VGA_WIDTH * (VGA_HEIGHT - 1u); i < VGA_CELLS; ++i)
        VGA_TEXT_BUFFER[i] = (uint16_t)' ' | ((uint16_t)vga_color << 8);

    cursor_pos = cursor_pos >= VGA_WIDTH
        ? (uint16_t)(cursor_pos - VGA_WIDTH) : 0u;
}

static void keep_cursor_in_bounds(void)
{
    while (cursor_pos >= VGA_CELLS)
        scroll_up();
}

void console_clear(void)
{
    for (uint32_t i = 0; i < VGA_CELLS; ++i)
        VGA_TEXT_BUFFER[i] = (uint16_t)' ' | ((uint16_t)vga_color << 8);
    cursor_pos = 0;
    update_cursor();
}

/* Move the hardware cursor without touching any cells (line editing). */
void console_cursor_move(int cells)
{
    int pos = (int)cursor_pos + cells;
    if (pos < 0) pos = 0;
    if (pos >= (int)VGA_CELLS) pos = (int)VGA_CELLS - 1;
    cursor_pos = (uint16_t)pos;
    update_cursor();
}

static void console_putc(char c)
{
    if (c == '\n') {
        serial_putc('\r');
        serial_putc('\n');
        cursor_pos = (uint16_t)(cursor_pos - (cursor_pos % VGA_WIDTH) + VGA_WIDTH);
    } else if (c == '\r') {
        serial_putc('\r');
        cursor_pos = (uint16_t)(cursor_pos - (cursor_pos % VGA_WIDTH));
    } else if (c == '\b') {
        serial_putc('\b');
        if (cursor_pos > 0u) {
            --cursor_pos;
            VGA_TEXT_BUFFER[cursor_pos] =
                (uint16_t)' ' | ((uint16_t)vga_color << 8);
        }
    } else if (c == '\t') {
        serial_putc('\t');
        do {
            VGA_TEXT_BUFFER[cursor_pos++] =
                (uint16_t)' ' | ((uint16_t)vga_color << 8);
            keep_cursor_in_bounds();
        } while ((cursor_pos % TAB_WIDTH) != 0u);
    } else {
        serial_putc(c);
        VGA_TEXT_BUFFER[cursor_pos++] =
            (uint16_t)(uint8_t)c | ((uint16_t)vga_color << 8);
    }

    keep_cursor_in_bounds();
    update_cursor();
}

void console_init(void)
{
    serial_init();
    console_clear();
}

void console_write_char(char c)
{
    console_putc(c);
}

void console_write(const char *message)
{
    if (!message)
        return;
    while (*message)
        console_putc(*message++);
}

uint8_t console_color(void) { return vga_color; }

/* Switch text colour, repainting what is already on screen. */
void console_set_color(uint8_t color)
{
    if (color == vga_color) return;
    for (uint32_t i = 0; i < VGA_CELLS; ++i)
        if ((VGA_TEXT_BUFFER[i] >> 8) == vga_color)
            VGA_TEXT_BUFFER[i] = (uint16_t)((VGA_TEXT_BUFFER[i] & 0xFFu) | ((uint16_t)color << 8));
    vga_color = color;
}
