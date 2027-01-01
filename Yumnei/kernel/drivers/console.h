#ifndef CONSOLE_H
#define CONSOLE_H
#include <stdint.h>
void console_init(void);
void console_clear(void);
uint8_t console_color(void);
void console_set_color(uint8_t color);
void console_write_char(char c);
void console_cursor_move(int cells);
void console_write(const char *message);
#endif /* CONSOLE_H */
