#pragma once
#include <kernel/types.h>

/* Returns 1 and sets *out and *size for a named embedded ELF image. */
int initramfs_lookup(const char *name, const uint8_t **out, size_t *size);
