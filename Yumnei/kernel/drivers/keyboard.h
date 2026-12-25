#ifndef ZAYTOONOS_KEYBOARD_H
#define ZAYTOONOS_KEYBOARD_H

#include <stdint.h>

void keyboard_init(void);
void keyboard_irq_handler(void);

/* Special key codes returned by keyboard_poll_key(). */
enum {
    KEY_UP = 0x100, KEY_DOWN, KEY_LEFT, KEY_RIGHT,
    KEY_HOME, KEY_END, KEY_DELETE
};
int keyboard_poll_key(void);
char kernel_get_char(void);
void kernel_read_line(char *dest_buf, uint32_t max_len);

/* Compatibility APIs used by existing in-kernel applications. */
char keyboard_getchar(void);
int keyboard_poll_char(void);

#endif
