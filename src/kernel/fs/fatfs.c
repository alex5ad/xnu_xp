#include <kernel/fs.h>
#include <kernel/blkdev.h>
#include <kernel/heap.h>
#include <kernel/serial.h>

extern void *memset(void *dst, int c, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);
extern size_t strlen(const char *s);

#define EIO 5
#define ENOENT 2
#define ENOMEM 12
#define EINVAL 22
#define ENOTDIR 20
#define EEXIST 17
#define ENOSPC 28
#define EROFS 30
#define EISDIR 21

struct fat_mount {
    struct blkdev blk;
    uint64_t part_lba;        /* first sector of the FAT volume */
    uint16_t bytes_per_sector;
    uint32_t sectors_per_cluster;
    uint32_t fat_start;       /* absolute LBA of FAT #1 */
    uint32_t fat_size;        /* sectors per FAT */
    uint32_t data_start;      /* absolute LBA of cluster 2 */
    uint32_t root_cluster;
    unsigned char fat_cache[512];
    uint64_t fat_cache_lba;
    int fat_cache_valid;
};

struct fat_handle {
    uint32_t first_cluster;
    uint32_t dir_cluster;     /* cluster of containing directory */
    uint32_t dirent_off;      /* byte offset of 32-byte dirent in dir */
    uint64_t size;
    int is_dir;
};

static uint16_t rd16(const unsigned char *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}
static uint32_t rd32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}
static uint64_t rd64(const unsigned char *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static void wr16(unsigned char *p, uint16_t v) { p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); }
static void wr32(unsigned char *p, uint32_t v) { p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); p[2]=(uint8_t)(v>>16); p[3]=(uint8_t)(v>>24); }


static int str_eq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static char lower_c(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static char upper_c(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}
static int name_eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (lower_c(*a) != lower_c(*b)) return 0;
        a++; b++;
    }
    return *a == *b;
}

/* Convert an 8.3 dir entry name to lowercase dotted form in out[13]. */
static void name83_to_str(const unsigned char *e, char out[13]) {
    int o = 0;
    for (int i = 0; i < 8 && e[i] != ' '; i++) out[o++] = lower_c((char)e[i]);
    if (e[8] != ' ') {
        out[o++] = '.';
        for (int i = 8; i < 11 && e[i] != ' '; i++) out[o++] = lower_c((char)e[i]);
    }
    out[o] = 0;
}

static int fat_read_sector(struct fat_mount *fm, uint64_t lba, void *buf) {
    return fm->blk.read(&fm->blk, lba, 1, buf) == 0 ? 0 : -EIO;
}

static uint64_t cluster_lba(struct fat_mount *fm, uint32_t cluster) {
    return fm->data_start + (uint64_t)(cluster - 2) * fm->sectors_per_cluster;
}
static int fat_write_sector(struct fat_mount *fm, uint64_t lba, const void *buf) {
    return fm->blk.write(&fm->blk, lba, 1, buf) == 0 ? 0 : -EIO;
}

static uint32_t fat_get_entry(struct fat_mount *fm, uint32_t cluster) {
    uint64_t fat_byte = (uint64_t)cluster * 4;
    uint64_t lba = fm->fat_start + fat_byte / 512;
    uint32_t off = (uint32_t)(fat_byte % 512);
    unsigned char sec[512];
    if (fat_read_sector(fm, lba, sec) != 0) return 0x0FFFFFFFu;
    return rd32(sec + off) & 0x0FFFFFFFu;
}

static int fat_set_entry(struct fat_mount *fm, uint32_t cluster, uint32_t val) {
    uint64_t fat_byte = (uint64_t)cluster * 4;
    uint64_t lba = fm->fat_start + fat_byte / 512;
    uint32_t off = (uint32_t)(fat_byte % 512);
    unsigned char sec[512];
    if (fat_read_sector(fm, lba, sec) != 0) return -EIO;
    uint32_t cur = rd32(sec + off);
    wr32(sec + off, (cur & 0xF0000000u) | (val & 0x0FFFFFFFu));
    if (fat_write_sector(fm, lba, sec) != 0) return -EIO;
    /* mirror to second FAT */
    uint64_t rel = lba - fm->fat_start;
    if (rel < fm->fat_size) (void)fat_write_sector(fm, fm->fat_start + fm->fat_size + rel, sec);
    return 0;
}

static uint32_t fat_alloc_cluster(struct fat_mount *fm) {
    uint32_t max_entries = fm->fat_size * 128;
    if (max_entries > 32768) max_entries = 32768;
    for (uint32_t c = 2; c < max_entries; c++) {
        uint32_t v = fat_get_entry(fm, c);
        if (v == 0) {
            if (fat_set_entry(fm, c, 0x0FFFFFF8u) != 0) return 0;
            unsigned char zero[512]; memset(zero, 0, sizeof(zero));
            uint64_t lba = cluster_lba(fm, c);
            for (uint32_t s = 0; s < fm->sectors_per_cluster; s++)
                (void)fat_write_sector(fm, lba + s, zero);
            return c;
        }
    }
    return 0;
}


static uint32_t fat_next_cluster(struct fat_mount *fm, uint32_t cluster) {
    return fat_get_entry(fm, cluster);
}


/* Read `len` bytes of a file/dir chain starting at byte offset `pos`. */
static int fat_read_chain(struct fat_mount *fm, uint32_t first_cluster,
                          uint64_t pos, void *buf, size_t len, size_t *out) {
    unsigned char *dst = (unsigned char *)buf;
    uint32_t cluster_bytes = fm->sectors_per_cluster * 512;
    uint32_t cur = first_cluster;
    uint64_t skip_clusters = pos / cluster_bytes;
    for (uint64_t i = 0; i < skip_clusters; i++) {
        cur = fat_next_cluster(fm, cur);
        if (cur >= 0x0FFFFFF8u) { *out = 0; return 0; }
    }
    uint32_t in_cluster = (uint32_t)(pos % cluster_bytes);
    size_t done = 0;
    unsigned char sec[512];
    while (len > 0) {
        uint32_t sec_in_cluster = in_cluster / 512;
        uint32_t sec_off = in_cluster % 512;
        uint64_t lba = cluster_lba(fm, cur) + sec_in_cluster;
        if (fat_read_sector(fm, lba, sec) != 0) return -EIO;
        size_t n = 512 - sec_off;
        if (n > len) n = len;
        memcpy(dst + done, sec + sec_off, n);
        done += n;
        len -= n;
        in_cluster += (uint32_t)n;
        if (in_cluster >= cluster_bytes) {
            in_cluster = 0;
            cur = fat_next_cluster(fm, cur);
            if (cur >= 0x0FFFFFF8u) break;
        }
    }
    *out = done;
    return 0;
}

struct fat_dirent {
    char name[13];
    uint8_t attr;
    uint32_t first_cluster;
    uint32_t size;
};

/* Iterate entries of the directory chain at first_cluster. */
static int fat_scan_dir(struct fat_mount *fm, uint32_t first_cluster,
                        int (*cb)(void *ctx, const struct fat_dirent *e, uint32_t off),
                        void *ctx) {
    uint32_t cluster_bytes = fm->sectors_per_cluster * 512;
    uint32_t cur = first_cluster;
    uint32_t chain_off = 0;
    unsigned char sec[512];
    for (;;) {
        for (uint32_t s = 0; s < fm->sectors_per_cluster; s++) {
            if (fat_read_sector(fm, cluster_lba(fm, cur) + s, sec) != 0)
                return -EIO;
            for (int e = 0; e < 16; e++) {
                const unsigned char *en = sec + e * 32;
                uint32_t off = chain_off + s * 512 + (uint32_t)e * 32;
                if (en[0] == 0x00) return 0;       /* end of directory */
                if (en[0] == 0xE5) continue;       /* deleted */
                if (en[11] == 0x0F) continue;      /* LFN fragment */
                struct fat_dirent de;
                name83_to_str(en, de.name);
                de.attr = en[11];
                de.first_cluster = ((uint32_t)rd16(en + 20) << 16) | rd16(en + 26);
                de.size = rd32(en + 28);
                if (cb(ctx, &de, off) != 0) return 0;
            }
        }
        chain_off += cluster_bytes;
        cur = fat_next_cluster(fm, cur);
        if (cur >= 0x0FFFFFF8u) break;
    }
    return 0;
}

struct find_ctx {
    const char *want;
    struct fat_dirent found;
    uint32_t off;
    int hit;
};

static int find_cb(void *vctx, const struct fat_dirent *e, uint32_t off) {
    struct find_ctx *c = (struct find_ctx *)vctx;
    if (name_eq_ci(e->name, c->want)) {
        c->found = *e;
        c->off = off;
        c->hit = 1;
        return 1;
    }
    return 0;
}


static int fat_write_chain(struct fat_mount *fm, uint32_t first_cluster,
                           uint64_t pos, const void *buf, size_t len, size_t *out) {
    const unsigned char *src = (const unsigned char *)buf;
    uint32_t cluster_bytes = fm->sectors_per_cluster * 512;
    uint32_t cur = first_cluster;
    uint64_t skip_clusters = pos / cluster_bytes;
    for (uint64_t i = 0; i < skip_clusters; i++) {
        uint32_t next = fat_next_cluster(fm, cur);
        if (next >= 0x0FFFFFF8u) { *out = 0; return 0; }
        cur = next;
    }
    uint32_t in_cluster = (uint32_t)(pos % cluster_bytes);
    size_t done = 0;
    unsigned char sec[512];
    while (len > 0) {
        uint32_t sec_in_cluster = in_cluster / 512;
        uint32_t sec_off = in_cluster % 512;
        uint64_t lba = cluster_lba(fm, cur) + sec_in_cluster;
        size_t n = 512 - sec_off;
        if (n > len) n = len;
        if (sec_off == 0 && n == 512) {
            if (fat_write_sector(fm, lba, src + done) != 0) return -EIO;
        } else {
            if (fat_read_sector(fm, lba, sec) != 0) return -EIO;
            memcpy(sec + sec_off, src + done, n);
            if (fat_write_sector(fm, lba, sec) != 0) return -EIO;
        }
        done += n;
        len -= n;
        in_cluster += (uint32_t)n;
        if (in_cluster >= cluster_bytes) {
            in_cluster = 0;
            uint32_t next = fat_next_cluster(fm, cur);
            if (next >= 0x0FFFFFF8u) break; /* no more clusters allocated */
            cur = next;
        }
    }
    *out = done;
    return 0;
}

static int fat_update_dirent_size(struct fat_mount *fm, struct fat_handle *h, uint32_t new_size, uint32_t first_cluster) {
    if (h->dir_cluster == 0) return -EINVAL;
    unsigned char sec[512];
    uint64_t dir_lba_base = cluster_lba(fm, h->dir_cluster);
    /* dirent_off is byte offset from start of directory chain */
    uint32_t cluster_bytes = fm->sectors_per_cluster * 512;
    uint32_t cluster = h->dir_cluster;
    uint64_t off = h->dirent_off;
    while (off >= cluster_bytes) {
        uint32_t next = fat_next_cluster(fm, cluster);
        if (next >= 0x0FFFFFF8u) return -EIO;
        cluster = next;
        off -= cluster_bytes;
    }
    uint64_t lba = cluster_lba(fm, cluster) + (off / 512);
    uint32_t within = (uint32_t)(off % 512);
    if (fat_read_sector(fm, lba, sec) != 0) return -EIO;
    wr32(sec + within + 28, new_size);
    wr16(sec + within + 20, (uint16_t)(first_cluster >> 16));
    wr16(sec + within + 26, (uint16_t)(first_cluster & 0xFFFF));
    if (fat_write_sector(fm, lba, sec) != 0) return -EIO;
    (void)dir_lba_base;
    return 0;
}

/* Handle lookup is per-open (first_cluster/size captured at open). */
static int fat_read(struct file *f, void *buf, size_t len, size_t *out) {
    struct fat_handle *h = (struct fat_handle *)f->ino->data;
    struct fat_mount *fm = (struct fat_mount *)f->ino->mnt->data;
    if (!h || f->pos >= h->size) { *out = 0; return 0; }
    uint64_t avail = h->size - f->pos;
    if (len > avail) len = (size_t)avail;
    int rc = fat_read_chain(fm, h->first_cluster, f->pos, buf, len, out);
    if (rc == 0) f->pos += *out;
    return rc;
}

static int fat_write(struct file *f, const void *buf, size_t len, size_t *out) {
    struct fat_handle *h = (struct fat_handle *)f->ino->data;
    struct fat_mount *fm = (struct fat_mount *)f->ino->mnt->data;
    if (!h || h->is_dir) return -EISDIR;
    if (f->pos > h->size) { *out = 0; return -EINVAL; }
    uint32_t cluster_bytes = fm->sectors_per_cluster * 512;

    /* Ensure cluster chain covers up to pos+len (minimal growth). */
    uint64_t max_pos = f->pos + (uint64_t)len;
    if (h->first_cluster < 2 && len > 0) {
        uint32_t nc = fat_alloc_cluster(fm);
        if (nc == 0) { *out = 0; return -ENOSPC; }
        h->first_cluster = nc;
        f->ino->size = h->size;
        (void)fat_update_dirent_size(fm, h, (uint32_t)h->size, h->first_cluster);
    }
    /* walk to end of chain, extending as needed */
    if (h->first_cluster >= 2) {
        uint32_t cur = h->first_cluster;
        uint32_t clusters = 1;
        while (1) {
            uint32_t next = fat_next_cluster(fm, cur);
            if (next >= 0x0FFFFFF8u) break;
            cur = next; clusters++;
            if (clusters > 65536) break;
        }
        while ((uint64_t)clusters * cluster_bytes < max_pos) {
            uint32_t nc = fat_alloc_cluster(fm);
            if (nc == 0) break;
            (void)fat_set_entry(fm, cur, nc);
            cur = nc;
            clusters++;
        }
        uint64_t capacity = (uint64_t)clusters * cluster_bytes;
        if (max_pos > capacity) len = (size_t)(capacity - (uint64_t)f->pos);
    }
    if (len == 0) { *out = 0; return 0; }
    int rc = fat_write_chain(fm, h->first_cluster, f->pos, buf, len, out);
    if (rc == 0) {
        f->pos += *out;
        if (f->pos > h->size) {
            h->size = f->pos;
            f->ino->size = h->size;
        }
        (void)fat_update_dirent_size(fm, h, (uint32_t)h->size, h->first_cluster);
    }
    return rc;
}

struct readdir_ctx {
    vfs_dentry_cb cb;
    void *ctx;
};

static int readdir_cb(void *vctx, const struct fat_dirent *e, uint32_t off) { (void)off;
    struct readdir_ctx *c = (struct readdir_ctx *)vctx;
    uint8_t t = (e->attr & 0x10) ? DT_DIR : DT_REG;
    return c->cb(c->ctx, e->name, 5000 + e->first_cluster, t);
}

static int fat_readdir(struct inode *ino, vfs_dentry_cb cb, void *ctx) {
    struct fat_handle *h = (struct fat_handle *)ino->data;
    struct fat_mount *fm = (struct fat_mount *)ino->mnt->data;
    struct readdir_ctx c;
    c.cb = cb;
    c.ctx = ctx;
    return fat_scan_dir(fm, h->first_cluster, readdir_cb, &c);
}

static void fat_destroy(struct inode *ino) {
    kfree(ino->data);
    kfree(ino);
}

static int fat_truncate(struct inode *ino, uint64_t size) {
    struct fat_handle *h = (struct fat_handle *)ino->data;
    struct fat_mount *fm = (struct fat_mount *)ino->mnt->data;
    if (!h) return -EINVAL;
    if (size > 0xFFFFFFFFULL) return -EINVAL;
    /* Minimal: support truncate-to-zero (and no-op shrink/grow metadata-only). */
    h->size = size;
    ino->size = size;
    return fat_update_dirent_size(fm, h, (uint32_t)size, h->first_cluster);
}

static const struct inode_ops fat_file_ops = {
    .read = fat_read,
    .write = fat_write,
    .readdir = NULL,
    .truncate = fat_truncate,
    .llseek = NULL,
    .release = NULL,
    .destroy = fat_destroy,
};

static const struct inode_ops fat_dir_ops = {
    .read = NULL,
    .write = NULL,
    .readdir = fat_readdir,
    .truncate = NULL,
    .llseek = NULL,
    .release = NULL,
    .destroy = fat_destroy,
};

static struct inode *fat_mk_inode(struct mount *mnt, const struct fat_dirent *e,
                                   uint32_t dir_cluster, uint32_t dirent_off) {
    struct fat_handle *h = (struct fat_handle *)kmalloc(sizeof(*h));
    if (!h) return NULL;
    h->first_cluster = e ? e->first_cluster : ((struct fat_mount *)mnt->data)->root_cluster;
    h->size = e ? e->size : 0;
    h->dir_cluster = dir_cluster;
    h->dirent_off = dirent_off;
    h->is_dir = e ? (e->attr & 0x10) != 0 : 1;
    return inode_new(h->is_dir ? INODE_DIR : INODE_FILE,
                     h->is_dir ? 0755 : 0644, h->is_dir ? 0 : h->size, 0,
                     h->is_dir ? &fat_dir_ops : &fat_file_ops, h, mnt, 0);
}

static void make_83(const char *name, unsigned char out[11]) {
    for (int i=0;i<11;i++) out[i]=' ';
    int n=0, ext=0;
    const char *dot = NULL;
    for (const char *q=name; *q; q++) if (*q=='.') dot=q;
    int bi=0;
    for (const char *q=name; *q && q!=dot && bi<8; q++,bi++) out[bi]=(unsigned char)upper_c(*q);
    if (dot) {
        int ei=0; for (const char *q=dot+1; *q && ei<3; q++,ei++) out[8+ei]=(unsigned char)upper_c(*q);
    }
    (void)n; (void)ext;
}

static int fat_create_file(struct fat_mount *fm, uint32_t dir_cluster, const char *name,
                           struct fat_dirent *out, uint32_t *out_off) {
    unsigned char sec[512];
    uint32_t cur = dir_cluster;
    uint32_t chain_off = 0;
    uint32_t cluster_bytes = fm->sectors_per_cluster * 512;
    for (;;) {
        for (uint32_t s = 0; s < fm->sectors_per_cluster; s++) {
            uint64_t lba = cluster_lba(fm, cur) + s;
            if (fat_read_sector(fm, lba, sec) != 0) return -EIO;
            for (int e = 0; e < 16; e++) {
                unsigned char *en = sec + e * 32;
                if (en[0] == 0x00 || en[0] == 0xE5) {
                    int was_end = (en[0] == 0x00);
                    memset(en, 0, 32);
                    make_83(name, en);
                    en[11] = 0x20; /* archive */
                    wr16(en+20, 0); wr16(en+26, 0); wr32(en+28, 0);
                    if (was_end) {
                        /* preserve end marker in next slot if it exists in this sector */
                        if (e + 1 < 16) {
                            unsigned char *next_en = sec + (e + 1) * 32;
                            next_en[0] = 0x00;
                        }
                        /* if at sector boundary, next sector should already start with 0x00 in a clean dir */
                    }
                    if (fat_write_sector(fm, lba, sec) != 0) return -EIO;
                    memset(out, 0, sizeof(*out));
                    name83_to_str(en, out->name);
                    out->attr = 0x20;
                    out->first_cluster = 0;
                    out->size = 0;
                    *out_off = chain_off + (uint32_t)(s * 512 + e * 32);
                    return 0;
                }
            }
        }
        chain_off += cluster_bytes;
        uint32_t next = fat_next_cluster(fm, cur);
        if (next >= 0x0FFFFFF8u) break;
        cur = next;
    }
    return -ENOSPC;
}

static struct inode *fat_lookup(struct mount *mnt, const char *rel,
                                int create, uint32_t mode) {
    (void)mode;
    struct fat_mount *fm = (struct fat_mount *)mnt->data;
    if (!rel || !rel[0] || str_eq(rel, "/")) {
        return fat_mk_inode(mnt, NULL, 0, 0);
    }
    /* Walk components from the root directory. */
    uint32_t dir_cluster = fm->root_cluster;
    const char *p = rel;
    for (;;) {
        while (*p == '/') p++;
        if (!*p) return NULL;
        char comp[16];
        size_t ci = 0;
        while (*p && *p != '/' && ci + 1 < sizeof(comp)) comp[ci++] = *p++;
        comp[ci] = 0;
        while (*p && *p != '/') p++;
        int last = (*p == 0);
        struct find_ctx fc;
        memset(&fc, 0, sizeof(fc));
        fc.want = comp;
        if (fat_scan_dir(fm, dir_cluster, find_cb, &fc) != 0) return NULL;
        if (!fc.hit) {
            if (last && create) {
                struct fat_dirent de; uint32_t off = 0;
                if (fat_create_file(fm, dir_cluster, comp, &de, &off) != 0) return NULL;
                return fat_mk_inode(mnt, &de, dir_cluster, off);
            }
            return NULL;
        }
        if (last) return fat_mk_inode(mnt, &fc.found, dir_cluster, fc.off);
        if (!(fc.found.attr & 0x10)) return NULL; /* not a directory */
        dir_cluster = fc.found.first_cluster;
    }
}

static int fat_find_parent(struct fat_mount *fm, const char *rel,
                            uint32_t *dir_cluster_out, char name_out[16]) {
    uint32_t dir_cluster = fm->root_cluster;
    const char *p = rel;
    name_out[0] = 0;
    for (;;) {
        while (*p == '/') p++;
        if (!*p) return -ENOENT;
        char comp[16]; size_t ci=0;
        while (*p && *p != '/' && ci+1 < sizeof(comp)) comp[ci++] = *p++;
        comp[ci]=0;
        while (*p && *p != '/') p++;
        int last = (*p == 0);
        if (last) {
            for (size_t i=0;i<=ci;i++) name_out[i]=comp[i];
            *dir_cluster_out = dir_cluster;
            return 0;
        }
        struct find_ctx fc; memset(&fc,0,sizeof(fc)); fc.want=comp;
        if (fat_scan_dir(fm, dir_cluster, find_cb, &fc) != 0 || !fc.hit) return -ENOENT;
        if (!(fc.found.attr & 0x10)) return -ENOTDIR;
        dir_cluster = fc.found.first_cluster;
    }
}

static int fat_unlink(struct mount *mnt, const char *rel) {
    struct fat_mount *fm = (struct fat_mount *)mnt->data;
    uint32_t dir_cluster = 0; char name[16];
    int rc = fat_find_parent(fm, rel, &dir_cluster, name);
    if (rc != 0) return rc;
    struct find_ctx fc; memset(&fc,0,sizeof(fc)); fc.want=name;
    if (fat_scan_dir(fm, dir_cluster, find_cb, &fc) != 0 || !fc.hit) return -ENOENT;
    if (fc.found.attr & 0x10) return -EISDIR;
    /* mark dirent deleted */
    unsigned char sec[512];
    uint32_t cur = dir_cluster; uint32_t chain_off=0; uint32_t cluster_bytes=fm->sectors_per_cluster*512;
    for (;;) {
        for (uint32_t s=0;s<fm->sectors_per_cluster;s++) {
            uint64_t lba = cluster_lba(fm, cur) + s;
            uint32_t base = chain_off + s*512;
            if (fc.off >= base && fc.off < base + 512) {
                if (fat_read_sector(fm, lba, sec) != 0) return -EIO;
                sec[fc.off - base] = 0xE5;
                if (fat_write_sector(fm, lba, sec) != 0) return -EIO;
                return 0;
            }
        }
        chain_off += cluster_bytes;
        uint32_t next = fat_next_cluster(fm, cur);
        if (next >= 0x0FFFFFF8u) break;
        cur = next;
    }
    return -ENOENT;
}

static int fat_mkdir_op(struct mount *mnt, const char *rel, uint32_t mode) {
    (void)mnt; (void)rel; (void)mode;
    return -EROFS; /* mkdir on FAT not implemented yet */
}
static int fat_rename_op(struct mount *mnt, const char *o, const char *n) {
    (void)mnt; (void)o; (void)n;
    return -EROFS; /* rename on FAT not implemented yet */
}

static const struct mount_ops fat_mount_ops = {
    .lookup = fat_lookup,
    .mkdir = fat_mkdir_op,
    .unlink = fat_unlink,
    .rename = fat_rename_op,
    .symlink = NULL,
};

/* Parse a FAT32 BPB at part_lba. Returns 1 if it looks like FAT32. */
static int fat_parse_bpb(struct fat_mount *fm, uint64_t part_lba) {
    unsigned char bs[512];
    if (fat_read_sector(fm, part_lba, bs) != 0) return 0;
    uint16_t bps = rd16(bs + 11);
    uint32_t spc = bs[13];
    uint32_t reserved = rd16(bs + 14);
    uint32_t nfats = bs[16];
    uint32_t fat_size = rd32(bs + 36);
    uint32_t root_cluster = rd32(bs + 44);
    if (bps != 512 || spc == 0 || nfats == 0 || fat_size == 0 || root_cluster < 2)
        return 0;
    fm->part_lba = part_lba;
    fm->bytes_per_sector = bps;
    fm->sectors_per_cluster = spc;
    fm->fat_start = (uint32_t)(part_lba + reserved);
    fm->fat_size = fat_size;
    fm->data_start = (uint32_t)(part_lba + reserved + (uint64_t)nfats * fat_size);
    fm->root_cluster = root_cluster;
    fm->fat_cache_valid = 0;
    return 1;
}

static void gpt_type_name(const unsigned char *t) {
    /* log a few common GPT type GUIDs (mixed-endian on-disk). */
    static const struct { const char *name; uint8_t g[16]; } known[] = {
        {"EFI-system", {0x28,0x73,0x2A,0xC1,0x1F,0xF8,0xD2,0x11,0xBA,0x4B,0,0xA0,0xC9,0x3E,0xC9,0x3B}},
        {"Linux-fs",   {0xAF,0x3D,0xC6,0x0F,0x83,0x84,0x72,0x47,0x8E,0x79,0x3D,0x69,0xD8,0x47,0x7D,0xE4}},
        {"Linux-swap", {0x6D,0xFD,0x57,0x06,0xAB,0xA4,0xC4,0x43,0x84,0xE5,0x09,0x33,0xC8,0x4B,0x4F,0x4F}},
        {"MS-basic",   {0xA2,0xA0,0xD0,0xEB,0xE5,0xB9,0x33,0x44,0x87,0xC0,0x68,0xB6,0xB7,0x26,0x99,0xC7}},
    };
    for (unsigned i = 0; i < sizeof(known)/sizeof(known[0]); i++) {
        int ok = 1;
        for (int b=0;b<16;b++) if (t[b]!=known[i].g[b]) { ok=0; break; }
        if (ok) { serial_write(" type="); serial_write(known[i].name); return; }
    }
    serial_write(" type=unknown");
}

static int mbr_find_fat32(struct fat_mount *fm, uint64_t *out_lba) {
    unsigned char mbr[512];
    if (fm->blk.read(&fm->blk, 0, 1, mbr) != 0) return 0;
    if (mbr[510] != 0x55 || mbr[511] != 0xAA) return 0;
    for (int i = 0; i < 4; i++) {
        const unsigned char *p = mbr + 446 + i * 16;
        uint8_t type = p[4];
        uint32_t lba = rd32(p + 8);
        uint32_t sectors = rd32(p + 12);
        if (type == 0) continue;
        serial_write("[mbr] part");
        serial_write_dec64((uint64_t)i);
        serial_write(" type=0x");
        serial_write_hex64(type);
        serial_write(" lba=");
        serial_write_dec64(lba);
        serial_write(" sectors=");
        serial_write_dec64(sectors);
        serial_write("\n");
        if ((type == 0x0B || type == 0x0C || type == 0x06 || type == 0x83) && *out_lba == 0)
            *out_lba = lba;
    }
    return *out_lba != 0;
}

void fatfs_mount_init(void) {
    struct fat_mount *fm = (struct fat_mount *)kzalloc(sizeof(*fm));
    if (!fm) return;
    if (virtio_blk_init(&fm->blk) != 0) {
        serial_write("[fat32] no virtio-blk device; /fat not mounted\n");
        kfree(fm);
        return;
    }
    /* Partition discovery: GPT at LBA1, else MBR at LBA0, else superfloppy. */
    uint64_t parts[8]; int nparts = 0;
    for (int i=0;i<8;i++) parts[i]=0;
    unsigned char lba1[512];
    if (fm->blk.read(&fm->blk, 1, 1, lba1) == 0 &&
        lba1[0] == 'E' && lba1[1] == 'F' && lba1[2] == 'I' && lba1[3] == ' ' &&
        lba1[4] == 'P' && lba1[5] == 'A' && lba1[6] == 'R' && lba1[7] == 'T') {
        uint64_t entries_lba = rd64(lba1 + 72);
        uint32_t num_entries = rd32(lba1 + 80);
        uint32_t entry_size = rd32(lba1 + 84);
        if (entry_size < 128) entry_size = 128;
        if (num_entries > 128) num_entries = 128;
        serial_write("[gpt] header ok, entries=");
        serial_write_dec64(num_entries);
        serial_write("\n");
        unsigned char ent[512];
        for (uint32_t i = 0; i < num_entries; i++) {
            uint64_t byte_off = (uint64_t)i * entry_size;
            uint64_t lba = entries_lba + byte_off / 512;
            if (fat_read_sector(fm, lba, ent) != 0) break;
            const unsigned char *e = ent + (byte_off % 512);
            int empty = 1;
            for (int b = 0; b < 16; b++) if (e[b]) { empty = 0; break; }
            if (empty) continue;
            uint64_t first = rd64(e + 32);
            uint64_t last = rd64(e + 40);
            serial_write("[gpt] part");
            serial_write_dec64(i);
            serial_write(" lba=");
            serial_write_dec64(first);
            serial_write("..");
            serial_write_dec64(last);
            gpt_type_name(e);
            serial_write(" name=");
            for (int c = 0; c < 36; c++) {
                uint16_t ch = rd16(e + 56 + c * 2);
                if (!ch) break;
                serial_putc(ch < 128 ? (char)ch : '?');
            }
            serial_write("\n");
            if (nparts < 8) parts[nparts++] = first;
        }
    } else {
        uint64_t p0 = 0;
        if (mbr_find_fat32(fm, &p0)) {
            serial_write("[mbr] selected partition lba=");
            serial_write_dec64(p0);
            serial_write("\n");
            parts[nparts++] = p0;
        } else {
            serial_write("[gpt] no GPT/MBR partition; assuming superfloppy FAT32 at LBA0\n");
            parts[nparts++] = 0;
        }
    }

    /* Try FAT32 on candidate partitions; then try ext2/3/4 on others. */
    int fat_mounted = 0; uint64_t fat_lba = 0;
    for (int i = 0; i < nparts; i++) {
        if (fat_parse_bpb(fm, parts[i])) {
            unsigned char fsec[512]; int fsck_ok = 1;
            if (fat_read_sector(fm, fm->fat_start, fsec) != 0) fsck_ok = 0;
            else {
                uint32_t e0 = rd32(fsec + 0) & 0x0FFFFFFFu;
                uint32_t e1 = rd32(fsec + 4) & 0x0FFFFFFFu;
                if ((e0 & 0x0FFFFFF8u) != 0x0FFFFFF8u) fsck_ok = 0;
                if ((e1 & 0x0FFFFFF8u) != 0x0FFFFFF8u) fsck_ok = 0;
            }
            serial_write(fsck_ok ? "[fat32] fsck: clean\n" : "[fat32] fsck: warning\n");
            struct mount *m = vfs_register_mount("/fat", &fat_mount_ops, NULL, fm, 0 /* rw */);
            if (!m) { kfree(fm); return; }
            serial_write("[fat32] mounted /fat (rw) part_lba=");
            serial_write_dec64(parts[i]);
            serial_write(" spc=");
            serial_write_dec64(fm->sectors_per_cluster);
            serial_write(" root_cluster=");
            serial_write_dec64(fm->root_cluster);
            serial_write("\n");
            fat_mounted = 1; fat_lba = parts[i]; break;
        }
    }
    /* Try ext2/3/4 on a different partition (or same if FAT not mounted). */
    for (int i = 0; i < nparts; i++) {
        if (fat_mounted && parts[i] == fat_lba) continue;
        if (ext4_probe_and_mount(&fm->blk, parts[i]) == 0) {
            serial_write("[fs] ext2/3/4 mounted at /mnt\n");
            return; /* keep fm/blk alive */
        }
    }
    if (!fat_mounted) {
        serial_write("[fat32] no supported filesystem mounted\n");
        kfree(fm);
        return;
    }
}
