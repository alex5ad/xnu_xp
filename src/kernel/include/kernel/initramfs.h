#pragma once
#include <kernel/types.h>

/* Returns 1 and sets *out and *size for a named embedded ELF image. */
int initramfs_count(void);
int initramfs_get(int index, char *name, size_t cap, const uint8_t **out,
                  size_t *size); /* 1 on success */
int initramfs_lookup(const char *name, const uint8_t **out, size_t *size);
