/*
 * shmfs.c - page-backed shared-memory filesystem mounted at /dev/shm.
 *
 * This is the xnu_xp implementation of POSIX shared-memory backing:
 * userspace creates a file under /dev/shm (shm_open/open O_CREAT),
 * sizes it with ftruncate(), and maps it MAP_SHARED.  Every mapping of
 * the same object aliases the same physical pages, so writes are visible
 * across processes.  shm_unlink() is unlink().
 *
 * Unlike ramfs (one kmalloc'd byte buffer per file), shmfs stores each
 * object as an array of independently allocated physical frames.  Those
 * frames are owned by the shm object, not by user page tables: mmap
 * inserts them with PTE_EXTERNAL set, so munmap/address-space teardown
 * clear PTEs without freeing frames.  This same external-frame mechanism
 * is the basis for hybrid-kernel IPC page grants (see
 * docs/hybrid-kernel-plan.md).
 *
 * Limitations (intentional for this increment):
 *  - flat directory (object names only, no subdirectories);
 *  - an object must be ftruncate()'d to its final size before mmap();
 *    growth after mapping is not supported (the page array may move);
 *  - mappings do not hold an inode reference: unlink while a mapping is
 *    still live can free backing pages.  Supported teardown order is
 *    munmap() -> close() -> unlink(), matching shm usage and the tests.
 */
#include <kernel/fs.h>
#include <kernel/heap.h>
#include <kernel/spinlock.h>
#include <kernel/pmm.h>
#include <kernel/vmm.h>
#include <kernel/proc.h>

extern void *memset(void *dst, int c, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);
extern size_t strlen(const char *s);

#define SHM_ENOENT      2
#define SHM_ENOMEM      12
#define SHM_EEXIST      17
#define SHM_EINVAL      22
#define SHM_ENAMETOOLONG 36
#define SHM_EPERM       1
#define SHM_MAX_PAGES   1024            /* 4 MiB per object */
#define SHM_NAME_MAX    (VFS_PATH_MAX - 1)

/* mmap() protection bits (Linux x86_64 ABI; normally in syscall layer). */
#ifndef PROT_READ
#define PROT_READ  0x1
#define PROT_WRITE 0x2
#define PROT_EXEC  0x4
#endif

struct shm_node {
    char name[SHM_NAME_MAX];
    struct inode *ino;
    struct shm_node *next;              /* global flat object list */
    paddr_t *pages;                     /* page frame array (pagecap slots) */
    uint32_t npages;                    /* valid frames */
    uint32_t pagecap;                   /* allocated array slots */
    uint64_t size;                      /* logical size in bytes */
    int deleted;
};

static spinlock_t shm_lock = SPINLOCK_INIT;
static struct shm_node *shm_head;
static uint64_t shm_next_ino = 12000;

/* ------------------------------------------------------------------ */
/* small path helpers (mirrors ramfs)                                  */
/* ------------------------------------------------------------------ */

static const char *next_comp(const char *p, size_t *clen) {
    while (*p == '/') p++;
    if (!*p) return NULL;
    const char *s = p;
    while (*p && *p != '/') p++;
    *clen = (size_t)(p - s);
    return s;
}

static int name_eq(const char *a, size_t alen, const char *b, size_t blen) {
    if (alen != blen) return 0;
    for (size_t i = 0; i < alen; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

/* Caller holds shm_lock. */
static struct shm_node *shm_find_locked(const char *name, size_t len) {
    for (struct shm_node *n = shm_head; n; n = n->next)
        if (name_eq(n->name, strlen(n->name), name, len)) return n;
    return NULL;
}

/* ------------------------------------------------------------------ */
/* page array management                                               */
/* ------------------------------------------------------------------ */

/* Ensure the object has frames covering `new_size` bytes.  New frames are
 * zeroed by pmm_alloc_page().  Caller holds shm_lock. */
static int shm_resize_locked(struct shm_node *n, uint64_t new_size) {
    uint64_t need = (new_size + 4095ULL) / 4096ULL;
    if (need > SHM_MAX_PAGES) return -SHM_EINVAL;

    if (need > n->pagecap) {
        uint32_t ncap = n->pagecap ? n->pagecap : 8;
        while (ncap < need) ncap *= 2;
        if (ncap > SHM_MAX_PAGES) ncap = SHM_MAX_PAGES;
        paddr_t *np = (paddr_t *)kmalloc((size_t)ncap * sizeof(paddr_t));
        if (!np) return -SHM_ENOMEM;
        memset(np, 0, (size_t)ncap * sizeof(paddr_t));
        if (n->pages) {
            memcpy(np, n->pages, (size_t)n->npages * sizeof(paddr_t));
            kfree(n->pages);
        }
        n->pages = np;
        n->pagecap = ncap;
    }

    if (need > n->npages) {
        for (uint32_t i = n->npages; i < need; i++) {
            paddr_t pa = pmm_alloc_page(); /* zeroed */
            if (!pa) return -SHM_ENOMEM;
            n->pages[i] = pa;
        }
    } else if (need < n->npages) {
        for (uint32_t i = (uint32_t)need; i < n->npages; i++) {
            if (n->pages[i]) pmm_free_page(n->pages[i]);
            n->pages[i] = 0;
        }
    }
    n->npages = (uint32_t)need;
    n->size = new_size;
    if (n->ino) n->ino->size = new_size;
    return 0;
}

static void shm_free_pages(struct shm_node *n) {
    if (!n->pages) return;
    for (uint32_t i = 0; i < n->npages; i++)
        if (n->pages[i]) pmm_free_page(n->pages[i]);
    kfree(n->pages);
    n->pages = NULL;
    n->npages = n->pagecap = 0;
}

/* ------------------------------------------------------------------ */
/* inode ops                                                           */
/* ------------------------------------------------------------------ */

static int shm_read(struct file *f, void *buf, size_t len, size_t *out) {
    struct shm_node *n = (struct shm_node *)f->ino->data;
    if (!n) return -SHM_EINVAL;
    uint64_t flags = spin_lock_irqsave(&shm_lock);

    uint64_t pos = f->pos;
    uint64_t avail = (pos < n->size) ? n->size - pos : 0;
    if (len > avail) len = (size_t)avail;

    size_t done = 0;
    while (done < len) {
        uint64_t pg_idx = pos >> 12;
        uint64_t pg_off = pos & 4095ULL;
        size_t chunk = 4096 - (size_t)pg_off;
        if (chunk > len - done) chunk = len - done;
        if (pg_idx >= n->npages || !n->pages[pg_idx]) break;
        void *src = vmm_phys_to_virt(n->pages[pg_idx]) + pg_off;
        memcpy((uint8_t *)buf + done, src, chunk);
        done += chunk;
        pos += chunk;
    }
    f->pos = pos;
    *out = done;
    spin_unlock_irqrestore(&shm_lock, flags);
    return 0;
}

static int shm_write(struct file *f, const void *buf, size_t len,
                     size_t *out) {
    struct shm_node *n = (struct shm_node *)f->ino->data;
    if (!n) return -SHM_EINVAL;
    uint64_t flags = spin_lock_irqsave(&shm_lock);

    uint64_t end = f->pos + len;
    if (end > n->size) {
        int rc = shm_resize_locked(n, end);
        if (rc != 0) {
            spin_unlock_irqrestore(&shm_lock, flags);
            return rc;
        }
    }

    uint64_t pos = f->pos;
    size_t done = 0;
    while (done < len) {
        uint64_t pg_idx = pos >> 12;
        uint64_t pg_off = pos & 4095ULL;
        size_t chunk = 4096 - (size_t)pg_off;
        if (chunk > len - done) chunk = len - done;
        if (pg_idx >= n->npages || !n->pages[pg_idx]) {
            int rc = shm_resize_locked(n, (pg_idx + 1) * 4096ULL);
            if (rc != 0) {
                spin_unlock_irqrestore(&shm_lock, flags);
                return rc;
            }
        }
        void *dst = vmm_phys_to_virt(n->pages[pg_idx]) + pg_off;
        memcpy(dst, (const uint8_t *)buf + done, chunk);
        done += chunk;
        pos += chunk;
    }
    f->pos = pos;
    if (pos > n->size) n->size = pos, f->ino->size = pos;
    *out = done;
    spin_unlock_irqrestore(&shm_lock, flags);
    return 0;
}

static int shm_truncate(struct inode *ino, uint64_t size) {
    struct shm_node *n = (struct shm_node *)ino->data;
    if (!n) return -SHM_EINVAL;
    if (size > SHM_MAX_PAGES * 4096ULL) return -SHM_EINVAL;
    uint64_t flags = spin_lock_irqsave(&shm_lock);
    int rc = shm_resize_locked(n, size);
    spin_unlock_irqrestore(&shm_lock, flags);
    return rc;
}

/* Map the object's frames into the requesting task.  Called from do_mmap
 * for MAP_SHARED file mappings. */
static int shm_mmap(struct file *f, struct task *t, uint64_t addr,
                    uint64_t len, uint64_t off, int prot) {
    struct shm_node *n = (struct shm_node *)f->ino->data;
    if (!n || !t || !t->cr3) return -SHM_EINVAL;
    if ((off & 4095ULL) || (addr & 4095ULL) || (len & 4095ULL))
        return -SHM_EINVAL;

    uint64_t first = off >> 12;
    uint64_t count = len >> 12;

    uint64_t flags = spin_lock_irqsave(&shm_lock);
    if (first + count > n->npages) {
        spin_unlock_irqrestore(&shm_lock, flags);
        return -SHM_EINVAL; /* map range must fit ftruncate()'d size */
    }

    uint64_t pte_flags = PTE_NX;
    if (prot & PROT_WRITE) pte_flags |= PTE_WRITE;
    if (prot & PROT_EXEC) pte_flags &= ~PTE_NX;

    uint64_t *pml4 = (uint64_t *)(HHDM_BASE + t->cr3);
    for (uint64_t i = 0; i < count; i++) {
        paddr_t pa = n->pages[first + i];
        if (!pa) {
            spin_unlock_irqrestore(&shm_lock, flags);
            return -SHM_EINVAL;
        }
        if (vmm_map_external_user_page(pml4, addr + i * 4096ULL, pa,
                                       pte_flags) != 0) {
            spin_unlock_irqrestore(&shm_lock, flags);
            return -SHM_ENOMEM;
        }
    }
    spin_unlock_irqrestore(&shm_lock, flags);
    return 0;
}

static int shm_readdir(struct inode *ino, vfs_dentry_cb cb, void *ctx) {
    (void)ino;
    uint64_t flags = spin_lock_irqsave(&shm_lock);
    for (struct shm_node *n = shm_head; n; n = n->next) {
        uint64_t ino_num = n->ino ? n->ino->ino : 0;
        if (cb(ctx, n->name, ino_num, DT_REG) != 0) break;
    }
    spin_unlock_irqrestore(&shm_lock, flags);
    return 0;
}

static void shm_destroy(struct inode *ino) {
    struct shm_node *n = (struct shm_node *)ino->data;
    if (!n) { kfree(ino); return; }
    /* Only free once the name is unlinked and all refs are gone. */
    if (!n->deleted) return;
    shm_free_pages(n);
    kfree(n);
    kfree(ino);
}

static const struct inode_ops shm_file_ops = {
    .read = shm_read,
    .write = shm_write,
    .readdir = NULL,
    .truncate = shm_truncate,
    .llseek = NULL,
    .ioctl = NULL,
    .release = NULL,
    .destroy = shm_destroy,
    .mmap = shm_mmap,
};

static const struct inode_ops shm_dir_ops = {
    .read = NULL,
    .write = NULL,
    .readdir = shm_readdir,
    .truncate = NULL,
    .llseek = NULL,
    .ioctl = NULL,
    .release = NULL,
    .destroy = NULL,
    .mmap = NULL,
};

/* ------------------------------------------------------------------ */
/* mount ops                                                           */
/* ------------------------------------------------------------------ */

static struct inode *shm_lookup(struct mount *mnt, const char *rel,
                                int create, uint32_t mode) {
    (void)mode;
    size_t clen = 0;
    const char *comp = next_comp(rel, &clen);
    if (!comp) return inode_incref(mnt->root);

    /* Flat namespace: no subdirectories.  Reject multi-component paths. */
    const char *after = comp + clen;
    size_t nlen = 0;
    if (next_comp(after, &nlen) != NULL) return NULL;
    if (clen == 0 || clen >= SHM_NAME_MAX) return NULL;

    uint64_t flags = spin_lock_irqsave(&shm_lock);
    struct shm_node *n = shm_find_locked(comp, clen);
    if (n) {
        struct inode *ino = n->ino ? inode_incref(n->ino) : NULL;
        spin_unlock_irqrestore(&shm_lock, flags);
        return ino;
    }
    if (!create) {
        spin_unlock_irqrestore(&shm_lock, flags);
        return NULL;
    }

    n = (struct shm_node *)kzalloc(sizeof(*n));
    if (!n) {
        spin_unlock_irqrestore(&shm_lock, flags);
        return NULL;
    }
    memcpy(n->name, comp, clen);
    n->name[clen] = 0;
    n->size = 0;
    n->ino = inode_new(INODE_FILE,
                       (mode & 0777u) ? (mode & 0777u) : 0644,
                       0, 0, &shm_file_ops, n, mnt,
                       __atomic_fetch_add(&shm_next_ino, 1,
                                         __ATOMIC_RELAXED));
    if (!n->ino) {
        kfree(n);
        spin_unlock_irqrestore(&shm_lock, flags);
        return NULL;
    }
    /* inode_new gave one "linked name" reference; the caller gets its own. */
    n->next = shm_head;
    shm_head = n;
    struct inode *ret = inode_incref(n->ino);
    spin_unlock_irqrestore(&shm_lock, flags);
    return ret;
}

static int shm_unlink(struct mount *mnt, const char *rel) {
    (void)mnt;
    size_t clen = 0;
    const char *comp = next_comp(rel, &clen);
    if (!comp) return -SHM_EINVAL;
    const char *after = comp + clen;
    size_t nlen = 0;
    if (next_comp(after, &nlen) != NULL) return -SHM_EINVAL;

    uint64_t flags = spin_lock_irqsave(&shm_lock);
    struct shm_node *n = shm_find_locked(comp, clen);
    if (!n) {
        spin_unlock_irqrestore(&shm_lock, flags);
        return -SHM_ENOENT;
    }
    /* Detach from the global list. */
    struct shm_node **pp = &shm_head;
    while (*pp && *pp != n) pp = &(*pp)->next;
    if (*pp) *pp = n->next;
    n->next = NULL;
    n->deleted = 1;
    struct inode *ino = n->ino;
    spin_unlock_irqrestore(&shm_lock, flags);

    /* Drop the "linked name" reference.  If no open fds remain this runs
     * shm_destroy() and frees the object; otherwise the last close does. */
    if (ino) inode_decref(ino);
    return 0;
}

static int shm_mkdir(struct mount *mnt, const char *rel, uint32_t mode) {
    (void)mnt; (void)rel; (void)mode;
    return -SHM_EPERM; /* /dev/shm is a flat object namespace */
}

static int shm_rename(struct mount *mnt, const char *oldrel,
                      const char *newrel) {
    (void)mnt;
    size_t olen = 0, nlen = 0;
    const char *oldc = next_comp(oldrel, &olen);
    const char *newc = next_comp(newrel, &nlen);
    if (!oldc || !newc || olen >= SHM_NAME_MAX || nlen >= SHM_NAME_MAX)
        return -SHM_EINVAL;

    uint64_t flags = spin_lock_irqsave(&shm_lock);
    struct shm_node *o = shm_find_locked(oldc, olen);
    if (!o) {
        spin_unlock_irqrestore(&shm_lock, flags);
        return -SHM_ENOENT;
    }
    struct shm_node *t = shm_find_locked(newc, nlen);
    if (t && t != o) {
        spin_unlock_irqrestore(&shm_lock, flags);
        return -SHM_EEXIST;
    }
    memcpy(o->name, newc, nlen);
    o->name[nlen] = 0;
    spin_unlock_irqrestore(&shm_lock, flags);
    return 0;
}

static const struct mount_ops shm_mount_ops = {
    .lookup = shm_lookup,
    .mkdir = shm_mkdir,
    .unlink = shm_unlink,
    .rename = shm_rename,
    .symlink = NULL,
};

void shmfs_mount_register(void) {
    struct inode *root = inode_new(INODE_DIR, 0755, 0, 0, &shm_dir_ops,
                                   NULL, NULL,
                                   __atomic_fetch_add(&shm_next_ino, 1,
                                                     __ATOMIC_RELAXED));
    if (!root) return;
    vfs_register_mount("/dev/shm", &shm_mount_ops, root, NULL, 1);
}
