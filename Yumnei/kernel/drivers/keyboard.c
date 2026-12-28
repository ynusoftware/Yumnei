#include "kernel/drivers/keyboard.h"
#include "kernel/arch/io.h"
#include "kernel/drivers/console.h"
#include "kernel/types.h"

#define PS2_DATA        0x60u
#define PS2_STATUS      0x64u
#define KEYBOARD_BUFFER_SIZE 128u

static u8 shift_state;
static bool ctrl_state;
static bool caps_lock;
static bool extended_scancode;
static u8 pause_bytes_remaining;
static volatile int keyboard_buffer[KEYBOARD_BUFFER_SIZE];
static volatile u32 keyboard_buffer_head;
static volatile u32 keyboard_buffer_tail;

static const char scancode_map[128] = {
    [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4',
    [0x06] = '5', [0x07] = '6', [0x08] = '7', [0x09] = '8',
    [0x0A] = '9', [0x0B] = '0', [0x0C] = '-', [0x0D] = '=',
    [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r',
    [0x14] = 't', [0x15] = 'y', [0x16] = 'u', [0x17] = 'i',
    [0x18] = 'o', [0x19] = 'p', [0x1A] = '[', [0x1B] = ']',
    [0x1C] = '\n',
    [0x1E] = 'a', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f',
    [0x22] = 'g', [0x23] = 'h', [0x24] = 'j', [0x25] = 'k',
    [0x26] = 'l', [0x27] = ';', [0x28] = '\'', [0x29] = '`',
    [0x2B] = '\\',
    [0x2C] = 'z', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v',
    [0x30] = 'b', [0x31] = 'n', [0x32] = 'm', [0x33] = ',',
    [0x34] = '.', [0x35] = '/', [0x37] = '*', [0x39] = ' ',
};

static const char shifted_scancode_map[128] = {
    [0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$',
    [0x06] = '%', [0x07] = '^', [0x08] = '&', [0x09] = '*',
    [0x0A] = '(', [0x0B] = ')', [0x0C] = '_', [0x0D] = '+',
    [0x1A] = '{', [0x1B] = '}', [0x27] = ':', [0x28] = '"',
    [0x29] = '~', [0x2B] = '|', [0x33] = '<', [0x34] = '>',
    [0x35] = '?',
};

static bool ps2_wait_input_empty(void)
{
    for (u32 timeout = 0; timeout < 100000u; ++timeout) {
        if ((inb(PS2_STATUS) & 0x02u) == 0) {
            return true;
        }
        asm volatile("pause");
    }
    return false;
}

static bool ps2_wait_output_full(void)
{
    for (u32 timeout = 0; timeout < 100000u; ++timeout) {
        if ((inb(PS2_STATUS) & 0x01u) != 0) {
            return true;
        }
        asm volatile("pause");
    }
    return false;
}

static bool ps2_enable_keyboard(void)
{
    if (!ps2_wait_input_empty()) {
        return false;
    }
    outb(PS2_STATUS, 0x20u);
    if (!ps2_wait_output_full()) {
        return false;
    }
    u8 controller_config = inb(PS2_DATA);
    controller_config = (u8)(controller_config & (u8)~0x11u);

    if (!ps2_wait_input_empty()) {
        return false;
    }
    outb(PS2_STATUS, 0x60u);
    if (!ps2_wait_input_empty()) {
        return false;
    }
    outb(PS2_DATA, controller_config);
    if (!ps2_wait_input_empty()) {
        return false;
    }
    outb(PS2_STATUS, 0xAEu);
    return ps2_wait_input_empty();
}

static int keyboard_dequeue(void)
{
    if (keyboard_buffer_tail == keyboard_buffer_head) {
        return -1;
    }

    int c = keyboard_buffer[keyboard_buffer_tail];
    keyboard_buffer_tail = (keyboard_buffer_tail + 1u) % KEYBOARD_BUFFER_SIZE;
    return c;
}

static void keyboard_enqueue(int c)
{
    u32 next_head = (keyboard_buffer_head + 1u) % KEYBOARD_BUFFER_SIZE;
    if (next_head != keyboard_buffer_tail) {
        keyboard_buffer[keyboard_buffer_head] = c;
        keyboard_buffer_head = next_head;
    }
}

static int ps2_translate_scancode(u8 scancode)
{
    if (pause_bytes_remaining) { --pause_bytes_remaining; return -1; }
    if (scancode == 0xE1u) { pause_bytes_remaining = 5u; extended_scancode = false; return -1; }
    if (scancode == 0xE0u) { extended_scancode = true; return -1; }
    if (extended_scancode) {
        extended_scancode = false;
        if (scancode & 0x80u) return -1;
        switch (scancode) {
            case 0x48u: return KEY_UP;
            case 0x50u: return KEY_DOWN;
            case 0x4Bu: return KEY_LEFT;
            case 0x4Du: return KEY_RIGHT;
            case 0x47u: return KEY_HOME;
            case 0x4Fu: return KEY_END;
            case 0x53u: return KEY_DELETE;
            case 0x49u: return KEY_PAGE_UP;
            case 0x51u: return KEY_PAGE_DOWN;
            default: return -1;
        }
    }
    if (scancode == 0x1Du) { ctrl_state = true; return -1; }
    if (scancode == 0x9Du) { ctrl_state = false; return -1; }
    if (scancode == 0x2Au) { shift_state |= 1u; return -1; }
    if (scancode == 0x36u) { shift_state |= 2u; return -1; }
    if (scancode == 0xAAu) { shift_state &= (u8)~1u; return -1; }
    if (scancode == 0xB6u) { shift_state &= (u8)~2u; return -1; }
    if (scancode == 0x3Au) { caps_lock = !caps_lock; return -1; }
    if (scancode & 0x80u) return -1;
    char c = scancode_map[scancode];
    bool shifted = shift_state != 0u;
    if ((u8)c >= 97u && (u8)c <= 122u) {
        if (shifted != caps_lock) c = (char)(c - 32);
    } else if (shifted && shifted_scancode_map[scancode]) {
        c = shifted_scancode_map[scancode];
    }
    if (ctrl_state && c >= 'a' && c <= 'z') return c - 'a' + 1;
    if (ctrl_state && c >= 'A' && c <= 'Z') return c - 'A' + 1;
    return c ? (unsigned char)c : -1;
}
void keyboard_init(void)
{
    shift_state = 0;
    ctrl_state = false;
    caps_lock = false;
    extended_scancode = false;
    pause_bytes_remaining = 0;
    keyboard_buffer_head = 0;
    keyboard_buffer_tail = 0;

    for (u32 count = 0; count < 32u && (inb(PS2_STATUS) & 0x01u); ++count) {
        (void)inb(PS2_DATA);
    }

    if (!ps2_enable_keyboard()) {
        console_write("[keyboard] PS/2 controller unavailable; input may be unavailable.\n");
        return;
    }
}

void keyboard_irq_handler(void)
{
    u8 status = inb(PS2_STATUS);
    if ((status & 0x01u) == 0) {
        return;
    }

    u8 scancode = inb(PS2_DATA);
    if ((status & 0x20u) == 0) {
        int c = ps2_translate_scancode(scancode);
        if (c >= 0) {
            keyboard_enqueue(c);
        }
    }
}

char kernel_get_char(void)
{
    return keyboard_getchar();
}

void kernel_read_line(char *dest_buf, uint32_t max_len)
{
    if (dest_buf == 0 || max_len == 0) {
        return;
    }

    uint32_t length = 0;
    dest_buf[0] = '\0';

    for (;;) {
        char c = keyboard_getchar();
        
        // Terminals send \r (Carriage Return) on Enter. Handle it and move to next line.
        if (c == '\n' || c == '\r') {
            console_write_char(10);
            break;
        }
        
        // Handle Backspace / Delete keys
        if (c == '\b' || (uint8_t)c == 0x7Fu) {
            if (length != 0) {
                --length;
                dest_buf[length] = '\0';
                
                // Clear the character visually on the terminal screen
                console_write_char(8);
                console_write_char(32);
                console_write_char(8);
            }
            continue;
        }
        
        // Accept printable characters
        if ((c >= ' ' || c == '\t') && length < max_len - 1u) {
            console_write_char(c);
            dest_buf[length++] = c;
            dest_buf[length] = '\0';
        }
    }

    dest_buf[length] = '\0';
}


static int keyboard_poll_scancode(void) {
    u8 status = inb(PS2_STATUS);
    if ((status & 1u) == 0u) return -1;
    u8 code = inb(PS2_DATA);
    if (status & 0x20u) return -1;
    return ps2_translate_scancode(code);
}
int keyboard_poll_key(void) {
    int queued = keyboard_dequeue();
    if (queued >= 0) return queued;
    return keyboard_poll_scancode();
}
int keyboard_poll_char(void) {
    int key = keyboard_poll_key();
    return (key >= 0 && key < 256) ? key : -1;
}
char keyboard_getchar(void) {
    for (;;) { int c = keyboard_poll_char(); if (c >= 0) return (char)c; __asm__ volatile("pause"); }
}
