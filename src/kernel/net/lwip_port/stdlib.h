/**
 * @file
 * xnu_xp port: minimal stdlib.h shim for lwIP.
 *
 * Only atoi is needed (lwIP core/netif.c interface name parsing).
 */

#ifndef XNU_XP_LWIP_STDLIB_H
#define XNU_XP_LWIP_STDLIB_H

#include <stddef.h>

int atoi(const char *nptr);

#endif /* XNU_XP_LWIP_STDLIB_H */
