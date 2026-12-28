#ifndef YUMNEI_USER_EXEC64_H
#define YUMNEI_USER_EXEC64_H
#include <stddef.h>
#include <stdint.h>
int yn_user_init(void);
int yn_user_range(uint64_t address,uint64_t length);
int yn_yex_execute(const void *file,size_t size);
#endif
