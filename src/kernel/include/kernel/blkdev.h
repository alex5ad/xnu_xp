#pragma once
#include <kernel/types.h>

/* Minimal block-device abstraction (M3). Sector size is 512 bytes. */
struct blkdev {
    char name[16];
    uint64_t sectors;
    int (*read)(struct blkdev *b, uint64_t lba, uint32_t count, void *buf);
    int (*write)(struct blkdev *b, uint64_t lba, uint32_t count, const void *buf);
    void *priv;
};

/* Probe for a virtio-blk PCI device. Returns 0 and fills *out on success. */
int virtio_blk_init(struct blkdev *out);
