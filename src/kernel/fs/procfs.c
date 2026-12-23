#include <kernel/fs.h>
#include <kernel/proc.h>
#include <kernel/heap.h>
#include <kernel/serial.h>

extern void *memset(void *dst, int c, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);
extern size_t strlen(const char *s);
extern volatile uint64_t g_timer_ticks;

struct proc_file {
    char *data;
    uint64_t size;
};

static int str_eq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static void append_str(char *dst, size_t cap, size_t *len, const char *s) {
    while (*s && *len + 1 < cap) dst[(*len)++] = *s++;
    dst[*len] = 0;
}

static void append_dec(char *dst, size_t cap, size_t *len, uint64_t v) {
    char tmp[24];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n > 0 && *len + 1 < cap) dst[(*len)++] = tmp[--n];
    dst[*len] = 0;
}

static char *gen_version(void) {
    const char *s =
        "Linux version 6.1.0-xnu-xp (xnu_xp) (clang) #1 SMP x86_64\n";
    size_t n = strlen(s);
    char *d = (char *)kmalloc(n + 1);
    if (!d) return NULL;
    memcpy(d, s, n + 1);
    return d;
}

static char *gen_uptime(void) {
    char *d = (char *)kzalloc(128);
    if (!d) return NULL;
    size_t len = 0;
    uint64_t ticks = g_timer_ticks;
    append_dec(d, 128, &len, ticks / 100);
    append_str(d, 128, &len, ".");
    uint64_t frac = (ticks % 100) * 10;
    if (frac < 100) append_str(d, 128, &len, "0");
    append_dec(d, 128, &len, frac);
    append_str(d, 128, &len, " 0.00\n");
    return d;
}

static char *gen_mounts(void) {
    const char *s =
        "initramfs / initramfs ro 0 0\n"
        "devfs /dev devfs ro 0 0\n"
        "procfs /proc procfs ro 0 0\n"
        "ramfs /tmp ramfs rw 0 0\n";
    size_t n = strlen(s);
    char *d = (char *)kmalloc(n + 1);
    if (!d) return NULL;
    memcpy(d, s, n + 1);
    return d;
}

static char *gen_cmdline(void) {
    const char *s = "BOOT_IMAGE=/kernel.elf root=/dev/ram0 ro\n";
    size_t n = strlen(s);
    char *d = (char *)kmalloc(n + 1);
    if (!d) return NULL;
    memcpy(d, s, n + 1);
    return d;
}

static char *gen_fb(void) {
    extern void devfs_get_framebuffer(uint64_t *base, uint64_t *size, uint32_t *w, uint32_t *h, uint32_t *stride, uint32_t *bpp);
    uint64_t base=0,size=0; uint32_t w=0,h=0,stride=0,bpp=0;
    devfs_get_framebuffer(&base,&size,&w,&h,&stride,&bpp);
    char *d = (char *)kzalloc(256);
    if (!d) return NULL;
    size_t len=0;
    append_str(d,256,&len,"base="); append_dec(d,256,&len,base); append_str(d,256,&len,"\n");
    append_str(d,256,&len,"size="); append_dec(d,256,&len,size); append_str(d,256,&len,"\n");
    append_str(d,256,&len,"width="); append_dec(d,256,&len,w); append_str(d,256,&len,"\n");
    append_str(d,256,&len,"height="); append_dec(d,256,&len,h); append_str(d,256,&len,"\n");
    append_str(d,256,&len,"stride="); append_dec(d,256,&len,stride); append_str(d,256,&len,"\n");
    append_str(d,256,&len,"bpp="); append_dec(d,256,&len,bpp); append_str(d,256,&len,"\n");
    return d;
}

static char *gen_status(void) {
    struct task *t = sched_current();
    char *d = (char *)kzalloc(256);
    if (!d) return NULL;
    size_t len = 0;
    append_str(d, 256, &len, "Name:\t");
    if (t && t->name[0]) append_str(d, 256, &len, t->name);
    else append_str(d, 256, &len, "unknown");
    append_str(d, 256, &len, "\nPid:\t");
    append_dec(d, 256, &len, t ? (uint64_t)t->id : 0);
    append_str(d, 256, &len, "\nPPid:\t");
    append_dec(d, 256, &len, (t && t->parent) ? (uint64_t)t->parent->id : 0);
    append_str(d, 256, &len, "\nState:\t");
    char st = 'R';
    if (t) {
        if (t->state == TASK_BLOCKED) st = 'S';
        else if (t->state == TASK_ZOMBIE) st = 'Z';
    }
    d[len++] = st;
    d[len] = 0;
    append_str(d, 256, &len, "\n");
    return d;
}

/* Parse "/<digits>..." at rel start. Returns pid or -1; *rest_out set. */
static int parse_pid_prefix(const char *rel, const char **rest_out) {
    if (!rel || rel[0] != '/') return -1;
    const char *p = rel + 1;
    if (*p < '0' || *p > '9') return -1;
    int pid = 0;
    while (*p >= '0' && *p <= '9') { pid = pid * 10 + (*p - '0'); p++; }
    *rest_out = p;
    return pid;
}

struct proc_entry {
    const char *name;
    char *(*gen)(void);
    uint64_t ino;
};

static const struct proc_entry proc_entries[] = {
    {"version", gen_version, 3001},
    {"uptime", gen_uptime, 3002},
    {"mounts", gen_mounts, 3003},
    {"cmdline", gen_cmdline, 3004},
    {"fb", gen_fb, 3005},
};

static int proc_read(struct file *f, void *buf, size_t len, size_t *out) {
    struct proc_file *d = (struct proc_file *)f->ino->data;
    if (!d || f->pos >= d->size) { *out = 0; return 0; }
    uint64_t avail = d->size - f->pos;
    if (len > avail) len = (size_t)avail;
    memcpy(buf, d->data + f->pos, len);
    f->pos += len;
    *out = len;
    return 0;
}

static int proc_write(struct file *f, const void *buf, size_t len, size_t *out) {
    (void)f; (void)buf; (void)len; (void)out;
    return -30; /* -EROFS */
}

static int proc_readdir(struct inode *ino, vfs_dentry_cb cb, void *ctx) {
    (void)ino;
    for (size_t i = 0; i < sizeof(proc_entries) / sizeof(proc_entries[0]); i++) {
        if (cb(ctx, proc_entries[i].name, proc_entries[i].ino, DT_REG) != 0)
            return 0;
    }
    cb(ctx, "self", 3005, DT_LNK);
    return 0;
}

static void proc_destroy(struct inode *ino) {
    if (ino->kind == INODE_LINK) {
        kfree(ino->linkname);
        kfree(ino);
        return;
    }
    struct proc_file *d = (struct proc_file *)ino->data;
    if (d) {
        kfree(d->data);
        kfree(d);
    }
    kfree(ino);
}

static const struct inode_ops proc_file_ops = {
    .read = proc_read,
    .write = proc_write,
    .readdir = NULL,
    .truncate = NULL,
    .llseek = NULL,
    .release = NULL,
    .destroy = proc_destroy,
};

static const struct inode_ops proc_dir_ops = {
    .read = NULL,
    .write = proc_write,
    .readdir = proc_readdir,
    .truncate = NULL,
    .llseek = NULL,
    .release = NULL,
    .destroy = proc_destroy,
};

static struct inode *proc_lookup(struct mount *mnt, const char *rel,
                                 int create, uint32_t mode) {
    (void)create; (void)mode;
    if (!rel || !rel[0]) {
        struct proc_file *d = (struct proc_file *)kzalloc(sizeof(*d));
        if (!d) return NULL;
        return inode_new(INODE_DIR, 0555, 0, 0, &proc_dir_ops, d, mnt, 3000);
    }
    if (rel[0] != '/') return NULL;
    /* "/self" symlink and "/self/status" (also "/<pid>[/status]"). */
    {
        struct task *cur = sched_current();
        int curpid = cur ? cur->id : 0;
        if (str_eq(rel, "/self")) {
            char target[24];
            size_t tl = 0;
            append_str(target, sizeof(target), &tl, "/proc/");
            append_dec(target, sizeof(target), &tl, (uint64_t)curpid);
            char *copy = (char *)kmalloc(tl + 1);
            if (!copy) return NULL;
            memcpy(copy, target, tl + 1);
            struct inode *ino = inode_new(INODE_LINK, 0777, tl, 0,
                                          &proc_file_ops, NULL, mnt, 3005);
            if (!ino) { kfree(copy); return NULL; }
            ino->linkname = copy;
            return ino;
        }
        const char *rest = NULL;
        int is_status = 0;
        int is_self_dir = 0;
        int is_exe = 0;
        if (str_eq(rel, "/self/status")) is_status = 1;
        else if (str_eq(rel, "/self/exe")) is_exe = 1;
        else if (parse_pid_prefix(rel, &rest) == curpid) {
            if (rest && rest[0] == 0) is_self_dir = 1;
            else if (rest && str_eq(rest, "/status")) is_status = 1;
            else if (rest && str_eq(rest, "/exe")) is_exe = 1;
        }
        if (is_self_dir) {
            struct proc_file *d = (struct proc_file *)kzalloc(sizeof(*d));
            if (!d) return NULL;
            return inode_new(INODE_DIR, 0555, 0, 0, &proc_dir_ops, d, mnt, 3006);
        }
        if (is_exe) {
            const char *p = (cur && cur->exe_path[0]) ? cur->exe_path : "/init";
            size_t tl = strlen(p);
            char *copy = (char *)kmalloc(tl + 1);
            if (!copy) return NULL;
            memcpy(copy, p, tl + 1);
            struct inode *ino = inode_new(INODE_LINK, 0777, tl, 0, &proc_file_ops, NULL, mnt, 3008);
            if (!ino) { kfree(copy); return NULL; }
            ino->linkname = copy;
            return ino;
        }
        if (is_status) {
            char *data = gen_status();
            if (!data) return NULL;
            struct proc_file *d = (struct proc_file *)kmalloc(sizeof(*d));
            if (!d) { kfree(data); return NULL; }
            d->data = data;
            d->size = strlen(data);
            return inode_new(INODE_FILE, 0444, d->size, 0, &proc_file_ops, d,
                             mnt, 3007);
        }
    }
    const char *name = rel + 1;
    for (size_t i = 0; i < sizeof(proc_entries) / sizeof(proc_entries[0]); i++) {
        if (str_eq(name, proc_entries[i].name)) {
            char *data = proc_entries[i].gen();
            if (!data) return NULL;
            struct proc_file *d = (struct proc_file *)kmalloc(sizeof(*d));
            if (!d) { kfree(data); return NULL; }
            d->data = data;
            d->size = strlen(data);
            return inode_new(INODE_FILE, 0444, d->size, 0, &proc_file_ops, d,
                             mnt, proc_entries[i].ino);
        }
    }
    return NULL;
}

static int proc_mkdir_ro(struct mount *mnt, const char *rel, uint32_t mode) {
    (void)mnt; (void)rel; (void)mode;
    return -30; /* -EROFS */
}

static int proc_unlink_ro(struct mount *mnt, const char *rel) {
    (void)mnt; (void)rel;
    return -30; /* -EROFS */
}

static int proc_rename_ro(struct mount *mnt, const char *o, const char *n) {
    (void)mnt; (void)o; (void)n;
    return -30; /* -EROFS */
}

static const struct mount_ops proc_mount_ops = {
    .lookup = proc_lookup,
    .mkdir = proc_mkdir_ro,
    .unlink = proc_unlink_ro,
    .rename = proc_rename_ro,
};

void procfs_mount_init(void) {
    vfs_register_mount("/proc", &proc_mount_ops, NULL, NULL, 0);
}
