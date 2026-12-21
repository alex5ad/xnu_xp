#pragma once
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

long write(int fd, const void *buf, size_t len);
void exit(int status) __attribute__((noreturn));
void _exit(int status) __attribute__((noreturn));
int getpid(void);
void *brk(void *addr);

#ifdef __cplusplus
}
#endif
