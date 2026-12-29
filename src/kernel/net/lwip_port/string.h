/**
 * @file
 * xnu_xp port: minimal string.h shim for lwIP.
 *
 * Freestanding kernel has no libc.  lwIP's sockets.c/def.c include
 * <string.h>; this shim declares the subset they use, backed by the
 * kernel's lib/string.c implementations.
 */

#ifndef XNU_XP_LWIP_STRING_H
#define XNU_XP_LWIP_STRING_H

#include <stddef.h>

void *memset(void *dst, int c, size_t n);
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
size_t strlen(const char *s);
int strcmp(const char *s1, const char *s2);
int strncmp(const char *s1, const char *s2, size_t n);
char *strncpy(char *dst, const char *src, size_t n);
char *strchr(const char *s, int c);
int memcmp(const void *s1, const void *s2, size_t n);

#endif /* XNU_XP_LWIP_STRING_H */
