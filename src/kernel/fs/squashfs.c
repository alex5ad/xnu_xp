#include <kernel/fs.h>
#include <kernel/blkdev.h>
#include <kernel/heap.h>
#include <kernel/serial.h>
#include <kernel/decompress.h>

extern void *memset(void *dst, int c, size_t n);

#define SQUASHFS_MAGIC 0x73717368 /* "hsqs" little-endian */

int squashfs_detect(const void *data, size_t len){
    if (len < 4) return 0;
    const uint8_t *p = (const uint8_t *)data;
    uint32_t magic = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                     ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return magic == SQUASHFS_MAGIC;
}

static int squashfs_read(struct file *f, void *buf, size_t len, size_t *out){
    (void)f;(void)buf;(void)len;(void)out;
    return -ENOSYS; /* SquashFS reader not yet ported */
}

static int squashfs_readdir(struct inode *ino, vfs_dentry_cb cb, void *ctx){
    (void)ino;(void)cb;(void)ctx;
    return -ENOSYS;
}

static const struct inode_ops squashfs_ops = {
    .read = squashfs_read,
    .write = NULL,
    .readdir = squashfs_readdir,
    .truncate = NULL,
    .llseek = NULL,
    .release = NULL,
    .destroy = NULL,
};

int squashfs_probe_and_mount(struct blkdev *blk, uint64_t part_lba){
    (void)blk;(void)part_lba;
    (void)&squashfs_ops; /* placeholder for future inode ops registration */
    serial_write("[squashfs] reader not yet implemented\n");
    return -ENOSYS;
}
