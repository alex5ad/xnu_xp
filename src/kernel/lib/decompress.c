#include <kernel/decompress.h>
#include <kernel/types.h>
#include <kernel/heap.h>

/* Decompression API for package payloads (xz/zstd).
 *
 * Full xz/zstd implementations require integrating libzstd/xz-utils source
 * into the kernel.  These stubs provide the integration points and return
 * clear errors until the decoders are ported. */

/* Decompress an xz (.xz / .tar.xz) payload in-place.
 * Returns decompressed size, or negative errno. */
ssize_t decompress_xz(const void *src, size_t src_len,
                      void *dst, size_t dst_cap){
    (void)src;(void)src_len;(void)dst;(void)dst_cap;
    return -ENOSYS; /* xz decoder not yet ported */
}

/* Decompress a zstd (.zst / .tar.zst) payload in-place.
 * Returns decompressed size, or negative errno. */
ssize_t decompress_zstd(const void *src, size_t src_len,
                        void *dst, size_t dst_cap){
    (void)src;(void)src_len;(void)dst;(void)dst_cap;
    return -ENOSYS; /* zstd decoder not yet ported */
}

/* Detect compression from the first bytes of a payload.
 * Returns COMP_XZ, COMP_ZSTD, COMP_GZ, COMP_NONE, or negative errno. */
int detect_compression(const void *data, size_t len){
    const uint8_t *p = (const uint8_t *)data;
    if (len < 6) return COMP_NONE;
    /* xz magic: fd 37 7a 58 5a */
    if (p[0]==0xfd && p[1]==0x37 && p[2]==0x7a && p[3]==0x58 && p[4]==0x5a)
        return COMP_XZ;
    /* zstd magic: 28 b5 2f fd (little-endian) */
    if (p[0]==0x28 && p[1]==0xb5 && p[2]==0x2f && p[3]==0xfd)
        return COMP_ZSTD;
    /* gzip magic: 1f 8b */
    if (p[0]==0x1f && p[1]==0x8b)
        return COMP_GZ;
    return COMP_NONE;
}
