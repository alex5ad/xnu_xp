#include <kernel/fs.h>
#include <kernel/heap.h>
#include <kernel/serial.h>
#include <kernel/proc.h>

extern void *memset(void *dst, int c, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);

static inline unsigned char inb_kbd(unsigned short port) {
    unsigned char v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port)); return v;
}
static int kbd_getc_raw(void) {
    unsigned char st = inb_kbd(0x64);
    if (!(st & 1)) return -1;      /* no data */
    if (st & 0x20) return -1;      /* mouse data, ignore here */
    return (int)inb_kbd(0x60);
}

/* Minimal PS/2 Set 1 scancode -> ASCII. */
static int kbd_shift = 0;
static int kbd_caps = 0;
static int kbd_ext = 0;

static int kbd_scancode_to_ascii(int sc) {
    if (sc == 0xE0) { kbd_ext = 1; return -1; }
    if (kbd_ext) {
        kbd_ext = 0;
        if (sc == 0x48) return -1; /* up */
        if (sc == 0x50) return -1; /* down */
        if (sc == 0x4B) return -1; /* left */
        if (sc == 0x4D) return -1; /* right */
        return -1;
    }
    int release = sc & 0x80;
    int code = sc & 0x7F;
    if (code == 0x2A || code == 0x36) { kbd_shift = release ? 0 : 1; return -1; }
    if (code == 0x3A && !release) { kbd_caps = !kbd_caps; return -1; }
    if (release) return -1;

    static const char map[128] = {
        0,27,'1','2','3','4','5','6','7','8','9','0','-','=', '\b','\t',
        'q','w','e','r','t','y','u','i','o','p','[',']','\n',0,
        'a','s','d','f','g','h','j','k','l',';','\'','`',0,'\\',
        'z','x','c','v','b','n','m',',','.','/',0,'*',0,' ',0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
    };
    static const char map_shift[128] = {
        0,27,'!','@','#','$','%','^','&','*','(',')','_','+', '\b','\t',
        'Q','W','E','R','T','Y','U','I','O','P','{','}','\n',0,
        'A','S','D','F','G','H','J','K','L',':','"','~',0,'|',
        'Z','X','C','V','B','N','M','<','>','?',0,'*',0,' ',0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
    };
    if (code >= 128) return -1;
    char c = kbd_shift ? map_shift[code] : map[code];
    if (!c) return -1;
    if (c >= 'a' && c <= 'z' && kbd_caps) c = c - 'a' + 'A';
    else if (c >= 'A' && c <= 'Z' && kbd_caps && !kbd_shift) c = c - 'A' + 'a';
    return (unsigned char)c;
}

static int kbd_getc(void) {
    for (;;) {
        int sc = kbd_getc_raw();
        if (sc < 0) return -1;
        int c = kbd_scancode_to_ascii(sc);
        if (c >= 0) return c;
    }
}

/* Phase 0: structured input event (evdev-like subset) */
struct input_event {
    uint16_t type;   /* EV_KEY=1, EV_ABS=3 */
    uint16_t code;   /* scancode&0x7f for EV_KEY; ABS_X=0/ABS_Y=1 for EV_ABS */
    uint16_t value;  /* 1=press, 0=release (EV_KEY); axis value (EV_ABS) */
    uint16_t pad;
};
static uint8_t kbd_pressed[128];

/* ---- PS/2 set 1 mouse support (minimal) ----
 * Packet: 3 bytes. b0 = 0xA0|m (m: bit0 left, bit1 right, bit2 middle),
 * b1 = X (signed 8-bit), b2 = Y (signed 8-bit).
 * evdev: EV_ABS=0x03, ABS_X=0x00, ABS_Y=0x01, SYN_REPORT=0x00.
 */
static int mouse_enabled = 0;
static void kbd_mouse_enable(void) {
    if (mouse_enabled) return;
    unsigned char a = 0xA0, b = 0x01;
    __asm__ volatile ("outb %0, %1" : : "a"(a), "Nd"(0x3F));
    __asm__ volatile ("outb %0, %1" : : "a"(b), "Nd"(0x3F));
    mouse_enabled = 1;
}
static int kbd_mouse_avail(void) {
    unsigned char st = inb_kbd(0x3D);
    return (st & 0x01) ? 1 : 0;
}
static void kbd_mouse_read(unsigned char *buf, int n) {
    for (int i = 0; i < n; i++) buf[i] = inb_kbd(0x3D);
}

static int mouse_pending_y = 0;
static int mouse_x = 0, mouse_y = 0;

/* Get the next input event (keyboard or mouse).
 * Returns 1 if an event was produced, 0 if none.
 * A mouse packet yields two events: ABS_X (code 0) then ABS_Y (code 1). */
int devfs_input_next(struct input_event *ev) {
    if (!ev) return 0;

    /* ABS_Y for a previously seen mouse packet */
    if (mouse_pending_y) {
        mouse_pending_y = 0;
        ev->type = 3;      /* EV_ABS */
        ev->code = 1;      /* ABS_Y */
        ev->value = (uint16_t)(uint8_t)(int8_t)mouse_y;
        ev->pad = 0;
        return 1;
    }

    int sc = kbd_getc_raw();
    if (sc >= 0) {
        int code = sc & 0x7F;
        if (code < 0 || code >= 128) return 0;
        ev->type = 1;      /* EV_KEY */
        ev->code = (uint16_t)code;
        if (kbd_pressed[code]) {
            ev->value = 0;    /* release */
            kbd_pressed[code] = 0;
        } else {
            ev->value = 1;    /* press */
            kbd_pressed[code] = 1;
        }
        ev->pad = 0;
        return 1;
    }

    /* No keyboard scancode: poll the PS/2 mouse for a packet. */
    kbd_mouse_enable();
    if (!kbd_mouse_avail()) return 0;
    unsigned char b[3];
    kbd_mouse_read(b, 3);
    mouse_x = (int)(int8_t)b[1];
    mouse_y = (int)(int8_t)b[2];
    mouse_pending_y = 1;

    /* Emit ABS_X (code 0) for this packet now. */
    ev->type = 3;      /* EV_ABS */
    ev->code = 0;      /* ABS_X */
    ev->value = (uint16_t)(uint8_t)(int8_t)mouse_x;
    ev->pad = 0;
    return 1;
}
#define EAGAIN 11


enum dev_kind { DEV_NULL, DEV_ZERO, DEV_FULL, DEV_CONSOLE, DEV_FB, DEV_KBD, DEV_INPUT };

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
    {"fb0", DEV_FB, (29ULL << 8) | 0, 0666},
    {"kbd0", DEV_KBD, (11ULL << 8) | 0, 0444},
    {"input0", DEV_INPUT, (11ULL << 8) | 1, 0444},
};

struct fb_info {
    uint64_t base;
    uint64_t size;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t bpp;
};
static struct fb_info g_fb;

void devfs_set_framebuffer(uint64_t base, uint64_t size, uint32_t width, uint32_t height, uint32_t stride, uint32_t bpp) {
    g_fb.base = base; g_fb.size = size; g_fb.width = width; g_fb.height = height; g_fb.stride = stride; g_fb.bpp = bpp;
}
void devfs_get_framebuffer(uint64_t *base, uint64_t *size, uint32_t *w, uint32_t *h, uint32_t *stride, uint32_t *bpp) {
    if (base) *base = g_fb.base;
    if (size) *size = g_fb.size;
    if (w) *w = g_fb.width;
    if (h) *h = g_fb.height;
    if (stride) *stride = g_fb.stride;
    if (bpp) *bpp = g_fb.bpp;
}

/* Phase 0: set the framebuffer mode (virtual mode). size is computed as
 * (height-1)*stride + stride, i.e. the framebuffer buffer size. */
void devfs_set_framebuffer_mode(uint32_t width, uint32_t height, uint32_t stride, uint32_t bpp) {
    if (width == 0 || height == 0 || stride == 0 || bpp == 0) return;
    uint64_t size = ((uint64_t)(height - 1) * stride) + stride;
    g_fb.width = width;
    g_fb.height = height;
    g_fb.stride = stride;
    g_fb.bpp = bpp;
    g_fb.size = size;
}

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
            if (c < 0) c = kbd_getc();
            if (c < 0) {
                if (done) break;
                if (f->flags & O_NONBLOCK) return -EAGAIN;
                sched_yield(); /* poll UART/keyboard; no IRQ wired yet */
                continue;
            }
            /* normalize CR to NL for keyboard/serial */
            if (c == '\r') c = '\n';
            p[done++] = (unsigned char)c;
        }
        *out = done;
        return 0;
    }
    case DEV_FB: {
        if (!g_fb.base || !g_fb.size) { *out = 0; return -22; }
        uint64_t pos = f->pos;
        if (pos >= g_fb.size) { *out = 0; return 0; }
        if (pos + len > g_fb.size) len = (size_t)(g_fb.size - pos);
        memcpy(buf, (void *)(uintptr_t)(0xFFFF800000000000ULL + g_fb.base + pos), len);
        f->pos += len;
        *out = len;
        return 0;
    }
    case DEV_KBD: {
        unsigned char *p = (unsigned char *)buf;
        size_t done = 0;
        while (done < len) {
            int c = kbd_getc();
            if (c < 0) {
                if (done) break;
                if (f->flags & O_NONBLOCK) return -EAGAIN;
                sched_yield();
                continue;
            }
            p[done++] = (unsigned char)c;
        }
        *out = done;
        return 0;
    }
    case DEV_INPUT: {
        /* Read input events (8 bytes each) from the keyboard/mouse. */
        size_t max_ev = len / sizeof(struct input_event);
        size_t done_ev = 0;
        while (done_ev < max_ev) {
            struct input_event ev;
            if (!devfs_input_next(&ev)) {
                if (f->flags & O_NONBLOCK) return -EAGAIN;
                break;
            }
            memcpy(buf + done_ev * sizeof(ev), &ev, sizeof(ev));
            done_ev++;
        }
        *out = done_ev * sizeof(struct input_event);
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
    case DEV_FB: {
        if (!g_fb.base || !g_fb.size) return -22;
        uint64_t pos = f->pos;
        if (pos >= g_fb.size) { *out = 0; return -28; }
        if (pos + len > g_fb.size) len = (size_t)(g_fb.size - pos);
        memcpy((void *)(uintptr_t)(0xFFFF800000000000ULL + g_fb.base + pos), buf, len);
        f->pos += len;
        *out = len;
        return 0;
    }
    case DEV_KBD:
    case DEV_INPUT:
        return -22;
    }
    return -22; /* -EINVAL */
}

struct fb_info_user {
    uint64_t base;
    uint64_t size;
    uint32_t width;
    uint32_t height;
    uint32_t stride; /* pixels */
    uint32_t bpp;
};

#define FB_IOCTL_GET_INFO 0x4600u

static int dev_ioctl(struct file *f, uint64_t cmd, uint64_t arg) {
    const struct dev_info *d = (const struct dev_info *)f->ino->data;
    if (d->kind == DEV_FB && cmd == FB_IOCTL_GET_INFO) {
        struct fb_info_user u;
        u.base = g_fb.base; u.size = g_fb.size; u.width = g_fb.width;
        u.height = g_fb.height; u.stride = g_fb.stride; u.bpp = g_fb.bpp;
        /* syscall layer copies; but we have no usercopy here - return via special path? */
        /* handled by syscall_dispatch for safety; return -ENOTTY to fallthrough not right */
        (void)arg; (void)u;
        return -25; /* ENOTTY - ioctl handled specially in dispatch */
    }
    (void)arg;
    return -25; /* ENOTTY */
}

static int64_t dev_llseek(struct file *f, int64_t off, int whence) {
    (void)whence;
    if (off < 0) return -22;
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
    .ioctl = dev_ioctl,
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
