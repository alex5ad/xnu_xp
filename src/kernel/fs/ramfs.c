#include <kernel/fs.h>
#include <kernel/heap.h>
#include <kernel/spinlock.h>

extern void *memset(void *dst, int c, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);
extern size_t strlen(const char *s);

#define ENOENT 2
#define ENOMEM 12
#define EEXIST 17
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define ENOTEMPTY 39
#define ENAMETOOLONG 36
#define EPERM 1

struct ram_node {
    char name[48];
    struct inode *ino;
    struct ram_node *parent;
    struct ram_node *child;   /* first child (dirs) */
    struct ram_node *sib;     /* next sibling */
    char *buf;                /* file contents (files only) */
    uint64_t cap;             /* allocated capacity of buf */
    int deleted;
};

static spinlock_t ram_lock = SPINLOCK_INIT;
static uint64_t ram_next_ino = 4000;

static void copy_name(char *dst, size_t cap, const char *src, size_t len) {
    if (len >= cap) len = cap - 1;
    memcpy(dst, src, len);
    dst[len] = 0;
}

static struct ram_node *find_child(struct ram_node *dir, const char *name,
                                   size_t namelen) {
    for (struct ram_node *c = dir->child; c; c = c->sib) {
        if (strlen(c->name) == namelen) {
            int eq = 1;
            for (size_t i = 0; i < namelen; i++)
                if (c->name[i] != name[i]) { eq = 0; break; }
            if (eq) return c;
        }
    }
    return NULL;
}

static void attach(struct ram_node *parent, struct ram_node *node) {
    node->parent = parent;
    node->sib = parent->child;
    parent->child = node;
}

static void detach(struct ram_node *node) {
    struct ram_node *p = node->parent;
    if (!p) return;
    if (p->child == node) {
        p->child = node->sib;
    } else {
        for (struct ram_node *c = p->child; c; c = c->sib) {
            if (c->sib == node) { c->sib = node->sib; break; }
        }
    }
    node->parent = NULL;
    node->sib = NULL;
}

/* Extract next path component. Returns pointer past it, or NULL at end.
 * Sets *clen. Skips leading slashes. */
static const char *next_comp(const char *p, size_t *clen) {
    while (*p == '/') p++;
    if (!*p) return NULL;
    const char *s = p;
    while (*p && *p != '/') p++;
    *clen = (size_t)(p - s);
    return s;
}

static struct ram_node *new_node(struct mount *mnt, struct ram_node *parent,
                                 const char *name, size_t namelen,
                                 enum inode_kind kind, uint32_t mode) {
    struct ram_node *node = (struct ram_node *)kzalloc(sizeof(*node));
    if (!node) return NULL;
    const struct inode_ops *ops = NULL;
    /* ops assigned after node exists via forward decls below */
    extern const struct inode_ops ram_file_ops;
    extern const struct inode_ops ram_dir_ops;
    ops = (kind == INODE_DIR) ? &ram_dir_ops : &ram_file_ops;
    copy_name(node->name, sizeof(node->name), name, namelen);
    struct inode *ino = inode_new(kind, mode, 0, 0, ops, node, mnt,
                                  __atomic_fetch_add(&ram_next_ino, 1,
                                                     __ATOMIC_RELAXED));
    if (!ino) { kfree(node); return NULL; }
    node->ino = ino;
    if (parent) attach(parent, node);
    return node;
}

static int ram_read(struct file *f, void *buf, size_t len, size_t *out) {
    struct ram_node *node = (struct ram_node *)f->ino->data;
    if (!node || f->pos >= f->ino->size) { *out = 0; return 0; }
    uint64_t avail = f->ino->size - f->pos;
    if (len > avail) len = (size_t)avail;
    memcpy(buf, node->buf + f->pos, len);
    f->pos += len;
    *out = len;
    return 0;
}

static int ram_ensure_cap(struct ram_node *node, uint64_t need) {
    if (need <= node->cap) return 0;
    uint64_t ncap = node->cap ? node->cap : 64;
    while (ncap < need) ncap *= 2;
    char *nb = (char *)kmalloc((size_t)ncap);
    if (!nb) return -ENOMEM;
    if (node->buf && node->ino->size) memcpy(nb, node->buf, (size_t)node->ino->size);
    if (ncap > node->ino->size)
        memset(nb + node->ino->size, 0, (size_t)(ncap - node->ino->size));
    kfree(node->buf);
    node->buf = nb;
    node->cap = ncap;
    return 0;
}

static int ram_write(struct file *f, const void *buf, size_t len, size_t *out) {
    struct ram_node *node = (struct ram_node *)f->ino->data;
    if (!node) return -22; /* -EINVAL */
    uint64_t flags = spin_lock_irqsave(&ram_lock);
    uint64_t end = f->pos + len;
    int rc = ram_ensure_cap(node, end);
    if (rc == 0) {
        if (end > f->ino->size)
            memset(node->buf + f->ino->size, 0,
                   (size_t)(end - f->ino->size));
        memcpy(node->buf + f->pos, buf, len);
        if (end > f->ino->size) f->ino->size = end;
        f->pos = end;
        *out = len;
        rc = 0;
    }
    spin_unlock_irqrestore(&ram_lock, flags);
    return rc;
}

static int ram_truncate(struct inode *ino, uint64_t size) {
    struct ram_node *node = (struct ram_node *)ino->data;
    if (!node) return -22;
    uint64_t flags = spin_lock_irqsave(&ram_lock);
    int rc = 0;
    if (size > ino->size) {
        rc = ram_ensure_cap(node, size);
        if (rc == 0) {
            memset(node->buf + ino->size, 0, (size_t)(size - ino->size));
            ino->size = size;
        }
    } else {
        ino->size = size;
        if (node->buf && size < node->cap)
            memset(node->buf + size, 0, (size_t)(node->cap - size));
    }
    spin_unlock_irqrestore(&ram_lock, flags);
    return rc;
}

static int ram_readdir(struct inode *ino, vfs_dentry_cb cb, void *ctx) {
    struct ram_node *node = (struct ram_node *)ino->data;
    if (!node) return 0;
    for (struct ram_node *c = node->child; c; c = c->sib) {
        uint8_t t = DT_REG;
        if (c->ino && c->ino->kind == INODE_DIR) t = DT_DIR;
        else if (c->ino && c->ino->kind == INODE_LINK) t = DT_LNK;
        uint64_t cin = c->ino ? c->ino->ino : 0;
        if (cb(ctx, c->name, cin, t) != 0) return 0;
    }
    return 0;
}

static void ram_destroy(struct inode *ino) {
    struct ram_node *node = (struct ram_node *)ino->data;
    if (node && node->deleted) {
        kfree(node->buf);
        kfree(node);
        kfree(ino);
    }
    /* Linked nodes persist with refs==0 until unlinked. */
}

const struct inode_ops ram_file_ops = {
    .read = ram_read,
    .write = ram_write,
    .readdir = NULL,
    .truncate = ram_truncate,
    .llseek = NULL,
    .release = NULL,
    .destroy = ram_destroy,
};

const struct inode_ops ram_dir_ops = {
    .read = NULL,
    .write = NULL,
    .readdir = ram_readdir,
    .truncate = NULL,
    .llseek = NULL,
    .release = NULL,
    .destroy = ram_destroy,
};

/* Walk `rel` from root. If create_last, the final component may be created
 * as a file. Returns node or NULL. */
static struct ram_node *ram_walk(struct mount *mnt, const char *rel,
                                 int create_last, uint32_t mode) {
    struct ram_node *root = (struct ram_node *)mnt->data;
    if (!root) return NULL;
    struct ram_node *cur = root;
    const char *p = rel;
    size_t clen = 0;
    const char *comp = next_comp(p, &clen);
    if (!comp) return root;
    /* Pre-scan: find whether more components follow the first. */
    for (;;) {
        const char *rest = comp + clen;
        size_t nlen = 0;
        const char *ncomp = next_comp(rest, &nlen);
        struct ram_node *child = find_child(cur, comp, clen);
        if (!child) {
            if (create_last && !ncomp) {
                if (clen >= 48) return NULL;
                return new_node(mnt, cur, comp, clen, INODE_FILE,
                                mode ? (mode & 0777u) : 0644);
            }
            return NULL;
        }
        if (!ncomp) return child;
        if (!child->ino || child->ino->kind != INODE_DIR) return NULL;
        cur = child;
        comp = ncomp;
        clen = nlen;
    }
}

static struct inode *ram_lookup(struct mount *mnt, const char *rel,
                                int create, uint32_t mode) {
    uint64_t flags = spin_lock_irqsave(&ram_lock);
    struct ram_node *node = ram_walk(mnt, rel, create, mode);
    struct inode *ino = node ? inode_incref(node->ino) : NULL;
    spin_unlock_irqrestore(&ram_lock, flags);
    return ino;
}

/* Resolve parent node + basename for mkdir/unlink/rename. */
static int ram_parent_of(struct mount *mnt, const char *rel,
                         struct ram_node **parent_out, char *name,
                         size_t namecap, size_t *namelen_out) {
    struct ram_node *root = (struct ram_node *)mnt->data;
    if (!root) return -ENOENT;
    /* Find last component. */
    const char *last = NULL;
    size_t lastlen = 0;
    const char *p = rel;
    size_t clen = 0;
    const char *comp;
    struct ram_node *cur = root;
    while ((comp = next_comp(p, &clen)) != NULL) {
        last = comp;
        lastlen = clen;
        p = comp + clen;
        const char *peek = p;
        size_t plen = 0;
        const char *ncomp = next_comp(peek, &plen);
        if (!ncomp) break;
        struct ram_node *child = find_child(cur, comp, clen);
        if (!child || !child->ino || child->ino->kind != INODE_DIR)
            return -ENOTDIR;
        cur = child;
        p = comp + clen;
    }
    if (!last) return -ENOENT;
    if (lastlen >= namecap) return -ENAMETOOLONG;
    memcpy(name, last, lastlen);
    name[lastlen] = 0;
    if (namelen_out) *namelen_out = lastlen;
    *parent_out = cur;
    return 0;
}

static int ram_mkdir(struct mount *mnt, const char *rel, uint32_t mode) {
    uint64_t flags = spin_lock_irqsave(&ram_lock);
    struct ram_node *parent = NULL;
    char name[48];
    size_t nl = 0;
    int rc = ram_parent_of(mnt, rel, &parent, name, sizeof(name), &nl);
    if (rc == 0) {
        if (find_child(parent, name, nl)) rc = -EEXIST;
        else {
            struct ram_node *n = new_node(mnt, parent, name, nl, INODE_DIR,
                                          mode ? (mode & 0777u) : 0755);
            rc = n ? 0 : -ENOMEM;
            if (n) inode_decref(n->ino); /* node keeps its own ref slot */
        }
    }
    spin_unlock_irqrestore(&ram_lock, flags);
    return rc;
}

static int ram_unlink(struct mount *mnt, const char *rel) {
    uint64_t flags = spin_lock_irqsave(&ram_lock);
    struct ram_node *parent = NULL;
    char name[48];
    size_t nl = 0;
    int rc = ram_parent_of(mnt, rel, &parent, name, sizeof(name), &nl);
    if (rc == 0) {
        struct ram_node *node = find_child(parent, name, nl);
        if (!node) rc = -ENOENT;
        else if (node->ino && node->ino->kind == INODE_DIR && node->child)
            rc = -ENOTEMPTY;
        else {
            detach(node);
            node->deleted = 1;
            if (node->ino) node->ino->size = 0;
            if (node->ino && node->ino->refs <= 0) {
                /* No open files: free now. */
                kfree(node->buf);
                kfree(node->ino);
                kfree(node);
            }
            rc = 0;
        }
    }
    spin_unlock_irqrestore(&ram_lock, flags);
    return rc;
}

static int ram_rename(struct mount *mnt, const char *oldrel, const char *newrel) {
    uint64_t flags = spin_lock_irqsave(&ram_lock);
    struct ram_node *oparent = NULL, *nparent = NULL;
    char oname[48], nname[48];
    size_t onl = 0, nnl = 0;
    int rc = ram_parent_of(mnt, oldrel, &oparent, oname, sizeof(oname), &onl);
    if (rc != 0) { spin_unlock_irqrestore(&ram_lock, flags); return rc; }
    rc = ram_parent_of(mnt, newrel, &nparent, nname, sizeof(nname), &nnl);
    if (rc != 0) { spin_unlock_irqrestore(&ram_lock, flags); return rc; }
    struct ram_node *node = find_child(oparent, oname, onl);
    if (!node) { spin_unlock_irqrestore(&ram_lock, flags); return -ENOENT; }
    struct ram_node *target = find_child(nparent, nname, nnl);
    if (target == node) { spin_unlock_irqrestore(&ram_lock, flags); return 0; }
    if (target) {
        int tdir = target->ino && target->ino->kind == INODE_DIR;
        int ndir = node->ino && node->ino->kind == INODE_DIR;
        if (tdir && target->child) {
            spin_unlock_irqrestore(&ram_lock, flags);
            return -ENOTEMPTY;
        }
        if (tdir != ndir) {
            spin_unlock_irqrestore(&ram_lock, flags);
            return tdir ? -EISDIR : -ENOTDIR;
        }
        detach(target);
        target->deleted = 1;
        if (target->ino && target->ino->refs <= 0) {
            kfree(target->buf);
            kfree(target->ino);
            kfree(target);
        }
    }
    detach(node);
    memcpy(node->name, nname, nnl + 1);
    attach(nparent, node);
    spin_unlock_irqrestore(&ram_lock, flags);
    return 0;
}

static int ram_symlink(struct mount *mnt, const char *rel, const char *target) {
    uint64_t flags = spin_lock_irqsave(&ram_lock);
    struct ram_node *parent = NULL;
    char name[48];
    size_t nl = 0;
    int rc = ram_parent_of(mnt, rel, &parent, name, sizeof(name), &nl);
    if (rc == 0 && find_child(parent, name, nl)) rc = -EEXIST;
    if (rc == 0) {
        struct ram_node *node = new_node(mnt, parent, name, nl, INODE_LINK, 0777);
        if (!node) {
            rc = -ENOMEM;
        } else {
            size_t tl = strlen(target);
            node->buf = (char *)kmalloc(tl + 1);
            if (!node->buf) {
                rc = -ENOMEM;
            } else {
                memcpy(node->buf, target, tl + 1);
                node->cap = tl + 1;
                node->ino->size = tl;
                node->ino->linkname = node->buf;
                inode_decref(node->ino); /* node keeps its own ref slot */
                rc = 0;
            }
        }
    }
    spin_unlock_irqrestore(&ram_lock, flags);
    return rc;
}

static const struct mount_ops ram_mount_ops = {
    .lookup = ram_lookup,
    .mkdir = ram_mkdir,
    .unlink = ram_unlink,
    .rename = ram_rename,
    .symlink = ram_symlink,
};

static void ramfs_mount_at(const char *mp, uint64_t ino_seed) {
    struct ram_node *root = (struct ram_node *)kzalloc(sizeof(*root));
    if (!root) return;
    root->name[0] = 0;
    struct inode *rino = inode_new(INODE_DIR, 0755, 0, 0, &ram_dir_ops, root,
                                   NULL, ino_seed);
    if (!rino) { kfree(root); return; }
    root->ino = rino;
    vfs_register_mount(mp, &ram_mount_ops, rino, root, 1);
}

void ramfs_mount_register(void) {
    ramfs_mount_at("/tmp", 4000);
    /* Writable package prefix: installs go to /opt/pkg... so Linux package
     * extraction can never overwrite core OS files (/init, /bin, /lib). */
    ramfs_mount_at("/opt", 8000);
    /* POSIX shared memory: /dev/shm backed by ramfs.  Userspace creates
     * files here (shm_open) and mmaps them for cross-process shared memory
     * (shm_unlink == unlink).  No new syscalls required. */
    ramfs_mount_at("/dev/shm", 12000);
}
