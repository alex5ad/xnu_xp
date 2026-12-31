#include <kernel/fs.h>
#include <kernel/proc.h>
#include <kernel/heap.h>
#include <kernel/serial.h>

extern void *memset(void *dst, int c, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memmove(void *dst, const void *src, size_t n);
extern size_t strlen(const char *s);
extern volatile uint64_t g_timer_ticks;

/* Errnos (Linux values). */
#define EPERM   1
#define ENOENT  2
#define EIO     5
#define EBADF   9
#define ENOMEM 12
#define EACCES 13
#define EEXIST 17
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define EMFILE 24
#define ENAMETOOLONG 36

#define MAX_MOUNTS 8

static struct mount mounts[MAX_MOUNTS];
static int n_mounts;
static uint64_t next_ino = 100000;

static int str_eq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static int str_has_prefix(const char *s, const char *prefix, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (s[i] != prefix[i]) return 0;
    }
    return 1;
}

static void copy_str(char *dst, size_t cap, const char *src) {
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

/* ---------------------------------------------------------------- inodes */

struct inode *inode_new(enum inode_kind kind, uint32_t mode, uint64_t size,
                        uint64_t rdev, const struct inode_ops *ops,
                        void *data, struct mount *mnt, uint64_t ino) {
    struct inode *i = (struct inode *)kzalloc(sizeof(*i));
    if (!i) return NULL;
    i->kind = kind;
    i->mode = mode;
    i->size = size;
    i->rdev = rdev;
    i->ops = ops;
    i->data = data;
    i->mnt = mnt;
    i->refs = 1;
    i->ino = ino ? ino : __atomic_fetch_add(&next_ino, 1, __ATOMIC_RELAXED);
    return i;
}

struct inode *inode_incref(struct inode *ino) {
    if (ino) __atomic_fetch_add(&ino->refs, 1, __ATOMIC_RELAXED);
    return ino;
}

void inode_decref(struct inode *ino) {
    if (!ino) return;
    int r = __atomic_sub_fetch(&ino->refs, 1, __ATOMIC_ACQ_REL);
    if (r > 0) return;
    if (ino->ops && ino->ops->destroy) ino->ops->destroy(ino);
    else kfree(ino);
}

static uint32_t kind_type_bits(enum inode_kind k) {
    switch (k) {
    case INODE_DIR: return S_IFDIR;
    case INODE_CHRDEV: return S_IFCHR;
    case INODE_PIPE: return S_IFIFO;
    case INODE_LINK: return S_IFLNK;
    default: return S_IFREG;
    }
}

void vfs_stat_inode(struct inode *ino, struct kstat *st) {
    memset(st, 0, sizeof(*st));
    if (!ino) return;
    st->st_dev = 1;
    st->st_ino = ino->ino;
    st->st_nlink = (ino->kind == INODE_DIR) ? 2 : 1;
    st->st_mode = kind_type_bits(ino->kind) | (ino->mode & 07777u);
    st->st_uid = 0;
    st->st_gid = 0;
    st->st_rdev = ino->rdev;
    st->st_size = (ino->kind == INODE_DIR) ? 4096 : ino->size;
    st->st_blksize = 4096;
    st->st_blocks = (st->st_size + 511) / 512;
    uint64_t sec = g_timer_ticks / 100;
    st->st_atime = (int64_t)sec;
    st->st_mtime = (int64_t)sec;
    st->st_ctime = (int64_t)sec;
}

/* ---------------------------------------------------------------- mounts */

struct mount *vfs_register_mount(const char *mp, const struct mount_ops *ops,
                                 struct inode *root, void *data, int writable) {
    if (n_mounts >= MAX_MOUNTS) return NULL;
    struct mount *m = &mounts[n_mounts++];
    memset(m, 0, sizeof(*m));
    copy_str(m->mp, sizeof(m->mp), mp);
    m->ops = ops;
    m->root = root;
    m->data = data;
    m->writable = writable;
    if (root) root->mnt = m;
    return m;
}

/* Longest-prefix match. Sets *rel_out to "" (mount root) or "/rest". */
struct mount *vfs_find_mount(const char *abspath, const char **rel_out) {
    struct mount *best = NULL;
    size_t best_len = 0;
    for (int i = 0; i < n_mounts; i++) {
        struct mount *m = &mounts[i];
        size_t ml = strlen(m->mp);
        int match;
        if (ml == 1 && m->mp[0] == '/') {
            match = (abspath[0] == '/');
        } else {
            match = (str_has_prefix(abspath, m->mp, ml) &&
                     (abspath[ml] == 0 || abspath[ml] == '/'));
        }
        if (match && ml >= best_len) {
            best = m;
            best_len = ml;
        }
    }
    if (!best) return NULL;
    if (best_len == 1 && best->mp[0] == '/') *rel_out = abspath;
    else if (abspath[best_len] == 0) *rel_out = "";
    else *rel_out = abspath + best_len;
    return best;
}

/* ------------------------------------------------------------ path utils */

/* Lexically normalize (cwd, path) into an absolute path in `out`. */
int vfs_normalize(const char *cwd, const char *path, char *out, size_t cap) {
    char joined[VFS_PATH_MAX * 2];
    size_t jn = 0;
    const char *base = (path[0] == '/') ? "" : (cwd && cwd[0] ? cwd : "/");
    for (const char *s = base; *s; s++) {
        if (jn + 1 >= sizeof(joined)) return -ENAMETOOLONG;
        joined[jn++] = *s;
    }
    if (jn > 0 && joined[jn - 1] != '/' && path[0] != '/' && base[0]) {
        if (jn + 1 >= sizeof(joined)) return -ENAMETOOLONG;
        joined[jn++] = '/';
    }
    for (const char *s = path; *s; s++) {
        if (jn + 1 >= sizeof(joined)) return -ENAMETOOLONG;
        joined[jn++] = *s;
    }
    joined[jn] = 0;
    if (joined[0] != '/') {
        if (jn + 2 >= sizeof(joined)) return -ENAMETOOLONG;
        memmove(joined + 1, joined, jn + 1);
        joined[0] = '/';
        jn++;
    }

    char comps[32][64];
    int nc = 0;
    size_t i = 0;
    while (joined[i]) {
        while (joined[i] == '/') i++;
        if (!joined[i]) break;
        size_t start = i;
        while (joined[i] && joined[i] != '/') i++;
        size_t len = i - start;
        if (len == 1 && joined[start] == '.') continue;
        if (len == 2 && joined[start] == '.' && joined[start + 1] == '.') {
            if (nc > 0) nc--;
            continue;
        }
        if (nc >= 32 || len >= sizeof(comps[0])) return -ENAMETOOLONG;
        memcpy(comps[nc], joined + start, len);
        comps[nc][len] = 0;
        nc++;
    }
    size_t o = 0;
    if (nc == 0) {
        if (cap < 2) return -ENAMETOOLONG;
        out[0] = '/';
        out[1] = 0;
        return 0;
    }
    for (int c = 0; c < nc; c++) {
        size_t l = strlen(comps[c]);
        if (o + 1 + l + 1 > cap) return -ENAMETOOLONG;
        out[o++] = '/';
        memcpy(out + o, comps[c], l);
        o += l;
    }
    out[o] = 0;
    return 0;
}

/* "/a/b/c" -> "/a/b"; "/a" -> "/"; "/" -> "/". */
static int path_parent(const char *abspath, char *parent, size_t cap) {
    size_t n = strlen(abspath);
    if (n <= 1) {
        if (cap < 2) return -ENAMETOOLONG;
        parent[0] = '/';
        parent[1] = 0;
        return 0;
    }
    size_t last = n;
    while (last > 0 && abspath[last - 1] != '/') last--;
    /* last is now just past the final '/', or 0 for a relative path. */
    size_t plen = (last <= 1) ? 1 : last - 1;
    if (plen >= cap) return -ENAMETOOLONG;
    if (plen == 1) {
        parent[0] = '/';
        parent[1] = 0;
        return 0;
    }
    memcpy(parent, abspath, plen);
    parent[plen] = 0;
    return 0;
}

static const char *path_basename(const char *abspath) {
    const char *s = abspath;
    for (const char *p = abspath; *p; p++) if (*p == '/') s = p + 1;
    return s;
}

/* ------------------------------------------------------------- fd table */

struct file *file_incref(struct file *f) {
    if (f) __atomic_fetch_add(&f->refs, 1, __ATOMIC_RELAXED);
    return f;
}

void file_decref(struct file *f) {
    if (!f) return;
    int r = __atomic_sub_fetch(&f->refs, 1, __ATOMIC_ACQ_REL);
    if (r > 0) return;
    if (f->ino && f->ino->ops && f->ino->ops->release) f->ino->ops->release(f);
    if (f->ino) inode_decref(f->ino);
    kfree(f);
}

struct file *fd_get(struct task *t, int fd) {
    if (!t || !t->fdtab || fd < 0 || fd >= MAX_FD) return NULL;
    return t->fdtab[fd];
}

int fd_alloc(struct task *t, struct file *f) {
    if (!t || !t->fdtab || !f) return -EBADF;
    for (int i = 0; i < MAX_FD; i++) {
        if (!t->fdtab[i]) {
            t->fdtab[i] = f;
            return i;
        }
    }
    return -EMFILE;
}

int fd_close(struct task *t, int fd) {
    if (!t || !t->fdtab || fd < 0 || fd >= MAX_FD || !t->fdtab[fd]) return -EBADF;
    struct file *f = t->fdtab[fd];
    t->fdtab[fd] = NULL;
    file_decref(f);
    return 0;
}

int fd_dup(struct task *t, int oldfd, int minfd) {
    struct file *f = fd_get(t, oldfd);
    if (!f) return -EBADF;
    if (minfd < 0) minfd = 0;
    for (int i = minfd; i < MAX_FD; i++) {
        if (!t->fdtab[i]) {
            t->fdtab[i] = file_incref(f);
            return i;
        }
    }
    return -EMFILE;
}

int fd_dup2(struct task *t, int oldfd, int newfd) {
    struct file *f = fd_get(t, oldfd);
    if (!f || !t->fdtab) return -EBADF;
    if (newfd < 0 || newfd >= MAX_FD) return -EBADF;
    if (oldfd == newfd) return newfd;
    if (t->fdtab[newfd]) fd_close(t, newfd);
    t->fdtab[newfd] = file_incref(f);
    return newfd;
}

void fdtab_copy(struct task *dst, struct task *src) {
    if (!dst || !src) return;
    dst->fdtab = (struct file **)kzalloc(sizeof(struct file *) * MAX_FD);
    dst->fdtab_refs = NULL;
    if (!dst->fdtab || !src->fdtab) {
        size_t n = strlen(src->cwd);
        if (n >= sizeof(dst->cwd)) n = sizeof(dst->cwd) - 1;
        memcpy(dst->cwd, src->cwd, n);
        dst->cwd[n] = 0;
        return;
    }
    for (int i = 0; i < MAX_FD; i++)
        dst->fdtab[i] = src->fdtab[i] ? file_incref(src->fdtab[i]) : NULL;
    size_t n = strlen(src->cwd);
    if (n >= sizeof(dst->cwd)) n = sizeof(dst->cwd) - 1;
    memcpy(dst->cwd, src->cwd, n);
    dst->cwd[n] = 0;
}

/* CLONE_FILES: threads share one fd table (fds opened by any thread are
 * visible to all). Lifetime is refcounted like the shared mm: the table
 * is closed and freed by the last sharer to exit. */
int fdtab_share(struct task *dst, struct task *src) {
    if (!dst || !src || !src->fdtab) return -22;
    if (src->fdtab_refs) {
        __atomic_add_fetch(src->fdtab_refs, 1, __ATOMIC_SEQ_CST);
        dst->fdtab_refs = src->fdtab_refs;
    } else {
        uint32_t *refs = (uint32_t *)kmalloc(sizeof(uint32_t));
        if (!refs) return -12;
        *refs = 2;
        src->fdtab_refs = refs;
        dst->fdtab_refs = refs;
    }
    dst->fdtab = src->fdtab;
    size_t n = strlen(src->cwd);
    if (n >= sizeof(dst->cwd)) n = sizeof(dst->cwd) - 1;
    memcpy(dst->cwd, src->cwd, n);
    dst->cwd[n] = 0;
    return 0;
}

void fdtab_close_all(struct task *t) {
    if (!t || !t->fdtab) return;
    /* Shared table: only the last remaining sharer closes it. (Reaping
     * drops the refcount; see task_reap.) */
    if (t->fdtab_refs && __atomic_load_n(t->fdtab_refs, __ATOMIC_SEQ_CST) > 1)
        return;
    for (int i = 0; i < MAX_FD; i++) {
        if (t->fdtab[i]) {
            struct file *f = t->fdtab[i];
            t->fdtab[i] = NULL;
            file_decref(f);
        }
    }
    kfree(t->fdtab);
    t->fdtab = NULL;
}

const char *task_cwd(struct task *t) {
    if (!t || !t->cwd[0]) return "/";
    return t->cwd;
}

int task_set_cwd(struct task *t, const char *abspath) {
    if (!t) return -EINVAL;
    size_t n = strlen(abspath);
    if (n >= sizeof(t->cwd)) return -ENAMETOOLONG;
    memcpy(t->cwd, abspath, n + 1);
    return 0;
}

/* Build a fresh open description for the serial console. */
static struct file *console_file(int flags) {
    struct inode *ino = devfs_console_inode();
    if (!ino) return NULL;
    struct file *f = (struct file *)kzalloc(sizeof(*f));
    if (!f) { inode_decref(ino); return NULL; }
    f->ino = ino;
    f->flags = flags;
    f->refs = 1;
    copy_str(f->path, sizeof(f->path), "/dev/console");
    return f;
}

void vfs_task_init(struct task *t) {
    if (!t) return;
    t->fdtab = (struct file **)kzalloc(sizeof(struct file *) * MAX_FD);
    t->fdtab_refs = NULL;
    if (!t->fdtab) return;
    t->cwd[0] = '/';
    t->cwd[1] = 0;
    t->fdtab[0] = console_file(O_RDONLY);
    t->fdtab[1] = console_file(O_WRONLY);
    t->fdtab[2] = console_file(O_WRONLY);
}

/* ---------------------------------------------------------------- lookup */

/*
 * Resolve (dirfd, path) to an inode. On failure returns NULL and sets
 * *err_out. abspath_out (if given) always receives the normalized path.
 */
struct inode *vfs_lookup_ex(struct task *t, int dirfd, const char *path,
                            int create, uint32_t mode, char *abspath_out,
                            size_t abspath_cap, struct mount **mnt_out,
                            char *rel_out, size_t rel_cap, int follow) {
    char base[VFS_PATH_MAX];
    base[0] = 0;
    if (!path || !path[0]) return NULL;
    if (path[0] != '/') {
        if (dirfd >= 0) {
            struct file *df = fd_get(t, dirfd);
            if (!df || !df->ino || df->ino->kind != INODE_DIR) return NULL;
            copy_str(base, sizeof(base), df->path);
        } else {
            copy_str(base, sizeof(base), task_cwd(t));
        }
    }
    char cur[VFS_PATH_MAX];
    if (vfs_normalize(base[0] ? base : "/", path, cur, sizeof(cur)) != 0)
        return NULL;

    for (int hop = 0; hop < 9; hop++) {
        const char *rel = NULL;
        struct mount *mnt = vfs_find_mount(cur, &rel);
        if (!mnt || !mnt->ops || !mnt->ops->lookup) return NULL;
        if (create && hop == 0 && !mnt->writable) return NULL;
        struct inode *ino = mnt->ops->lookup(mnt, rel,
                                             (create && hop == 0), mode);
        if (!ino) {
            if (abspath_out) copy_str(abspath_out, abspath_cap, cur);
            return NULL;
        }
        if (follow && ino->kind == INODE_LINK && ino->linkname) {
            /* Copy the target before releasing the link inode. */
            char target[VFS_PATH_MAX];
            copy_str(target, sizeof(target), ino->linkname);
            inode_decref(ino);
            char joined[VFS_PATH_MAX * 2];
            size_t jn = 0;
            if (target[0] != '/') {
                char parent[VFS_PATH_MAX];
                if (path_parent(cur, parent, sizeof(parent)) != 0) return NULL;
                for (size_t i = 0; parent[i]; i++) {
                    if (jn + 1 >= sizeof(joined)) return NULL;
                    joined[jn++] = parent[i];
                }
                if (jn == 0 || joined[jn - 1] != '/') {
                    if (jn + 1 >= sizeof(joined)) return NULL;
                    joined[jn++] = '/';
                }
            }
            for (size_t i = 0; target[i]; i++) {
                if (jn + 1 >= sizeof(joined)) return NULL;
                joined[jn++] = target[i];
            }
            joined[jn] = 0;
            char next[VFS_PATH_MAX];
            if (vfs_normalize("/", joined, next, sizeof(next)) != 0)
                return NULL;
            copy_str(cur, sizeof(cur), next);
            continue;
        }
        if (abspath_out) copy_str(abspath_out, abspath_cap, cur);
        if (mnt_out) *mnt_out = mnt;
        if (rel_out && rel_cap) copy_str(rel_out, rel_cap, rel);
        return ino;
    }
    return NULL; /* ELOOP (reported as ENOENT by callers) */
}

struct inode *vfs_lookup(struct task *t, int dirfd, const char *path,
                         int create, uint32_t mode, char *abspath_out,
                         size_t abspath_cap, struct mount **mnt_out,
                         char *rel_out, size_t rel_cap) {
    return vfs_lookup_ex(t, dirfd, path, create, mode, abspath_out,
                         abspath_cap, mnt_out, rel_out, rel_cap, 1);
}

struct file *vfs_open(struct task *t, int dirfd, const char *path,
                      int flags, uint32_t mode, int *err_out) {
    char abspath[VFS_PATH_MAX];
    abspath[0] = 0;
    struct inode *ino = vfs_lookup_ex(t, dirfd, path, (flags & O_CREAT) != 0,
                                      mode, abspath, sizeof(abspath), NULL,
                                      NULL, 0, !(flags & O_NOFOLLOW));
    if (!ino) {
        int err = -ENOENT;
        if (flags & O_CREAT) {
            const char *rel = NULL;
            struct mount *m = abspath[0] ? vfs_find_mount(abspath, &rel) : NULL;
            if (m && !m->writable) err = -30; /* -EROFS */
        }
        if (err_out) *err_out = err;
        return NULL;
    }
    if ((flags & O_DIRECTORY) && ino->kind != INODE_DIR) {
        inode_decref(ino);
        if (err_out) *err_out = -ENOTDIR;
        return NULL;
    }
    int acc = flags & O_ACCMODE;
    if ((acc == O_RDWR || acc == O_WRONLY) && !(ino->mode & 0200u)) {
        inode_decref(ino);
        if (err_out) *err_out = -EACCES;
        return NULL;
    }
    if ((acc == O_RDONLY || acc == O_RDWR) && !(ino->mode & 0400u)) {
        inode_decref(ino);
        if (err_out) *err_out = -EACCES;
        return NULL;
    }
    if ((flags & O_TRUNC) && acc != O_RDONLY) {
        if (ino->ops && ino->ops->truncate) {
            int tr = ino->ops->truncate(ino, 0);
            if (tr < 0) {
                inode_decref(ino);
                if (err_out) *err_out = tr;
                return NULL;
            }
        }
    }
    struct file *f = (struct file *)kzalloc(sizeof(*f));
    if (!f) {
        inode_decref(ino);
        if (err_out) *err_out = -ENOMEM;
        return NULL;
    }
    f->ino = ino;
    f->pos = 0;
    f->flags = flags & ~(O_CREAT | O_EXCL | O_TRUNC | O_DIRECTORY);
    f->refs = 1;
    copy_str(f->path, sizeof(f->path), abspath);
    return f;
}

/* ------------------------------------------------------------------- I/O */

int vfs_read(struct file *f, void *buf, size_t len, size_t *out) {
    if (!f || !f->ino) return -EBADF;
    if ((f->flags & O_ACCMODE) == O_WRONLY) return -EBADF;
    if (f->ino->kind == INODE_DIR) return -EISDIR;
    if (!f->ino->ops || !f->ino->ops->read) return -EINVAL;
    *out = 0;
    return f->ino->ops->read(f, buf, len, out);
}

int vfs_write(struct file *f, const void *buf, size_t len, size_t *out) {
    if (!f || !f->ino) return -EBADF;
    if ((f->flags & O_ACCMODE) == O_RDONLY) return -EBADF;
    if (f->ino->kind == INODE_DIR) return -EISDIR;
    if (!f->ino->ops || !f->ino->ops->write) return -EINVAL;
    if (f->flags & O_APPEND) f->pos = f->ino->size;
    *out = 0;
    return f->ino->ops->write(f, buf, len, out);
}

int vfs_readdir(struct task *t, struct file *f, vfs_dentry_cb cb, void *ctx) {
    (void)t;
    if (!f || !f->ino) return -EBADF;
    if (f->ino->kind != INODE_DIR) return -ENOTDIR;
    if (!f->ino->ops || !f->ino->ops->readdir) return -EINVAL;
    /* Yield mountpoints that are direct children of this directory first,
     * so listing "/" shows "dev", "proc", "tmp". */
    for (int i = 0; i < n_mounts; i++) {
        struct mount *m = &mounts[i];
        if (str_eq(m->mp, "/")) continue;
        char parent[VFS_PATH_MAX];
        if (path_parent(m->mp, parent, sizeof(parent)) != 0) continue;
        if (!str_eq(parent, f->path)) continue;
        uint64_t ino = m->root ? m->root->ino : 0;
        if (cb(ctx, path_basename(m->mp), ino, DT_DIR) != 0) return 0;
    }
    return f->ino->ops->readdir(f->ino, cb, ctx);
}

/* --------------------------------------------------------------- vfs init */

void vfs_init(void) {
    n_mounts = 0;
    initramfs_mount_init();
    devfs_mount_init();
    procfs_mount_init();
    ramfs_mount_register();
    shmfs_mount_register(); /* /dev/shm: page-backed POSIX shared memory */
    fatfs_mount_init(); /* virtio-blk + GPT/superfloppy FAT32 at /fat */
    serial_write("[vfs] mounts:");
    for (int i = 0; i < n_mounts; i++) {
        serial_write(" ");
        serial_write(mounts[i].mp);
        serial_write(mounts[i].writable ? "(rw)" : "(ro)");
    }
    serial_write("\n");
}
