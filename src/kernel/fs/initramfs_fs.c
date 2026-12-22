#include <kernel/fs.h>
#include <kernel/initramfs.h>
#include <kernel/heap.h>

extern size_t strlen(const char *s);
extern void *memcpy(void *dst, const void *src, size_t n);

#define EINVAL 22
#define ENOTDIR 20

struct ir_file {
    const uint8_t *data;
    uint64_t size;
};

static int str_eq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static size_t str_len(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

static int has_prefix(const char *s, const char *prefix) {
    while (*prefix) {
        if (*s != *prefix) return 0;
        s++; prefix++;
    }
    return 1;
}

static uint64_t path_hash(const char *s) {
    uint64_t h = 5381;
    while (*s) { h = h * 33 + (unsigned char)*s; s++; }
    return h;
}

/* Is `rel` a directory implied by some entry name under it? rel like "/bin". */
static int ir_is_dir(const char *rel) {
    if (str_eq(rel, "/") || rel[0] == 0) return 1;
    int count = initramfs_count();
    char name[32];
    for (int i = 0; i < count; i++) {
        if (!initramfs_get(i, name, sizeof(name), NULL, NULL)) continue;
        size_t rl = str_len(rel);
        /* entry "/bin/abi_test" implies dir "/bin" */
        if (has_prefix(name, rel) && name[rl] == '/') return 1;
    }
    return 0;
}

static int ir_read(struct file *f, void *buf, size_t len, size_t *out) {
    struct ir_file *d = (struct ir_file *)f->ino->data;
    if (!d || f->pos >= d->size) { *out = 0; return 0; }
    uint64_t avail = d->size - f->pos;
    if (len > avail) len = (size_t)avail;
    memcpy(buf, d->data + f->pos, len);
    f->pos += len;
    *out = len;
    return 0;
}

static int ir_write(struct file *f, const void *buf, size_t len, size_t *out) {
    (void)f; (void)buf; (void)len; (void)out;
    return -30; /* -EROFS */
}

static int ir_truncate(struct inode *ino, uint64_t size) {
    (void)ino; (void)size;
    return -30; /* -EROFS */
}

static void ir_destroy(struct inode *ino) {
    kfree(ino->data);
    kfree(ino);
}

/* Yield direct children of directory `dir` (rel form, "/" or "/bin"). */
static int ir_readdir(struct inode *ino, vfs_dentry_cb cb, void *ctx) {
    const char *dir = (const char *)ino->data; /* owned copy of dir path */
    size_t dl = str_len(dir);
    int dir_is_root = (dl == 1 && dir[0] == '/');
    int count = initramfs_count();
    char name[32];
    /* Track already-yielded implicit dir names to avoid duplicates. */
    char seen[16][32];
    int nseen = 0;
    for (int i = 0; i < count; i++) {
        const uint8_t *data = NULL;
        size_t size = 0;
        if (!initramfs_get(i, name, sizeof(name), &data, &size)) continue;
        const char *child = NULL;
        int is_dir_child = 0;
        if (dir_is_root) {
            /* "/init" -> child "init"; "/bin/x" -> implicit dir "bin". */
            if (name[0] != '/') continue;
            const char *rest = name + 1;
            if (!rest[0]) continue;
            const char *slash = rest;
            while (*slash && *slash != '/') slash++;
            if (*slash == '/') is_dir_child = 1;
            child = rest;
        } else {
            if (!has_prefix(name, dir)) continue;
            if (name[dl] != '/') continue;
            child = name + dl + 1;
            const char *slash = child;
            while (*slash && *slash != '/') slash++;
            if (*slash == '/') is_dir_child = 1;
        }
        /* Extract the first component of `child`. */
        char comp[32];
        size_t cl = 0;
        while (child[cl] && child[cl] != '/' && cl + 1 < sizeof(comp)) {
            comp[cl] = child[cl];
            cl++;
        }
        comp[cl] = 0;
        if (!comp[0]) continue;
        int dup = 0;
        for (int s = 0; s < nseen; s++) if (str_eq(seen[s], comp)) { dup = 1; break; }
        if (dup) continue;
        if (nseen < 16) {
            size_t l = str_len(comp);
            memcpy(seen[nseen], comp, l + 1);
            nseen++;
        }
        uint64_t cino = is_dir_child ? (9000 + path_hash(comp) % 1000)
                                     : (uint64_t)(100 + i);
        if (cb(ctx, comp, cino, is_dir_child ? DT_DIR : DT_REG) != 0) return 0;
    }
    return 0;
}

static const struct inode_ops ir_file_ops = {
    .read = ir_read,
    .write = ir_write,
    .readdir = NULL,
    .truncate = ir_truncate,
    .llseek = NULL,
    .release = NULL,
    .destroy = ir_destroy,
};

static const struct inode_ops ir_dir_ops = {
    .read = NULL,
    .write = ir_write,
    .readdir = ir_readdir,
    .truncate = ir_truncate,
    .llseek = NULL,
    .release = NULL,
    .destroy = ir_destroy,
};

static char *dup_str(const char *s) {
    size_t n = str_len(s);
    char *d = (char *)kmalloc(n + 1);
    if (!d) return NULL;
    memcpy(d, s, n + 1);
    return d;
}

static struct inode *ir_lookup(struct mount *mnt, const char *rel,
                               int create, uint32_t mode) {
    (void)create; (void)mode;
    if (!rel || !rel[0] || str_eq(rel, "/")) {
        char *dir = dup_str("/");
        if (!dir) return NULL;
        return inode_new(INODE_DIR, 0755, 0, 0, &ir_dir_ops, dir, mnt, 1);
    }
    const uint8_t *data = NULL;
    size_t size = 0;
    if (initramfs_lookup(rel, &data, &size)) {
        struct ir_file *d = (struct ir_file *)kmalloc(sizeof(*d));
        if (!d) return NULL;
        d->data = data;
        d->size = size;
        /* Executables under /bin get +x so they look runnable in listings. */
        uint32_t m = 0444;
        if (has_prefix(rel, "/bin/")) m = 0555;
        return inode_new(INODE_FILE, m, size, 0, &ir_file_ops, d, mnt, 0);
    }
    if (ir_is_dir(rel)) {
        char *dir = dup_str(rel);
        if (!dir) return NULL;
        return inode_new(INODE_DIR, 0755, 0, 0, &ir_dir_ops, dir, mnt,
                         9000 + path_hash(rel) % 1000);
    }
    return NULL;
}

static int ir_mkdir(struct mount *mnt, const char *rel, uint32_t mode) {
    (void)mnt; (void)rel; (void)mode;
    return -30; /* -EROFS */
}

static int ir_unlink(struct mount *mnt, const char *rel) {
    (void)mnt; (void)rel;
    return -30; /* -EROFS */
}

static int ir_rename(struct mount *mnt, const char *o, const char *n) {
    (void)mnt; (void)o; (void)n;
    return -30; /* -EROFS */
}

static const struct mount_ops ir_mount_ops = {
    .lookup = ir_lookup,
    .mkdir = ir_mkdir,
    .unlink = ir_unlink,
    .rename = ir_rename,
};

void initramfs_mount_init(void) {
    vfs_register_mount("/", &ir_mount_ops, NULL, NULL, 0);
}
