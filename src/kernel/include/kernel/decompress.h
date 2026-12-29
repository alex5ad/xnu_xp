#pragma once
#include <kernel/types.h>

/* Compression format detection results */
#define COMP_NONE   0
#define COMP_GZ     1
#define COMP_XZ     2
#define COMP_ZSTD   3

/* errno values (local, kernel) */
#ifndef ENOSYS
#define ENOSYS  38
#endif
#ifndef EINVAL
#define EINVAL  22
#endif
#ifndef ENOMEM
#define ENOMEM  12
#endif

/* ssize_t equivalent for freestanding kernel */
typedef long ssize_t;

ssize_t decompress_xz(const void *src, size_t src_len,
                      void *dst, size_t dst_cap);
ssize_t decompress_zstd(const void *src, size_t src_len,
                        void *dst, size_t dst_cap);
int detect_compression(const void *data, size_t len);
