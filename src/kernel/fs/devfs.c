#include <kernel/fs.h>
#include <kernel/heap.h>
#include <kernel/serial.h>
#include <kernel/proc.h>

extern void *memset(void *dst, int c, size_t n);
#define EAGAIN 11


enum dev_kind { DEV_NULL, DEV_ZERO, DEV_FULL, DEV_CONSOLE };

struct dev_info {
    const char *name;
    enum dev_kind kind;
    uint64_t rdev;      /* makedev(major, minor) == (major << 8) | minor */
    uint32_t mode;
};

static const struct dev_info devs[] = {
    {"null", DEV_NULL, (1ULL << 8) | 3, 0666},
    {"zero", DEV_ZERO, (1ULL << 8) | 5, 0666},
    {"full", DEV_FULL, (1ULL << 8) | 7, 0666},
    {"console", DEV_CONSOLE, (5ULL << 8) | 1, 0666},
    {"tty", DEV_CONSOLE, (5ULL << 8) | 0, 0666},
};

static const struct dev_info *find_dev(const char *rel) {
    if (!rel || rel[0] != '/') return NULL;
    const char *name = rel + 1;
    if (!name[0] || name[0] == '/') return NULL;
    for (size_t i = 0; i < sizeof(devs) / sizeof(devs[0]); i++) {
        const char *a = name, *b = devs[i].name;
        while (*a && *a == *b) { a++; b++; }
        if (*a == *b) return &devs[i];
    }
    return NULL;
}

static int dev_read(struct file *f, void *buf, size_t len, size_t *out) {
    const struct dev_info *d = (const struct dev_info *)f->ino->data;
    switch (d->kind) {
    case DEV_ZERO: {
        unsigned char *p = (unsigned char *)buf;
        for (size_t i = 0; i < len; i++) p[i] = 0;
        *out = len;
        return 0;
    }
    case DEV_NULL:
    case DEV_FULL:
        *out = 0; /* EOF */
        return 0;
    case DEV_CONSOLE: {
        unsigned char *p = (unsigned char *)buf;
        size_t done = 0;
        while (done < len) {
            int c = serial_getc();
            if (c < 0) {
                if (done) break;
                if (f->flags & O_NONBLOCK) return -EAGAIN;
                sched_yield(); /* poll the UART; no RX IRQ wired yet */
                continue;
            }
            p[done++] = (unsigned char)c;
        }
        *out = done;
        return 0;
    }
    }
    return -22; /* -EINVAL */
}

static int dev_write(struct file *f, const void *buf, size_t len, size_t *out) {
    const struct dev_info *d = (const struct dev_info *)f->ino->data;
    switch (d->kind) {
    case DEV_NULL:
    case DEV_ZERO:
        *out = len; /* discarded */
        return 0;
    case DEV_FULL:
        return -28; /* -ENOSPC */
    case DEV_CONSOLE: {
        const char *p = (const char *)buf;
        for (size_t i = 0; i < len; i++) serial_putc(p[i]);
        *out = len;
        return 0;
    }
    }
    return -22; /* -EINVAL */
}

static int64_t dev_llseek(struct file *f, int64_t off, int whence) {
    (void)whence;
    f->pos = (uint64_t)off;
    return off;
}

static int dev_readdir(struct inode *ino, vfs_dentry_cb cb, void *ctx) {
    (void)ino;
    for (size_t i = 0; i < sizeof(devs) / sizeof(devs[0]); i++) {
        if (cb(ctx, devs[i].name, 2000 + i, DT_CHR) != 0) return 0;
    }
    return 0;
}

static const struct inode_ops dev_file_ops = {
    .read = dev_read,
    .write = dev_write,
    .readdir = NULL,
    .truncate = NULL,
    .llseek = dev_llseek,
    .release = NULL,
    .destroy = NULL, /* data points at static table; inode freed by vfs */
};

static const struct inode_ops dev_dir_ops = {
    .read = NULL,
    .write = NULL,
    .readdir = dev_readdir,
    .truncate = NULL,
    .llseek = NULL,
    .release = NULL,
    .destroy = NULL,
};

static struct inode *dev_lookup(struct mount *mnt, const char *rel,
                                int create, uint32_t mode) {
    (void)create; (void)mode;
    if (!rel || !rel[0]) {
        return inode_new(INODE_DIR, 0755, 0, 0, &dev_dir_ops, NULL, mnt, 2000);
    }
    const struct dev_info *d = find_dev(rel);
    if (!d) return NULL;
    return inode_new(INODE_CHRDEV, d->mode, 0, d->rdev, &dev_file_ops,
                     (void *)d, mnt, 0);
}

static int dev_mkdir_ro(struct mount *mnt, const char *rel, uint32_t mode) {
    (void)mnt; (void)rel; (void)mode;
    return -30; /* -EROFS */
}

static int dev_unlink_ro(struct mount *mnt, const char *rel) {
    (void)mnt; (void)rel;
    return -30; /* -EROFS */
}

static int dev_rename_ro(struct mount *mnt, const char *o, const char *n) {
    (void)mnt; (void)o; (void)n;
    return -30; /* -EROFS */
}

static const struct mount_ops dev_mount_ops = {
    .lookup = dev_lookup,
    .mkdir = dev_mkdir_ro,
    .unlink = dev_unlink_ro,
    .rename = dev_rename_ro,
};

/* Fresh console inode for stdio (owned by the returned inode). */
struct inode *devfs_console_inode(void) {
    const struct dev_info *d = NULL;
    for (size_t i = 0; i < sizeof(devs) / sizeof(devs[0]); i++) {
        if (devs[i].kind == DEV_CONSOLE && devs[i].name[0] == 'c') { d = &devs[i]; break; }
    }
    if (!d) return NULL;
    return inode_new(INODE_CHRDEV, d->mode, 0, d->rdev, &dev_file_ops,
                     (void *)d, NULL, 2003);
}

void devfs_mount_init(void) {
    vfs_register_mount("/dev", &dev_mount_ops, NULL, NULL, 0);
}
