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
    uint64_t size;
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

static int str_eq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static char lower_c(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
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

static uint32_t fat_next_cluster(struct fat_mount *fm, uint32_t cluster) {
    uint64_t fat_byte = (uint64_t)cluster * 4;
    uint64_t lba = fm->fat_start + fat_byte / 512;
    uint32_t off = (uint32_t)(fat_byte % 512);
    if (!fm->fat_cache_valid || fm->fat_cache_lba != lba) {
        if (fat_read_sector(fm, lba, fm->fat_cache) != 0) return 0x0FFFFFFF;
        fm->fat_cache_lba = lba;
        fm->fat_cache_valid = 1;
    }
    return rd32(fm->fat_cache + off) & 0x0FFFFFFFu;
}

static uint64_t cluster_lba(struct fat_mount *fm, uint32_t cluster) {
    return fm->data_start + (uint64_t)(cluster - 2) * fm->sectors_per_cluster;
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
                        int (*cb)(void *ctx, const struct fat_dirent *e),
                        void *ctx) {
    uint32_t cluster_bytes = fm->sectors_per_cluster * 512;
    uint32_t entries_per_cluster = cluster_bytes / 32;
    uint32_t cur = first_cluster;
    unsigned char sec[512];
    for (;;) {
        for (uint32_t s = 0; s < fm->sectors_per_cluster; s++) {
            if (fat_read_sector(fm, cluster_lba(fm, cur) + s, sec) != 0)
                return -EIO;
            for (int e = 0; e < 16; e++) {
                const unsigned char *en = sec + e * 32;
                if (en[0] == 0x00) return 0;       /* end of directory */
                if (en[0] == 0xE5) continue;       /* deleted */
                if (en[11] == 0x0F) continue;      /* LFN fragment */
                struct fat_dirent de;
                name83_to_str(en, de.name);
                de.attr = en[11];
                de.first_cluster = ((uint32_t)rd16(en + 20) << 16) | rd16(en + 26);
                de.size = rd32(en + 28);
                if (cb(ctx, &de) != 0) return 0;
            }
        }
        cur = fat_next_cluster(fm, cur);
        if (cur >= 0x0FFFFFF8u) break;
        (void)entries_per_cluster;
    }
    return 0;
}

struct find_ctx {
    const char *want;
    struct fat_dirent found;
    int hit;
};

static int find_cb(void *vctx, const struct fat_dirent *e) {
    struct find_ctx *c = (struct find_ctx *)vctx;
    if (name_eq_ci(e->name, c->want)) {
        c->found = *e;
        c->hit = 1;
        return 1;
    }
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
    (void)f; (void)buf; (void)len; (void)out;
    return -30; /* -EROFS: FAT32 is mounted read-only in this increment */
}

struct readdir_ctx {
    vfs_dentry_cb cb;
    void *ctx;
};

static int readdir_cb(void *vctx, const struct fat_dirent *e) {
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

static const struct inode_ops fat_file_ops = {
    .read = fat_read,
    .write = fat_write,
    .readdir = NULL,
    .truncate = NULL,
    .llseek = NULL,
    .release = NULL,
    .destroy = fat_destroy,
};

static const struct inode_ops fat_dir_ops = {
    .read = NULL,
    .write = fat_write,
    .readdir = fat_readdir,
    .truncate = NULL,
    .llseek = NULL,
    .release = NULL,
    .destroy = fat_destroy,
};

static struct inode *fat_mk_inode(struct mount *mnt, const struct fat_dirent *e) {
    struct fat_handle *h = (struct fat_handle *)kmalloc(sizeof(*h));
    if (!h) return NULL;
    h->first_cluster = e ? e->first_cluster : ((struct fat_mount *)mnt->data)->root_cluster;
    h->size = e ? e->size : 0;
    int is_dir = e ? (e->attr & 0x10) != 0 : 1;
    return inode_new(is_dir ? INODE_DIR : INODE_FILE,
                     is_dir ? 0755 : 0555, is_dir ? 0 : h->size, 0,
                     is_dir ? &fat_dir_ops : &fat_file_ops, h, mnt, 0);
}

static struct inode *fat_lookup(struct mount *mnt, const char *rel,
                                int create, uint32_t mode) {
    (void)create; (void)mode;
    struct fat_mount *fm = (struct fat_mount *)mnt->data;
    if (!rel || !rel[0] || str_eq(rel, "/")) {
        return fat_mk_inode(mnt, NULL);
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
        if (!fc.hit) return NULL;
        if (last) return fat_mk_inode(mnt, &fc.found);
        if (!(fc.found.attr & 0x10)) return NULL; /* not a directory */
        dir_cluster = fc.found.first_cluster;
    }
}

static int fat_ro_mutate(struct mount *mnt, const char *rel) {
    (void)mnt; (void)rel;
    return -30; /* -EROFS */
}
static int fat_ro_mkdir(struct mount *mnt, const char *rel, uint32_t mode) {
    (void)mode;
    return fat_ro_mutate(mnt, rel);
}
static int fat_ro_rename(struct mount *mnt, const char *o, const char *n) {
    (void)o; (void)n;
    return fat_ro_mutate(mnt, o);
}

static const struct mount_ops fat_mount_ops = {
    .lookup = fat_lookup,
    .mkdir = fat_ro_mkdir,
    .unlink = fat_ro_mutate,
    .rename = fat_ro_rename,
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

void fatfs_mount_init(void) {
    struct fat_mount *fm = (struct fat_mount *)kzalloc(sizeof(*fm));
    if (!fm) return;
    if (virtio_blk_init(&fm->blk) != 0) {
        serial_write("[fat32] no virtio-blk device; /fat not mounted\n");
        kfree(fm);
        return;
    }
    /* Partition discovery: GPT at LBA1 if present, else superfloppy at 0. */
    uint64_t part_lba = 0;
    unsigned char lba1[512];
    int have_gpt = 0;
    if (fm->blk.read(&fm->blk, 1, 1, lba1) == 0 &&
        lba1[0] == 'E' && lba1[1] == 'F' && lba1[2] == 'I' && lba1[3] == ' ' &&
        lba1[4] == 'P' && lba1[5] == 'A' && lba1[6] == 'R' && lba1[7] == 'T') {
        have_gpt = 1;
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
            serial_write(" name=");
            for (int c = 0; c < 36; c++) {
                uint16_t ch = rd16(e + 56 + c * 2);
                if (!ch) break;
                serial_putc(ch < 128 ? (char)ch : '?');
            }
            serial_write("\n");
            if (!have_gpt || part_lba == 0) part_lba = first;
            break; /* mount the first partition */
        }
    } else {
        serial_write("[gpt] no GPT header; assuming superfloppy FAT32 at LBA0\n");
    }
    if (!fat_parse_bpb(fm, part_lba)) {
        serial_write("[fat32] no valid FAT32 BPB; /fat not mounted\n");
        kfree(fm);
        return;
    }
    struct mount *m = vfs_register_mount("/fat", &fat_mount_ops, NULL, fm, 0);
    if (!m) { kfree(fm); return; }
    serial_write("[fat32] mounted /fat (ro) part_lba=");
    serial_write_dec64(part_lba);
    serial_write(" spc=");
    serial_write_dec64(fm->sectors_per_cluster);
    serial_write(" root_cluster=");
    serial_write_dec64(fm->root_cluster);
    serial_write("\n");
}
