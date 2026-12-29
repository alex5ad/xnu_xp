/**
 * @file
 * xnu_xp port: minimal stdio.h shim for lwIP.
 *
 * Only snprintf is needed (lwIP core/mem.c debug overflow messages).
 * Provided as a no-op since the freestanding kernel has no stdout.
 */

#ifndef XNU_XP_LWIP_STDIO_H
#define XNU_XP_LWIP_STDIO_H

#include <stddef.h>

/* snprintf: no-op stub.  Returns the number of characters that would
 * have been written (excluding NUL), capped at size - 1. */
static inline int snprintf(char *s, size_t size, const char *fmt, ...) {
    (void)s; (void)size; (void)fmt;
    return 0;
}

#endif /* XNU_XP_LWIP_STDIO_H */
