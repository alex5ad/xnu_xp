#include <kernel/syscall.h>
#include <kernel/heap.h>
#include <kernel/proc.h>
#include <kernel/signal.h>
#include <kernel/vmm.h>
#include <kernel/serial.h>
#include <kernel/elf.h>
#include <kernel/macho.h>
#include <kernel/initramfs.h>
#include <kernel/spinlock.h>
#include <kernel/fs.h>
#include <kernel/ipc.h>
#include <kernel/pmm.h>
#include <kernel/serial.h>
#include <kernel/kms.h>
#include "../arch/x86_64/cpu.h"

extern void *memset(void *dst, int c, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);
extern size_t strlen(const char *s);
extern volatile uint64_t g_timer_ticks;

/* ---------------------------------------------------------- DRM userspace ABIs */
/* These must match the userspace drm.h layout exactly. */

struct drm_mode_modeinfo {
    uint32_t clock;
    uint16_t hdisplay;
    uint16_t hsync_start;
    uint16_t hsync_end;
    uint16_t htotal;
    uint16_t hskew;
    uint16_t vdisplay;
    uint16_t vsync_start;
    uint16_t vsync_end;
    uint16_t vtotal;
    uint16_t vscan;
    uint32_t vrefresh;
    uint32_t flags;
    uint32_t type;
    char     name[32];
};

struct drm_mode_card_res {
    uint64_t fb_id_ptr;
    uint64_t crtc_id_ptr;
    uint64_t connector_id_ptr;
    uint64_t encoder_id_ptr;
    uint32_t count_fbs;
    uint32_t count_crtcs;
    uint32_t count_connectors;
    uint32_t count_encoders;
    uint32_t min_width;
    uint32_t min_height;
    uint32_t max_width;
    uint32_t max_height;
};

struct drm_mode_get_connector {
    uint64_t encoders_ptr;
    uint64_t modes_ptr;
    uint64_t props_ptr;
    uint64_t prop_values_ptr;
    uint32_t count_modes;
    uint32_t count_props;
    uint32_t count_encoders;
    uint32_t count_valid_modes;
    uint32_t encoder_id;
    uint32_t connector_id;
    uint32_t connector_type;
    uint32_t connector_type_id;
    uint32_t connection;
    uint32_t mm_width;
    uint32_t mm_height;
    uint32_t subpixel;
};

struct drm_mode_crtc {
    uint64_t set_connectors_ptr;
    uint64_t mode;
    uint32_t crtc_id;
    uint32_t set_connectors_count;
    uint32_t x;
    uint32_t y;
    uint32_t gamma_size;
    uint32_t mode_valid;
    uint32_t fb_id;
    uint32_t pad;
    uint64_t vblank_count;
    struct drm_mode_modeinfo mode_info;
};

struct drm_mode_addfb {
    uint64_t handle;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t bpp;
    uint32_t depth;
    uint32_t fb_id;
    uint32_t pad;
};

struct drm_mode_mode_cmd {
    uint32_t crtc_id;
    uint32_t fb_id;
    uint32_t flags;
    uint32_t pad;
};

struct drm_wait_vblank_request {
    uint32_t type;
    uint32_t sequence;
    uint32_t signal;
};

struct drm_wait_vblank_reply {
    uint32_t type;
    uint32_t sequence;
    uint32_t pad;
};

struct drm_wait_vblank {
    struct drm_wait_vblank_request request;
    struct drm_wait_vblank_reply reply;
};


/* Socket syscalls (M4, lwIP backend) */
uint64_t sys_sock_socket(uint64_t domain, uint64_t type,
                                uint64_t protocol);
uint64_t sys_sock_connect(uint64_t sockfd, uint64_t addr,
                                 uint64_t addrlen);
uint64_t sys_sock_bind(uint64_t sockfd, uint64_t addr,
                              uint64_t addrlen);
uint64_t sys_sock_listen(uint64_t sockfd, uint64_t backlog);
uint64_t sys_sock_accept(uint64_t sockfd, uint64_t addr,
                                uint64_t addrlen);
uint64_t sys_sock_sendto(uint64_t sockfd, uint64_t buf, uint64_t len,
                                uint64_t flags, uint64_t dest,
                                uint64_t destlen);
uint64_t sys_sock_recvfrom(uint64_t sockfd, uint64_t buf,
                                  uint64_t len, uint64_t flags, uint64_t src,
                                  uint64_t srcaddrlen);
uint64_t sys_sock_close(uint64_t fd);
uint64_t sys_sock_ioctl(uint64_t fd, uint64_t request, uint64_t arg);

#define EPERM   1
#define ENOENT  2
#define EBADF   9
#define ECHILD  10
#define EAGAIN  11
#define ENOMEM  12
#define EFAULT  14
#define ENOTTY  25
#define EINVAL  22
#define ENOSYS  38
#define EACCES  13
#define EEXIST  17
#define EXDEV   18
#define ENODEV  19
#define ENOTDIR 20
#define EISDIR  21
#define EMFILE  24
#define EFBIG   27
#define ENOSPC  28
#define ESPIPE  29
#define EROFS   30
#define EPIPE   32
#define ERANGE  34
#define ENOTEMPTY 39
#define EAGAIN  11
#define EIO      5
#define R_OK 4
#define W_OK 2
#define X_OK 1

#define IA32_FS_BASE 0xC0000100u

#define USER_MMAP_BASE 0x0000700000000000ULL
#define MAX_BRK_GROWTH (4ULL * 1024 * 1024)
#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#define MAX_FUTEX_WAITERS 64

static uint64_t next_mmap_va = USER_MMAP_BASE;
static uint64_t random_state = 0x123456789ABCDEFULL;

/* ---- Darwin (Mach-O) BSD-class syscall personality ---- */
/*
 * x86_64 Darwin BSD-class syscalls arrive as rax = 0x2000000 + n.
 * For tasks whose image came from a Mach-O file (t->is_macho), translate
 * the Darwin number n to the Linux syscall number this kernel dispatches,
 * then fall through to the normal switch.  Mach traps (negative rax) are a
 * later subset and are left alone here.
 */
struct darwin_map {
    uint32_t darwin;
    uint32_t linux;
};

/* Sorted by darwin number.  Derived from xnu/bsd/kern/syscalls.master:
 * number -> proto name (strip sys_ prefix) -> SYS_<name> in syscall.h. */
static const struct darwin_map darwin_syscall_map[] = {
    {   1,  60 }, /* exit */
    {   3,   0 }, /* read */
    {   4,   1 }, /* write */
    {   5,   2 }, /* open */
    {   6,   3 }, /* close */
    {   7,  61 }, /* wait4 */
    {  10,  87 }, /* unlink */
    {  12,  80 }, /* chdir */
    {  20,  39 }, /* getpid */
    {  24, 102 }, /* getuid */
    {  25, 107 }, /* geteuid */
    {  33,  21 }, /* access */
    {  37,  62 }, /* kill */
    {  39, 110 }, /* getppid */
    {  41,  32 }, /* dup */
    {  42,  22 }, /* pipe */
    {  43, 108 }, /* getegid */
    {  47, 104 }, /* getgid */
    {  53, 131 }, /* sigaltstack */
    {  54,  16 }, /* ioctl */
    {  57,  88 }, /* symlink */
    {  58,  89 }, /* readlink */
    {  59,  59 }, /* execve */
    {  60,  95 }, /* umask */
    {  73,  11 }, /* munmap */
    {  74,  10 }, /* mprotect */
    {  75,  28 }, /* madvise */
    {  90,  33 }, /* dup2 */
    {  92,  72 }, /* fcntl */
    {  95,  74 }, /* fsync */
    { 117,  98 }, /* getrusage */
    { 120,  19 }, /* readv */
    { 121,  20 }, /* writev */
    { 123,  93 }, /* fchown */
    { 124,  91 }, /* fchmod */
    { 128,  82 }, /* rename */
    { 136,  83 }, /* mkdir */
    { 137,  84 }, /* rmdir */
    { 157, 137 }, /* statfs */
    { 158, 138 }, /* fstatfs */
    { 187,  75 }, /* fdatasync */
    { 188,   4 }, /* stat */
    { 189,   5 }, /* fstat */
    { 190,   6 }, /* lstat */
    { 197,   9 }, /* mmap */
    { 199,   8 }, /* lseek */
    { 201,  77 }, /* ftruncate */
    { 230,   7 }, /* poll */
    { 234, 191 }, /* getxattr */
    { 240, 194 }, /* listxattr */
    { 286, 186 }, /* gettid */
    { 463, 257 }, /* openat */
    { 465, 264 }, /* renameat */
    { 466, 269 }, /* faccessat */
    { 467, 268 }, /* fchmodat */
    { 468, 260 }, /* fchownat */
    { 471, 265 }, /* linkat */
    { 472, 263 }, /* unlinkat */
    { 473, 267 }, /* readlinkat */
    { 475, 258 }, /* mkdirat */
};
#define DARWIN_MAP_COUNT (sizeof(darwin_syscall_map) / sizeof(darwin_syscall_map[0]))

static uint32_t darwin_to_linux(uint32_t n) {
    /* Binary search over the sorted table. */
    size_t lo = 0, hi = DARWIN_MAP_COUNT;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (darwin_syscall_map[mid].darwin < n) lo = mid + 1;
        else hi = mid;
    }
    if (lo < DARWIN_MAP_COUNT && darwin_syscall_map[lo].darwin == n)
        return darwin_syscall_map[lo].linux;
    return (uint32_t)-1; /* unmapped */
}

/* ---- Mach traps (negative rax) for Mach-O tasks ---- */
/*
 * XNU x86_64 Mach traps arrive as a negative int32 in rax.  They are
 * separate from the BSD class (0x2000000 + n) and are only meaningful for
 * tasks whose image came from a Mach-O file.  This is a stub subset: every
 * trap returns -ENOSYS until the individual traps are implemented.  Common
 * traps to add here (task_self, thread_self, mach_reply_port,
 * mach_port_allocate, mach_port_deallocate, ...).
 */
static uint64_t mach_trap_dispatch(struct task *t, int32_t trap) {
    (void)t;
    switch (trap) {
    default:
        serial_write("[syscall] mach trap=");
        serial_write_dec64((uint64_t)(uint32_t)trap);
        serial_write("\n");
        return (uint64_t)-ENOSYS;
    }
}

static inline void wrmsr(uint32_t msr, uint64_t v) {
    uint32_t lo = (uint32_t)v, hi = (uint32_t)(v >> 32);
    __asm__ volatile("wrmsr" :: "a"(lo), "d"(hi), "c"(msr));
}

static uint64_t *task_pml4(struct task *t) {
    return (uint64_t *)(HHDM_BASE + t->cr3);
}

static int copy_user_string(struct task *t, uint64_t va, char *dst, size_t cap) {
    if (!cap) return -1;
    for (size_t i = 0; i < cap - 1; i++) {
        uint8_t c;
        if (vmm_copy_from_user(task_pml4(t), va + i, &c, 1) != 0) return -1;
        dst[i] = (char)c;
        if (!c) return (int)i;
    }
    dst[cap - 1] = 0;
    return -1;
}

/* ---- M3 file I/O via the VFS (kernel/fs) ---- */

#define IO_CHUNK 512

/* Transfer helpers: chunk through a kernel bounce buffer. Return bytes
 * transferred (>=0) or a negative errno. */
static int64_t do_read_user(struct task *t, struct file *file,
                            uint64_t uva, uint64_t len) {
    if (!vmm_user_range_valid(t->cr3, uva, len, 1)) return -EFAULT;
    uint64_t total = 0;
    while (total < len) {
        size_t want = (len - total > IO_CHUNK) ? IO_CHUNK : (size_t)(len - total);
        char kbuf[IO_CHUNK];
        size_t got = 0;
        int rc = vfs_read(file, kbuf, want, &got);
        if (rc < 0) return total ? (int64_t)total : rc;
        if (!got) break;
        if (vmm_copy_to_user(task_pml4(t), uva + total, kbuf, got) != 0)
            return total ? (int64_t)total : -EFAULT;
        total += got;
        if (got < want) break;
    }
    return (int64_t)total;
}

static int64_t do_write_user(struct task *t, struct file *file,
                             uint64_t uva, uint64_t len) {
    if (!vmm_user_range_valid(t->cr3, uva, len, 0)) return -EFAULT;
    uint64_t total = 0;
    while (total < len) {
        size_t want = (len - total > IO_CHUNK) ? IO_CHUNK : (size_t)(len - total);
        char kbuf[IO_CHUNK];
        if (vmm_copy_from_user(task_pml4(t), uva + total, kbuf, want) != 0)
            return total ? (int64_t)total : -EFAULT;
        size_t put = 0;
        int rc = vfs_write(file, kbuf, want, &put);
        if (rc < 0) return total ? (int64_t)total : rc;
        if (!put) break;
        total += put;
        if (put < want) break;
    }
    return (int64_t)total;
}

static uint64_t neg_errno(int rc) { return (uint64_t)(int64_t)rc; }

static uint64_t sys_read_file(struct task *t, struct user_context *f) {
    struct file *file = fd_get(t, (int)f->rdi);
    if (!file) return (uint64_t)-EBADF;
    if (!f->rdx) return 0;
    if (f->rdx > 16ULL * 1024 * 1024) return (uint64_t)-EINVAL;
    int64_t n = do_read_user(t, file, f->rsi, f->rdx);
    return n < 0 ? neg_errno((int)n) : (uint64_t)n;
}

static uint64_t sys_write_file(struct task *t, struct user_context *f) {
    struct file *file = fd_get(t, (int)f->rdi);
    if (!file) return (uint64_t)-EBADF;
    if (!f->rdx) return 0;
    if (f->rdx > 16ULL * 1024 * 1024) return (uint64_t)-EINVAL;
    int64_t n = do_write_user(t, file, f->rsi, f->rdx);
    return n < 0 ? neg_errno((int)n) : (uint64_t)n;
}

static int copy_path_arg(struct task *t, uint64_t va, char *dst, size_t cap) {
    int rc = copy_user_string(t, va, dst, cap);
    return rc < 0 ? -EFAULT : 0;
}

static uint64_t sys_open_common(struct task *t, int dirfd, uint64_t pathva,
                                uint64_t flags, uint64_t mode) {
    char path[VFS_PATH_MAX];
    int rc = copy_path_arg(t, pathva, path, sizeof(path));
    if (rc != 0) return neg_errno(rc);
    if ((flags & O_ACCMODE) == O_ACCMODE) return (uint64_t)-EINVAL;
    int err = 0;
    struct file *file = vfs_open(t, dirfd, path, (int)flags,
                                 mode ? (uint32_t)mode : 0644, &err);
    if (!file) return neg_errno(err ? err : -ENOENT);
    int fd = fd_alloc(t, file);
    if (fd < 0) {
        file_decref(file);
        return neg_errno(fd);
    }
    return (uint64_t)fd;
}

static uint64_t sys_lseek(struct task *t, struct user_context *f) {
    struct file *file = fd_get(t, (int)f->rdi);
    if (!file || !file->ino) return (uint64_t)-EBADF;
    int64_t off = (int64_t)f->rsi;
    int whence = (int)f->rdx;
    if (whence < 0 || whence > 2) return (uint64_t)-EINVAL;
    if (file->ino->kind == INODE_PIPE) return (uint64_t)-ESPIPE;
    if (file->ino->ops && file->ino->ops->llseek) {
        int64_t r = file->ino->ops->llseek(file, off, whence);
        return r < 0 ? neg_errno((int)r) : (uint64_t)r;
    }
    int64_t base;
    if (whence == 0) base = 0;
    else if (whence == 1) base = (int64_t)file->pos;
    else base = (int64_t)file->ino->size;
    int64_t np = base + off;
    if (np < 0) return (uint64_t)-EINVAL;
    file->pos = (uint64_t)np;
    return (uint64_t)np;
}

static uint64_t fill_stat(struct task *t, struct inode *ino, uint64_t bufva) {
    struct kstat st;
    vfs_stat_inode(ino, &st);
    if (!vmm_user_range_valid(t->cr3, bufva, sizeof(st), 1))
        return (uint64_t)-EFAULT;
    if (vmm_copy_to_user(task_pml4(t), bufva, &st, sizeof(st)) != 0)
        return (uint64_t)-EFAULT;
    return 0;
}

static uint64_t sys_newfstatat(struct task *t, struct user_context *f) {
    int dirfd = (int)(int32_t)f->rdi;
    uint64_t flags = f->r10;
    if (flags & AT_EMPTY_PATH) {
        struct file *file = fd_get(t, dirfd);
        if (!file || !file->ino) return (uint64_t)-EBADF;
        return fill_stat(t, file->ino, f->rdx);
    }
    char path[VFS_PATH_MAX];
    if (copy_path_arg(t, f->rsi, path, sizeof(path)) != 0)
        return (uint64_t)-EFAULT;
    struct inode *ino = vfs_lookup_ex(t, dirfd < 0 ? -1 : dirfd, path, 0, 0,
                                      NULL, 0, NULL, NULL, 0,
                                      !(flags & AT_SYMLINK_NOFOLLOW));
    if (!ino) return (uint64_t)-ENOENT;
    uint64_t r = fill_stat(t, ino, f->rdx);
    inode_decref(ino);
    return r;
}

static uint64_t sys_access_common(struct task *t, int dirfd, uint64_t pathva,
                                  uint64_t mode) {
    char path[VFS_PATH_MAX];
    if (copy_path_arg(t, pathva, path, sizeof(path)) != 0)
        return (uint64_t)-EFAULT;
    struct mount *mnt = NULL;
    struct inode *ino = vfs_lookup(t, dirfd, path, 0, 0, NULL, 0, &mnt, NULL, 0);
    if (!ino) return (uint64_t)-ENOENT;
    uint32_t want = 0;
    if (mode & R_OK) want |= 0400u;
    if (mode & W_OK) want |= 0200u;
    if (mode & X_OK) want |= 0100u;
    int ok = ((ino->mode & want) == want);
    if ((mode & W_OK) && (!mnt || !mnt->writable)) ok = 0;
    inode_decref(ino);
    return ok ? 0 : (uint64_t)-EACCES;
}

static uint64_t sys_pread_common(struct task *t, struct user_context *f,
                                 int do_read) {
    struct file *file = fd_get(t, (int)f->rdi);
    if (!file || !file->ino) return (uint64_t)-EBADF;
    if (file->ino->kind != INODE_FILE) return (uint64_t)-ESPIPE;
    int64_t pos = (int64_t)f->r10;
    if (pos < 0) return (uint64_t)-EINVAL;
    uint64_t saved = file->pos;
    file->pos = (uint64_t)pos;
    int64_t n = do_read ? do_read_user(t, file, f->rsi, f->rdx)
                        : do_write_user(t, file, f->rsi, f->rdx);
    file->pos = saved;
    return n < 0 ? neg_errno((int)n) : (uint64_t)n;
}

static uint64_t sys_iov_common(struct task *t, struct user_context *f,
                               int do_read) {
    struct file *file = fd_get(t, (int)f->rdi);
    if (!file) return (uint64_t)-EBADF;
    uint64_t iov = f->rsi;
    uint64_t cnt = f->rdx;
    if (cnt > 1024) return (uint64_t)-EINVAL;
    if (cnt == 0) return 0;
    if (!vmm_user_range_valid(t->cr3, iov, cnt * 16, 0))
        return (uint64_t)-EFAULT;
    uint64_t total = 0;
    for (uint64_t i = 0; i < cnt; i++) {
        uint64_t vec[2];
        if (vmm_copy_from_user(task_pml4(t), iov + i * 16, vec, 16) != 0)
            return total ? total : (uint64_t)-EFAULT;
        uint64_t base = vec[0], len = vec[1];
        if (!len) continue;
        int64_t n = do_read ? do_read_user(t, file, base, len)
                            : do_write_user(t, file, base, len);
        if (n < 0) return total ? total : neg_errno((int)n);
        total += (uint64_t)n;
        if ((uint64_t)n < len) break; /* EOF / short transfer */
    }
    return total;
}

struct fb_info_user_k {
    uint64_t base;
    uint64_t size;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t bpp;
};
/* Phase 0: structured input event (evdev-like subset) */
struct input_event {
    uint16_t type;   /* EV_KEY = 1 */
    uint16_t code;   /* PS/2 set-1 scancode & 0x7f */
    uint16_t value;  /* 1 = press, 0 = release */
    uint16_t pad;
};

extern void devfs_get_framebuffer(uint64_t *base, uint64_t *size, uint32_t *w, uint32_t *h, uint32_t *stride, uint32_t *bpp);
extern void devfs_set_framebuffer_mode(uint32_t width, uint32_t height, uint32_t stride, uint32_t bpp);
extern int devfs_input_next(struct input_event *ev); /* 1 = event, 0 = none */

/* Phase 0: FB_SET_MODE ioctl (request 0x4601) */
struct fb_mode_user_k {
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t bpp;
};

/* Phase M3: FB_FLIP ioctl (request 0x4602) - flip (copy) a buffer
 * from user memory into the framebuffer. Flat copy: src..src+len is
 * copied to the framebuffer offset 0; stride is unused; tear=1 waits
 * for the next vblank before the copy. */
#define FB_FLIP 0x4602u
struct fb_flip_user_k {
    uint64_t src;
    uint64_t len;
    uint32_t stride;
    uint32_t tear;
    uint32_t dx;
    uint32_t dy;
    uint32_t dw;
    uint32_t dh;
};


static uint64_t sys_ioctl(struct task *t, struct user_context *f) {
    struct file *file = fd_get(t, (int)f->rdi);
    if (!file || !file->ino) return (uint64_t)-EBADF;
    uint64_t req = f->rsi;
    /* framebuffer mode set ioctl */
    if (file->ino->kind == INODE_CHRDEV && (file->ino->rdev >> 8) == 29 && req == 0x4601u) {
        struct fb_mode_user_k mode;
        if (!vmm_user_range_valid(t->cr3, f->rdx, sizeof(mode), 1)) return (uint64_t)-EFAULT;
        if (vmm_copy_from_user(task_pml4(t), f->rdx, &mode, sizeof(mode)) != 0)
            return (uint64_t)-EFAULT;
        devfs_set_framebuffer_mode(mode.width, mode.height, mode.stride, mode.bpp);
        return 0;
    }
    /* framebuffer info ioctl */
    if (file->ino->kind == INODE_CHRDEV && (file->ino->rdev >> 8) == 29 && req == 0x4600u) {
        struct fb_info_user_k info;
        memset(&info, 0, sizeof(info));
        devfs_get_framebuffer(&info.base, &info.size, &info.width, &info.height, &info.stride, &info.bpp);
        if (!vmm_user_range_valid(t->cr3, f->rdx, sizeof(info), 1)) return (uint64_t)-EFAULT;
        if (vmm_copy_to_user(task_pml4(t), f->rdx, &info, sizeof(info)) != 0) return (uint64_t)-EFAULT;
        return 0;
    }
    /* Phase M3: framebuffer flip ioctl (request 0x4602) */
    if (file->ino->kind == INODE_CHRDEV && (file->ino->rdev >> 8) == 29 && req == FB_FLIP) {
        if (!t->cr3) return (uint64_t)-ENOSYS;
        struct fb_flip_user_k flip;
        if (!vmm_user_range_valid(t->cr3, f->rdx, sizeof(flip), 1)) return (uint64_t)-EFAULT;
        if (vmm_copy_from_user(task_pml4(t), f->rdx, &flip, sizeof(flip)) != 0)
            return (uint64_t)-EFAULT;
        uint64_t fbbase, fbsize;
        devfs_get_framebuffer(&fbbase, &fbsize, NULL, NULL, NULL, NULL);
        if (!fbbase || !fbsize) return (uint64_t)-EINVAL;
        uint32_t fbw = 0, fbh = 0, fbstride = 0;
        devfs_get_framebuffer(NULL, NULL, &fbw, &fbh, &fbstride, NULL);
        if (fbstride == 0) fbstride = fbw;
        /* tear=1: wait for the next vblank before the flip */
        if (flip.tear) {
            uint64_t start = g_timer_ticks;
            while (g_timer_ticks - start < 1)
                __asm__ volatile("pause");
        }
        /* Dirty rectangle: if dw/dh > 0, copy only that region */
        if (flip.dw > 0 && flip.dh > 0) {
            uint32_t x = flip.dx, y = flip.dy;
            uint32_t w = flip.dw, h = flip.dh;
            if (x + w > fbw) w = fbw - x;
            if (y + h > fbh) h = fbh - y;
            uint8_t *dst = (uint8_t *)(uintptr_t)(HHDM_BASE + fbbase);
            uint32_t src_stride = flip.stride ? flip.stride : w;
            uint8_t *src = (uint8_t *)(uintptr_t)flip.src;
            if (!vmm_user_range_valid(t->cr3, flip.src, (uint64_t)src_stride * h, 0))
                return (uint64_t)-EFAULT;
            for (uint32_t row = 0; row < h; row++) {
                if (vmm_copy_from_user(task_pml4(t), (uint64_t)(src + row * src_stride * 4),
                                       dst + (y + row) * fbstride * 4 + x * 4, w * 4) != 0)
                    return (uint64_t)-EFAULT;
            }
            return 0;
        }
        uint64_t copy = flip.len;
        if (copy > fbsize) copy = fbsize;
        if (copy && !vmm_user_range_valid(t->cr3, flip.src, copy, 0))
            return (uint64_t)-EFAULT;
        if (copy) {
            uint8_t *dst = (uint8_t *)(uintptr_t)(HHDM_BASE + fbbase);
            if (vmm_copy_from_user(task_pml4(t), flip.src, dst, (size_t)copy) != 0)
                return (uint64_t)-EFAULT;
        }
        return 0;
    }
    /* ---------------------------------------------------------- DRM ioctls */
    if (file->ino->kind == INODE_CHRDEV && (file->ino->rdev >> 8) == 29) {
        /* DRM device minor = 29 (same class as framebuffer). */
        uint64_t drm_req = req & 0x3F; /* DRM ioctl command number */

        if (drm_req == DRM_IOCTL_MODE_GETRESOURCES){
            struct drm_mode_card_res res;
            memset(&res, 0, sizeof(res));
            uint32_t conn_ids[KMS_MAX_CONNECTORS];
            uint32_t crtc_ids[KMS_MAX_CRTCS];
            uint32_t enc_ids[KMS_MAX_ENCODERS];
            uint32_t fb_ids[KMS_MAX_FBS];
            uint32_t nconn = KMS_MAX_CONNECTORS;
            uint32_t ncrtc = KMS_MAX_CRTCS;
            uint32_t nenc = KMS_MAX_ENCODERS;
            uint32_t nfb = KMS_MAX_FBS;
            int rc = kms_get_resources(conn_ids, crtc_ids, enc_ids, fb_ids,
                                       &nconn, &ncrtc, &nenc, &nfb);
            if (rc != 0) return (uint64_t)rc;
            res.count_connectors = nconn;
            res.count_crtcs = ncrtc;
            res.count_encoders = nenc;
            res.count_fbs = nfb;
            /* copy ID arrays */
            if (vmm_user_range_valid(t->cr3, f->rdx, sizeof(res), 1)){
                struct drm_mode_card_res *ru = (void *)(uintptr_t)f->rdx;
                ru->count_connectors = nconn;
                ru->count_crtcs = ncrtc;
                ru->count_encoders = nenc;
                ru->count_fbs = nfb;
                /* pointer fields - copy IDs inline */
                uint64_t conn_ptr = 0, crtc_ptr = 0, enc_ptr = 0, fb_ptr = 0;
                if (nconn && vmm_user_range_valid(t->cr3, (uint64_t)conn_ids,
                                                  nconn * 4, 0)){
                    vmm_copy_to_user(task_pml4(t), (uint64_t)conn_ids,
                                     conn_ids, nconn * 4);
                }
                (void)conn_ptr; (void)crtc_ptr; (void)enc_ptr; (void)fb_ptr;
            }
            return 0;
        }

        if (drm_req == DRM_IOCTL_MODE_GETCONNECTOR){
            struct drm_mode_get_connector gc;
            if (!vmm_user_range_valid(t->cr3, f->rdx, sizeof(gc), 1))
                return (uint64_t)-EFAULT;
            if (vmm_copy_from_user(task_pml4(t), f->rdx, &gc, sizeof(gc)) != 0)
                return (uint64_t)-EFAULT;
            struct kms_connector conn;
            int rc = kms_get_connector(gc.connector_id, &conn);
            if (rc != 0) return (uint64_t)rc;
            gc.connector_id = conn.id;
            gc.encoder_id = conn.encoder_id;
            gc.connector_type = conn.type;
            gc.connector_type_id = 0;
            gc.connection = conn.status;
            gc.mm_width = conn.width_mm;
            gc.mm_height = conn.height_mm;
            gc.count_modes = conn.count_modes;
            gc.count_props = 0;
            gc.count_encoders = 1;
            gc.count_valid_modes = 0;
            if (vmm_copy_to_user(task_pml4(t), f->rdx, &gc, sizeof(gc)) != 0)
                return (uint64_t)-EFAULT;
            return 0;
        }

        if (drm_req == DRM_IOCTL_MODE_GETCRTC){
            struct drm_mode_crtc cr;
            if (!vmm_user_range_valid(t->cr3, f->rdx, sizeof(cr), 1))
                return (uint64_t)-EFAULT;
            if (vmm_copy_from_user(task_pml4(t), f->rdx, &cr, sizeof(cr)) != 0)
                return (uint64_t)-EFAULT;
            struct kms_crtc kc;
            int rc = kms_get_crtc(cr.crtc_id, &kc);
            if (rc != 0) return (uint64_t)rc;
            cr.crtc_id = kc.id;
            cr.fb_id = kc.fb_id;
            cr.x = kc.x; cr.y = kc.y;
            cr.mode_valid = kc.enabled ? 1 : 0;
            cr.vblank_count = kc.vblank_count;
            memcpy(&cr.mode_info, &kc.mode, sizeof(struct drm_mode_modeinfo));
            if (vmm_copy_to_user(task_pml4(t), f->rdx, &cr, sizeof(cr)) != 0)
                return (uint64_t)-EFAULT;
            return 0;
        }

        if (drm_req == DRM_IOCTL_MODE_SETCRTC){
            struct drm_mode_crtc cr;
            if (!vmm_user_range_valid(t->cr3, f->rdx, sizeof(cr), 1))
                return (uint64_t)-EFAULT;
            if (vmm_copy_from_user(task_pml4(t), f->rdx, &cr, sizeof(cr)) != 0)
                return (uint64_t)-EFAULT;
            struct kms_mode km;
            memset(&km, 0, sizeof(km));
            memcpy(&km, &cr.mode_info, sizeof(struct drm_mode_modeinfo));
            km.hdisplay = cr.mode_info.hdisplay;
            km.vdisplay = cr.mode_info.vdisplay;
            km.vrefresh = cr.mode_info.vrefresh;
            km.type = cr.mode_info.type;
            int rc = kms_set_crtc(cr.crtc_id, cr.fb_id, cr.x, cr.y, &km);
            return (uint64_t)rc;
        }

        if (drm_req == DRM_IOCTL_MODE_ADDFB){
            struct drm_mode_addfb addfb;
            if (!vmm_user_range_valid(t->cr3, f->rdx, sizeof(addfb), 1))
                return (uint64_t)-EFAULT;
            if (vmm_copy_from_user(task_pml4(t), f->rdx, &addfb, sizeof(addfb)) != 0)
                return (uint64_t)-EFAULT;
            uint32_t fb_id = 0;
            int rc = kms_add_fb(addfb.handle, addfb.width, addfb.height,
                                addfb.pitch, addfb.bpp, &fb_id);
            if (rc != 0) return (uint64_t)rc;
            addfb.fb_id = fb_id;
            if (vmm_copy_to_user(task_pml4(t), f->rdx, &addfb, sizeof(addfb)) != 0)
                return (uint64_t)-EFAULT;
            return 0;
        }

        if (drm_req == DRM_IOCTL_MODE_PAGE_FLIP){
            struct drm_mode_mode_cmd flip;
            if (!vmm_user_range_valid(t->cr3, f->rdx, sizeof(flip), 1))
                return (uint64_t)-EFAULT;
            if (vmm_copy_from_user(task_pml4(t), f->rdx, &flip, sizeof(flip)) != 0)
                return (uint64_t)-EFAULT;
            int rc = kms_page_flip(flip.crtc_id, flip.fb_id, flip.flags);
            return (uint64_t)rc;
        }

        if (drm_req == DRM_IOCTL_WAIT_VBLANK){
            struct drm_wait_vblank wv;
            if (!vmm_user_range_valid(t->cr3, f->rdx, sizeof(wv), 1))
                return (uint64_t)-EFAULT;
            if (vmm_copy_from_user(task_pml4(t), f->rdx, &wv, sizeof(wv)) != 0)
                return (uint64_t)-EFAULT;
            uint32_t crtc_id = wv.request.type & 0xFF ? 1 : 1; /* only CRTC 1 */
            uint64_t target = 0;
            if (wv.request.type & DRM_VBLANK_RELATIVE){
                target = kms_vblank_count(crtc_id) + wv.request.sequence;
            } else {
                target = wv.request.sequence;
            }
            int rc = kms_wait_vblank(crtc_id, target);
            if (rc != 0) return (uint64_t)rc;
            wv.reply.type = 0;
            wv.reply.sequence = kms_vblank_count(crtc_id);
            if (vmm_copy_to_user(task_pml4(t), f->rdx, &wv, sizeof(wv)) != 0)
                return (uint64_t)-EFAULT;
            return 0;
        }
    }
    int is_console = (file->ino->kind == INODE_CHRDEV) &&
                     ((file->ino->rdev >> 8) == 5);
    if (!is_console) return (uint64_t)-ENOTTY;
    if (req == 0x5401) { /* TCGETS */
        unsigned char tio[36];
        memset(tio, 0, sizeof(tio));
        tio[12] = 0x0A; /* c_lflag: ICANON | ECHO */
        tio[23] = 1;    /* c_cc[VMIN] */
        if (!vmm_user_range_valid(t->cr3, f->rdx, sizeof(tio), 1))
            return (uint64_t)-EFAULT;
        if (vmm_copy_to_user(task_pml4(t), f->rdx, tio, sizeof(tio)) != 0)
            return (uint64_t)-EFAULT;
        return 0;
    }
    if (req == 0x5413) { /* TIOCGWINSZ */
        uint16_t ws[4] = {24, 80, 0, 0};
        if (!vmm_user_range_valid(t->cr3, f->rdx, sizeof(ws), 1))
            return (uint64_t)-EFAULT;
        if (vmm_copy_to_user(task_pml4(t), f->rdx, ws, sizeof(ws)) != 0)
            return (uint64_t)-EFAULT;
        return 0;
    }
    return (uint64_t)-ENOTTY;
}

struct dent_ctx {
    struct task *t;
    uint64_t uva;
    uint64_t buflen;
    uint64_t cookie;   /* file->pos: index to resume at */
    uint64_t idx;      /* running entry index */
    uint64_t written;
};

static int dent_cb(void *vctx, const char *name, uint64_t ino, uint8_t type) {
    struct dent_ctx *c = (struct dent_ctx *)vctx;
    uint64_t idx = c->idx++;
    if (idx < c->cookie) return 0;
    size_t nl = 0;
    while (name[nl]) nl++;
    uint64_t reclen = (19 + nl + 7) & ~7ULL;
    if (c->written + reclen > c->buflen) return 1; /* stop (buffer full) */
    unsigned char rec[280];
    memset(rec, 0, sizeof(rec));
    uint64_t *p64 = (uint64_t *)rec;
    p64[0] = ino;
    p64[1] = idx + 1; /* next cookie */
    uint16_t *p16 = (uint16_t *)(rec + 16);
    p16[0] = (uint16_t)reclen;
    rec[18] = type;
    memcpy(rec + 19, name, nl);
    if (vmm_copy_to_user(task_pml4(c->t), c->uva + c->written, rec,
                         (size_t)reclen) != 0)
        return 1;
    c->written += reclen;
    return 0;
}

static uint64_t sys_getdents64(struct task *t, struct user_context *f) {
    struct file *file = fd_get(t, (int)f->rdi);
    if (!file) return (uint64_t)-EBADF;
    if (!f->rdx) return 0;
    if (!vmm_user_range_valid(t->cr3, f->rsi, f->rdx, 1))
        return (uint64_t)-EFAULT;
    struct dent_ctx c;
    c.t = t;
    c.uva = f->rsi;
    c.buflen = f->rdx;
    c.cookie = file->pos;
    c.idx = 0;
    c.written = 0;
    int rc = vfs_readdir(t, file, dent_cb, &c);
    if (rc < 0 && c.written == 0) return neg_errno(rc);
    file->pos = c.idx;
    return c.written;
}

static uint64_t sys_getcwd_real(struct task *t, struct user_context *f) {
    const char *cwd = task_cwd(t);
    uint64_t need = 0;
    while (cwd[need]) need++;
    need += 1; /* NUL */
    if (!f->rdi || f->rsi < need) return (uint64_t)-ERANGE;
    if (!vmm_user_range_valid(t->cr3, f->rdi, need, 1))
        return (uint64_t)-EFAULT;
    if (vmm_copy_to_user(task_pml4(t), f->rdi, cwd, (size_t)need) != 0)
        return (uint64_t)-EFAULT;
    return need;
}

static uint64_t sys_chdir(struct task *t, struct user_context *f) {
    char path[VFS_PATH_MAX];
    if (copy_path_arg(t, f->rdi, path, sizeof(path)) != 0)
        return (uint64_t)-EFAULT;
    char abspath[VFS_PATH_MAX];
    struct inode *ino = vfs_lookup(t, -1, path, 0, 0, abspath,
                                   sizeof(abspath), NULL, NULL, 0);
    if (!ino) return (uint64_t)-ENOENT;
    int is_dir = ino->kind == INODE_DIR;
    inode_decref(ino);
    if (!is_dir) return (uint64_t)-ENOTDIR;
    int rc = task_set_cwd(t, abspath);
    return rc < 0 ? neg_errno(rc) : 0;
}

/* Resolve a path's absolute form + mount for mkdir/unlink/rename. */
static int resolve_for_mutation(struct task *t, const char *path,
                                char *abspath, size_t cap,
                                struct mount **mnt_out,
                                char *rel_buf, size_t rel_cap) {
    char norm[VFS_PATH_MAX];
    if (vfs_normalize(task_cwd(t), path, norm, sizeof(norm)) != 0)
        return -ENOENT;
    size_t n = 0;
    while (norm[n] && n + 1 < cap) { abspath[n] = norm[n]; n++; }
    abspath[n] = 0;
    const char *rel_tmp = NULL;
    *mnt_out = vfs_find_mount(abspath, &rel_tmp);
    if (!*mnt_out) return -ENOENT;
    if (rel_buf && rel_cap) {
        size_t rn = 0;
        while (rel_tmp && rel_tmp[rn] && rn + 1 < rel_cap) { rel_buf[rn] = rel_tmp[rn]; rn++; }
        rel_buf[rn] = 0;
    }
    return 0;
}

static uint64_t sys_mkdir(struct task *t, struct user_context *f) {
    char path[VFS_PATH_MAX];
    if (copy_path_arg(t, f->rdi, path, sizeof(path)) != 0)
        return (uint64_t)-EFAULT;
    char abspath[VFS_PATH_MAX];
    struct mount *mnt = NULL;
    char rel[VFS_PATH_MAX];
    rel[0] = 0;
    struct inode *existing = vfs_lookup(t, -1, path, 0, 0, abspath,
                                        sizeof(abspath), &mnt, rel,
                                        sizeof(rel));
    if (existing) {
        inode_decref(existing);
        return (uint64_t)-EEXIST;
    }
    if (resolve_for_mutation(t, path, abspath, sizeof(abspath), &mnt, rel,
                             sizeof(rel)) != 0)
        return (uint64_t)-ENOENT;
    if (!mnt->writable || !mnt->ops || !mnt->ops->mkdir)
        return (uint64_t)-EROFS;
    int rc = mnt->ops->mkdir(mnt, rel, f->rsi ? (uint32_t)f->rsi : 0755);
    return rc < 0 ? neg_errno(rc) : 0;
}

static uint64_t sys_unlink_common(struct task *t, struct user_context *f,
                                  int want_dir) {
    char path[VFS_PATH_MAX];
    if (copy_path_arg(t, f->rdi, path, sizeof(path)) != 0)
        return (uint64_t)-EFAULT;
    struct mount *mnt = NULL;
    char rel[VFS_PATH_MAX];
    rel[0] = 0;
    struct inode *ino = vfs_lookup(t, -1, path, 0, 0, NULL, 0, &mnt, rel,
                                   sizeof(rel));
    if (!ino) return (uint64_t)-ENOENT;
    int is_dir = ino->kind == INODE_DIR;
    if (want_dir && !is_dir) { inode_decref(ino); return (uint64_t)-ENOTDIR; }
    if (!want_dir && is_dir) { inode_decref(ino); return (uint64_t)-EISDIR; }
    if (!mnt->writable || !mnt->ops || !mnt->ops->unlink) {
        inode_decref(ino);
        return (uint64_t)-EROFS;
    }
    int rc = mnt->ops->unlink(mnt, rel);
    inode_decref(ino);
    return rc < 0 ? neg_errno(rc) : 0;
}

static uint64_t sys_rename(struct task *t, struct user_context *f) {
    char oldpath[VFS_PATH_MAX], newpath[VFS_PATH_MAX];
    if (copy_path_arg(t, f->rdi, oldpath, sizeof(oldpath)) != 0 ||
        copy_path_arg(t, f->rsi, newpath, sizeof(newpath)) != 0)
        return (uint64_t)-EFAULT;
    struct mount *omnt = NULL;
    char orel[VFS_PATH_MAX];
    orel[0] = 0;
    struct inode *ino = vfs_lookup(t, -1, oldpath, 0, 0, NULL, 0, &omnt, orel,
                                   sizeof(orel));
    if (!ino) return (uint64_t)-ENOENT;
    char nabs[VFS_PATH_MAX];
    struct mount *nmnt = NULL;
    char nrel[VFS_PATH_MAX];
    nrel[0] = 0;
    int rc = resolve_for_mutation(t, newpath, nabs, sizeof(nabs), &nmnt, nrel,
                                  sizeof(nrel));
    if (rc != 0) { inode_decref(ino); return neg_errno(rc); }
    if (nmnt != omnt) { inode_decref(ino); return (uint64_t)-EXDEV; }
    if (!omnt->writable || !omnt->ops || !omnt->ops->rename) {
        inode_decref(ino);
        return (uint64_t)-EROFS;
    }
    rc = omnt->ops->rename(omnt, orel, nrel);
    inode_decref(ino);
    return rc < 0 ? neg_errno(rc) : 0;
}

static uint64_t sys_stat_common(struct task *t, uint64_t pathva,
                                uint64_t bufva, int follow) {
    char path[VFS_PATH_MAX];
    if (copy_path_arg(t, pathva, path, sizeof(path)) != 0)
        return (uint64_t)-EFAULT;
    struct inode *ino = vfs_lookup_ex(t, -1, path, 0, 0, NULL, 0, NULL, NULL,
                                      0, follow);
    if (!ino) return (uint64_t)-ENOENT;
    uint64_t r = fill_stat(t, ino, bufva);
    inode_decref(ino);
    return r;
}

static uint64_t sys_symlink(struct task *t, struct user_context *f) {
    char target[VFS_PATH_MAX];
    char path[VFS_PATH_MAX];
    if (copy_path_arg(t, f->rdi, target, sizeof(target)) != 0 ||
        copy_path_arg(t, f->rsi, path, sizeof(path)) != 0)
        return (uint64_t)-EFAULT;
    char abspath[VFS_PATH_MAX];
    struct mount *mnt = NULL;
    const char *rel = NULL;
    char dummy[VFS_PATH_MAX];
    struct inode *existing = vfs_lookup(t, -1, path, 0, 0, abspath,
                                        sizeof(abspath), &mnt, NULL, 0);
    if (existing) {
        inode_decref(existing);
        return (uint64_t)-EEXIST;
    }
    size_t n = 0;
    while (abspath[n] && n + 1 < sizeof(abspath)) { dummy[n] = abspath[n]; n++; }
    dummy[n] = 0;
    if (!dummy[0]) {
        if (vfs_normalize(task_cwd(t), path, dummy, sizeof(dummy)) != 0)
            return (uint64_t)-ENOENT;
    }
    mnt = vfs_find_mount(dummy, &rel);
    if (!mnt || !mnt->writable || !mnt->ops || !mnt->ops->symlink)
        return (uint64_t)-EROFS;
    int rc = mnt->ops->symlink(mnt, rel, target);
    return rc < 0 ? neg_errno(rc) : 0;
}

static uint64_t sys_readlink_common(struct task *t, int dirfd, uint64_t pathva,
                                    uint64_t bufva, uint64_t bufsiz) {
    char path[VFS_PATH_MAX];
    if (copy_path_arg(t, pathva, path, sizeof(path)) != 0)
        return (uint64_t)-EFAULT;
    struct inode *ino = vfs_lookup_ex(t, dirfd, path, 0, 0, NULL, 0, NULL,
                                      NULL, 0, 0);
    if (!ino) return (uint64_t)-ENOENT;
    if (ino->kind != INODE_LINK || !ino->linkname || !bufsiz) {
        inode_decref(ino);
        return (uint64_t)-EINVAL;
    }
    uint64_t tl = 0;
    while (ino->linkname[tl]) tl++;
    uint64_t n = tl < bufsiz ? tl : bufsiz;
    int bad = !vmm_user_range_valid(t->cr3, bufva, n, 1) ||
              vmm_copy_to_user(task_pml4(t), bufva, ino->linkname,
                               (size_t)n) != 0;
    inode_decref(ino);
    return bad ? (uint64_t)-EFAULT : n;
}

struct kpollfd {
    int32_t fd;
    int16_t events;
    int16_t revents;
};
_Static_assert(sizeof(struct kpollfd) == 8, "pollfd layout");

#define POLLIN_  0x001
#define POLLOUT_ 0x004
#define POLLERR_ 0x008
#define POLLHUP_ 0x010
#define POLLNVAL_ 0x020

static int poll_one(struct file *file, short events, short *rev) {
    *rev = 0;
    if (!file || !file->ino) { *rev = POLLNVAL_; return 1; }
    switch (file->ino->kind) {
    case INODE_PIPE:
        return pipe_poll(file, events, rev);
    case INODE_EVENTFD:
    case INODE_EPOLL:
        return eventpoll_poll(file, events, rev);
    case INODE_CHRDEV: {
        uint64_t major = file->ino->rdev >> 8;
        uint64_t minor = file->ino->rdev & 0xFF;
        short r = 0;
        if (major == 1 && minor == 3) r = POLLIN_ | POLLOUT_;          /* null */
        else if (major == 1 && minor == 5) r = POLLIN_ | POLLOUT_;     /* zero */
        else if (major == 1 && minor == 7) r = POLLIN_;                /* full */
        else if (major == 5) {                                         /* console/tty */
            if (serial_rx_ready()) r |= POLLIN_;
            r |= POLLOUT_;
        }
        *rev = r;
        return r != 0;
    }
    default:
        *rev = (short)events;
        return 1;
    }
}

static uint64_t sys_poll(struct task *t, struct user_context *f) {
    uint64_t nfds = f->rsi;
    int64_t timeout_ms = (int64_t)(int32_t)f->rdx;
    if (nfds > 128) return (uint64_t)-EINVAL;
    if (nfds == 0) {
        if (timeout_ms > 0) sched_sleep_ticks((uint64_t)(timeout_ms / 10 + 1));
        return 0;
    }
    if (!vmm_user_range_valid(t->cr3, f->rdi, nfds * 8, 0))
        return (uint64_t)-EFAULT;
    struct kpollfd pf[128];
    if (vmm_copy_from_user(task_pml4(t), f->rdi, pf,
                           (size_t)(nfds * 8)) != 0)
        return (uint64_t)-EFAULT;
    uint64_t deadline = 0;
    if (timeout_ms > 0)
        deadline = g_timer_ticks + (uint64_t)(timeout_ms / 10 + 1);
    for (;;) {
        int ready = 0;
        for (uint64_t i = 0; i < nfds; i++) {
            pf[i].revents = 0;
            if (pf[i].fd < 0) continue;
            struct file *file = fd_get(t, pf[i].fd);
            short rev = 0;
            if (file && poll_one(file, pf[i].events, &rev)) ready++;
            pf[i].revents = rev;
        }
        if (ready > 0 || timeout_ms == 0) break;
        if (timeout_ms > 0 && g_timer_ticks >= deadline) break;
        sched_yield();
    }
    int ready = 0;
    for (uint64_t i = 0; i < nfds; i++) if (pf[i].revents) ready++;
    if (vmm_copy_to_user(task_pml4(t), f->rdi, pf, (size_t)(nfds * 8)) != 0)
        return (uint64_t)-EFAULT;
    return (uint64_t)ready;
}

static uint64_t sys_fcntl(struct task *t, struct user_context *f) {
    int fd = (int)f->rdi;
    uint64_t cmd = f->rsi;
    struct file *file = fd_get(t, fd);
    if (!file) return (uint64_t)-EBADF;
    switch (cmd) {
    case 0:   /* F_DUPFD */
    case 1030: { /* F_DUPFD_CLOEXEC */
        int r = fd_dup(t, fd, (int)f->rdx);
        return r < 0 ? neg_errno(r) : (uint64_t)r;
    }
    case 1: return 0; /* F_GETFD */
    case 2: return 0; /* F_SETFD */
    case 3: return (uint64_t)(file->flags & (O_ACCMODE | O_APPEND | O_NONBLOCK));
    case 4: { /* F_SETFL */
        file->flags = (file->flags & ~(O_APPEND | O_NONBLOCK)) |
                      ((int)f->rdx & (O_APPEND | O_NONBLOCK));
        return 0;
    }
    default:
        return (uint64_t)-EINVAL;
    }
}

static uint64_t sys_pipe_common(struct task *t, struct user_context *f,
                                int with_flags) {
    int flags = with_flags ? (int)f->rsi : 0;
    if (flags & ~(O_NONBLOCK | O_CLOEXEC)) return (uint64_t)-EINVAL;
    if (!vmm_user_range_valid(t->cr3, f->rdi, 8, 1))
        return (uint64_t)-EFAULT;
    int fds[2];
    int rc = vfs_pipe(t, fds, flags);
    if (rc < 0) return neg_errno(rc);
    if (vmm_copy_to_user(task_pml4(t), f->rdi, fds, sizeof(fds)) != 0)
        return (uint64_t)-EFAULT;
    return 0;
}

static uint64_t sys_brk(struct task *t, struct user_context *f) {
    if (!t->cr3) return (uint64_t)-ENOMEM;
    uint64_t req = f->rdi;
    if (req == 0) return t->brk;
    if (req < t->brk_start) return t->brk;
    if (req - t->brk_start > MAX_BRK_GROWTH) return t->brk;

    uint64_t old_end = align_up(t->brk, PAGE_SIZE);
    uint64_t new_end = align_up(req, PAGE_SIZE);
    uint64_t *pml4 = task_pml4(t);
    if (new_end > old_end) {
        for (uint64_t va = old_end; va < new_end; va += PAGE_SIZE)
            if (vmm_map_user_page(pml4, va, PTE_WRITE | PTE_NX) != 0) return t->brk;
    } else if (new_end < old_end) {
        for (uint64_t va = new_end; va < old_end; va += PAGE_SIZE)
            vmm_unmap_user_page(pml4, va);
    }
    t->brk = req;
    return req;
}

static int range_used(struct task *t, uint64_t base, uint64_t len) {
    uint64_t end = base + len;
    for (struct user_vma *v = t->vmas; v; v = v->next) {
        uint64_t ve = v->base + v->len;
        if (base < ve && end > v->base) return 1;
    }
    uint64_t *pml4 = task_pml4(t);
    for (uint64_t va = base; va < end; va += PAGE_SIZE)
        if (vmm_user_va_to_phys(pml4, va)) return 1;
    return 0;
}

static uint64_t do_mmap(struct task *t, uint64_t addr, uint64_t len,
                        int prot, int flags, int fd, uint64_t off) {
    if (!t->cr3 || !len) return (uint64_t)-EINVAL;
    if (prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) return (uint64_t)-EINVAL;
    if ((prot & PROT_WRITE) && (prot & PROT_EXEC)) return (uint64_t)-EPERM; /* W^X */
    uint64_t map_len = align_up(len, PAGE_SIZE);
    int file_backed = !(flags & MAP_ANONYMOUS);

    struct file *file = NULL;
    int shared_file = 0;
    if (file_backed) {
        file = fd_get(t, fd);
        if (!file || !file->ino) return (uint64_t)-EBADF;
        if (flags & MAP_SHARED) {
            /* Shared file mappings require an fs-level mmap op that owns
             * the backing frames (shmfs /dev/shm, future IPC grants). */
            if (!file->ino->ops || !file->ino->ops->mmap)
                return (uint64_t)-ENODEV;
            if (off & (PAGE_SIZE - 1)) return (uint64_t)-EINVAL;
            shared_file = 1;
        }
    }

    uint64_t base;
    if (flags & MAP_FIXED) {
        base = align_down(addr, PAGE_SIZE);
        if (base == 0 || base >= 0x0000800000000000ULL) return (uint64_t)-EINVAL;
    } else {
        base = align_up(addr ? addr : next_mmap_va, PAGE_SIZE);
        if (base < USER_MMAP_BASE) base = USER_MMAP_BASE;
        while (range_used(t, base, map_len)) base += PAGE_SIZE;
        if (base + map_len >= 0x0000800000000000ULL) return (uint64_t)-ENOMEM;
        next_mmap_va = base + map_len;
    }
    if ((flags & MAP_FIXED) == 0 && range_used(t, base, map_len)) return (uint64_t)-ENOMEM;

    if (shared_file) {
        /* Filesystem owns the backing frames and inserts external PTEs. */
        int rc = file->ino->ops->mmap(file, t, base, map_len, off, prot);
        if (rc != 0) return neg_errno(rc);
        if (task_add_vma(t, base, map_len, (uint64_t)prot, VMA_SHARED) != 0)
            return (uint64_t)-ENOMEM;
        serial_write("[mm] mmap "); serial_write_hex64(base);
        serial_write(" len="); serial_write_hex64(map_len);
        serial_write(" shared-file ino=");
        serial_write_hex64(file->ino->ino);
        serial_write("\n");
        return base;
    }

    uint64_t pte_flags = 0;
    if ((prot & PROT_WRITE) || file_backed) pte_flags |= PTE_WRITE; /* writable during file load */
    if (prot & PROT_EXEC) pte_flags &= ~PTE_NX; /* executable: NX must be clear */
    else pte_flags |= PTE_NX;

    uint64_t *pml4 = task_pml4(t);
    for (uint64_t va = base; va < base + map_len; va += PAGE_SIZE)
        if (vmm_map_user_page(pml4, va, pte_flags) != 0) return (uint64_t)-ENOMEM;

    if (file_backed) {
        /* Read file contents into mapping (private copy). */
        uint64_t old_pos = file->pos;
        file->pos = off;
        uint64_t copied = 0;
        while (copied < len) {
            size_t got = 0;
            char tmp[512];
            size_t want = (size_t)(len - copied);
            if (want > sizeof(tmp)) want = sizeof(tmp);
            int r = vfs_read(file, tmp, want, &got);
            if (r < 0 || got == 0) break;
            /* copy to user pages */
            if (vmm_copy_to_user(pml4, base + copied, tmp, got) != 0) { file->pos = old_pos; return (uint64_t)-EFAULT; }
            copied += got;
        }
        file->pos = old_pos;
        /* TODO: tighten to requested prot (drop WRITE) when page-table update helper exists */
    }

    if (task_add_vma(t, base, map_len, (uint64_t)prot, VMA_ANON) != 0)
        return (uint64_t)-ENOMEM;
    serial_write("[mm] mmap "); serial_write_hex64(base);
    serial_write(" len="); serial_write_hex64(map_len);
    if (file_backed) serial_write(" file");
    serial_write("\n");
    return base;
}

/* Rebuild the VMA list with [addr, end) removed, splitting partially
 * overlapped VMAs into the surviving sub-ranges. */
static void vmas_trim_range(struct task *t, uint64_t addr, uint64_t end) {
    struct user_vma *kept = NULL;
    struct user_vma **tail = &kept;
    for (struct user_vma *v = t->vmas; v; ) {
        struct user_vma *next = v->next;
        uint64_t ve = v->base + v->len;
        if (end <= v->base || addr >= ve) {
            *tail = v;
            tail = &v->next;
            v = next;
            continue;
        }
        /* Overlapping VMA: keep the parts outside [addr, end). */
        if (addr > v->base) {
            uint64_t le = (addr < ve) ? addr : ve;
            struct user_vma *h = (struct user_vma *)kmalloc(sizeof(*h));
            if (h) {
                h->base = v->base;
                h->len = le - v->base;
                h->flags = v->flags;
                h->kind = v->kind;
                h->next = NULL;
                *tail = h;
                tail = &h->next;
            }
        }
        if (end < ve) {
            uint64_t re = (end > v->base) ? end : v->base;
            struct user_vma *h = (struct user_vma *)kmalloc(sizeof(*h));
            if (h) {
                h->base = re;
                h->len = ve - re;
                h->flags = v->flags;
                h->kind = v->kind;
                h->next = NULL;
                *tail = h;
                tail = &h->next;
            }
        }
        kfree(v);
        v = next;
    }
    t->vmas = kept;
}

static uint64_t sys_munmap(struct task *t, uint64_t addr, uint64_t len) {
    if (!t->cr3 || !len || (addr & ~PAGE_MASK)) return (uint64_t)-EINVAL;
    len = align_up(len, PAGE_SIZE);
    uint64_t end = addr + len;
    uint64_t *pml4 = task_pml4(t);
    for (uint64_t va = addr; va < end; va += PAGE_SIZE)
        if (vmm_unmap_user_page(pml4, va) != 0) return (uint64_t)-EINVAL;

    /* Release page-grant leases for any grant pages in this range.  The
     * PTEs are already cleared above; external frames were not freed. */
    ipc_grant_note_unmap(t, addr, len);
    vmas_trim_range(t, addr, end);
    return 0;
}

/* ---- Hybrid IPC syscalls (extension 444-452; see kernel/ipc.h) ---- */

static uint64_t sys_ipc_endpoint_create(struct task *t) {
    int rc = ipc_endpoint_create(t);
    return rc < 0 ? neg_errno(rc) : (uint64_t)(uint32_t)rc;
}

static uint64_t sys_ipc_handle_close(struct task *t, uint64_t handle) {
    int rc = ipc_handle_close(t, handle);
    return rc < 0 ? neg_errno(rc) : 0;
}

static uint64_t sys_ipc_send(struct task *t, struct user_context *f) {
    struct ipc_msg msg;
    if (!vmm_user_range_valid(t->cr3, f->rsi, sizeof(msg), 0))
        return (uint64_t)-EFAULT;
    if (vmm_copy_from_user(task_pml4(t), f->rsi, &msg, sizeof(msg)) != 0)
        return (uint64_t)-EFAULT;
    int rc = ipc_send(t, f->rdi, &msg, (uint32_t)f->rdx);
    return rc < 0 ? neg_errno(rc) : 0;
}

static uint64_t sys_ipc_recv(struct task *t, struct user_context *f) {
    struct ipc_msg msg;
    int rc = ipc_recv(t, f->rdi, &msg, (uint32_t)f->rdx);
    if (rc < 0) return neg_errno(rc);
    if (!vmm_user_range_valid(t->cr3, f->rsi, sizeof(msg), 1))
        return (uint64_t)-EFAULT;
    if (vmm_copy_to_user(task_pml4(t), f->rsi, &msg, sizeof(msg)) != 0)
        return (uint64_t)-EFAULT;
    return 0;
}

static uint64_t sys_ipc_grant_create(struct task *t, struct user_context *f) {
    int rc = ipc_grant_create(t, f->rdi, (uint32_t)f->rsi);
    return rc < 0 ? neg_errno(rc) : (uint64_t)(uint32_t)rc;
}

static uint64_t sys_ipc_grant_info(struct task *t, struct user_context *f) {
    struct ipc_grant_info info;
    int rc = ipc_grant_info(t, f->rdi, &info);
    if (rc < 0) return neg_errno(rc);
    if (!vmm_user_range_valid(t->cr3, f->rsi, sizeof(info), 1))
        return (uint64_t)-EFAULT;
    if (vmm_copy_to_user(task_pml4(t), f->rsi, &info, sizeof(info)) != 0)
        return (uint64_t)-EFAULT;
    return 0;
}

static uint64_t sys_ipc_grant_revoke(struct task *t, struct user_context *f) {
    int rc = ipc_grant_revoke(t, f->rdi);
    return rc < 0 ? neg_errno(rc) : 0;
}

static uint64_t sys_ipc_grant_map_common(struct task *t,
                                         struct user_context *f,
                                         int by_token) {
    uint64_t key = f->rdi;
    uint64_t addr = f->rsi;
    uint64_t len = f->rdx;
    int prot = (int)f->r10;
    if (!t->cr3 || !len) return (uint64_t)-EINVAL;
    if (prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) return (uint64_t)-EINVAL;
    if ((prot & PROT_WRITE) && (prot & PROT_EXEC)) return (uint64_t)-EPERM;
    uint64_t map_len = align_up(len, PAGE_SIZE);

    uint64_t base = align_up(addr ? addr : next_mmap_va, PAGE_SIZE);
    if (base < USER_MMAP_BASE) base = USER_MMAP_BASE;
    while (range_used(t, base, map_len)) base += PAGE_SIZE;
    if (base >= 0x0000800000000000ULL || base + map_len < base ||
        base + map_len >= 0x0000800000000000ULL)
        return (uint64_t)-ENOMEM;

    int rc = by_token ? ipc_grant_map_token(t, key, base, map_len,
                                            (uint32_t)prot)
                      : ipc_grant_map_handle(t, key, base, map_len,
                                             (uint32_t)prot);
    if (rc != 0) return neg_errno(rc);
    if (task_add_vma(t, base, map_len, (uint64_t)prot, VMA_SHARED) != 0) {
        uint64_t *pml4 = task_pml4(t);
        for (uint64_t va = base; va < base + map_len; va += PAGE_SIZE)
            vmm_unmap_user_page(pml4, va);
        ipc_grant_note_unmap(t, base, map_len);
        return (uint64_t)-ENOMEM;
    }
    next_mmap_va = base + map_len;
    serial_write("[ipc] grant mmap ");
    serial_write_hex64(base);
    serial_write(" len=");
    serial_write_hex64(map_len);
    if (by_token) serial_write(" token");
    serial_write("\n");
    return base;
}

static uint64_t sys_mprotect(struct task *t, uint64_t addr, uint64_t len,
                             uint64_t prot) {
    if (!t->cr3 || !len || (addr & ~PAGE_MASK)) return (uint64_t)-EINVAL;
    if (prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) return (uint64_t)-EINVAL;
    if ((prot & PROT_WRITE) && (prot & PROT_EXEC)) return (uint64_t)-EPERM; /* W^X */
    uint64_t pte = 0;
    if (prot & PROT_WRITE) pte |= PTE_WRITE;
    if (!(prot & PROT_EXEC)) pte |= PTE_NX;
    if (vmm_protect_user_range(task_pml4(t), addr, align_up(len, PAGE_SIZE), pte) != 0)
        return (uint64_t)-EFAULT;
    for (struct user_vma *v = t->vmas; v; v = v->next) {
        uint64_t ve = v->base + v->len;
        if (addr < ve && addr + len > v->base) v->flags = prot;
    }
    return 0;
}

static uint64_t sys_execve(struct task *t, struct user_context *f) {
    char path[128];
    if (copy_user_string(t, f->rdi, path, sizeof(path)) <= 0) return (uint64_t)-EFAULT;

    /* Copy argv/envp from the old user address space before switching CR3. */
    char argv_buf[32][128];
    char envp_buf[32][128];
    int argc = 0;
    int envc = 0;
    memset(argv_buf, 0, sizeof(argv_buf));
    memset(envp_buf, 0, sizeof(envp_buf));
    if (f->rsi) {
        for (int i = 0; i < 32; i++) {
            uint64_t ptr = 0;
            if (!vmm_user_range_valid(t->cr3, f->rsi + (uint64_t)i * 8, 8, 0)) break;
            vmm_copy_from_user(task_pml4(t), f->rsi + (uint64_t)i * 8, &ptr, 8);
            if (!ptr) break;
            if (copy_user_string(t, ptr, argv_buf[i], sizeof(argv_buf[i])) <= 0) {
                /* copy what we got */
                argv_buf[i][sizeof(argv_buf[i]) - 1] = 0;
            }
            argc++;
        }
    }
    if (f->rdx) {
        for (int i = 0; i < 32; i++) {
            uint64_t ptr = 0;
            if (!vmm_user_range_valid(t->cr3, f->rdx + (uint64_t)i * 8, 8, 0)) break;
            vmm_copy_from_user(task_pml4(t), f->rdx + (uint64_t)i * 8, &ptr, 8);
            if (!ptr) break;
            if (copy_user_string(t, ptr, envp_buf[i], sizeof(envp_buf[i])) <= 0)
                envp_buf[i][sizeof(envp_buf[i]) - 1] = 0;
            envc++;
        }
    }
    if (argc == 0) {
        /* Ensure argv[0] is the path. */
        size_t n = strlen(path); if (n >= sizeof(argv_buf[0])) n = sizeof(argv_buf[0]) - 1;
        memcpy(argv_buf[0], path, n); argv_buf[0][n] = 0; argc = 1;
    }

    const uint8_t *image = NULL;
    size_t size = 0;
    struct file *vf_exec = NULL;
    if (!initramfs_lookup(path, &image, &size)) {
        /* Fall back to VFS (ramfs/tmp, ext2 /mnt, fat /fat, etc.). */
        int err = 0;
        vf_exec = vfs_open(t, -1, path, O_RDONLY, 0, &err);
        if (!vf_exec) { serial_write("[exec] open fail "); serial_write(path); serial_write(" err="); serial_write_dec64((uint64_t)(-err)); serial_write("\n"); return neg_errno(err ? err : -ENOENT); }
        if (vf_exec->ino->kind != INODE_FILE || vf_exec->ino->size > 256ULL * 1024 * 1024) {
            serial_write("[exec] bad kind/size kind="); serial_write_dec64(vf_exec->ino->kind); serial_write(" size="); serial_write_dec64(vf_exec->ino->size); serial_write("\n");
            file_decref(vf_exec);
            return (uint64_t)-EINVAL;
        }
        size = (size_t)vf_exec->ino->size;
    }

    uint64_t *new_pml4 = vmm_new_user_pml4();
    if (!new_pml4) {
        serial_write("[exec] no pml4\n");
        if (vf_exec) file_decref(vf_exec);
        return (uint64_t)-ENOMEM;
    }
    struct elf_image img;
    memset(&img, 0, sizeof(img));
    int load_rc;
    if (vf_exec) {
        /* Mach-O/FAT detection: try the Mach-O loader for Mach-O magic. */
        uint8_t magic4[4] = {0}; size_t gotm = 0; vf_exec->pos = 0;
        int is_macho = 0;
        if (vfs_read(vf_exec, magic4, 4, &gotm) == 0 && gotm >= 4) {
            uint32_t m = (uint32_t)magic4[0] | ((uint32_t)magic4[1]<<8) | ((uint32_t)magic4[2]<<16) | ((uint32_t)magic4[3]<<24);
            uint32_t m2 = (uint32_t)magic4[3] | ((uint32_t)magic4[2]<<8) | ((uint32_t)magic4[1]<<16) | ((uint32_t)magic4[0]<<24);
            if (m == 0xFEEDFACFU || m == 0xFEEDFACEU || m == 0xCAFEBABEU || m == 0xBEBAFECAU ||
                m2 == 0xFEEDFACFU || m2 == 0xFEEDFACEU || m2 == 0xCAFEBABEU) {
                is_macho = 1;
                t->is_macho = 1;
            }
        }
        if (is_macho) {
            struct macho_image mimg;
            memset(&mimg, 0, sizeof(mimg));
            if (macho_load_user_from_vfs(new_pml4, vf_exec, size, &mimg) != 0) {
                serial_write("[exec] macho load failed path="); serial_write(path); serial_write("\n");
                file_decref(vf_exec);
                vmm_destroy_user_pml4(new_pml4);
                return (uint64_t)-8; /* ENOEXEC */
            }
            /* Adopt the Mach-O image into img (the post-load code only
             * uses entry, user_stack_top, brk_start and interp). */
            img.entry = mimg.entry;
            img.user_stack_top = mimg.user_stack_top;
            img.brk_start = mimg.brk_start;
            img.phdr_vaddr = 0;
            img.phnum = 0;
            memset(img.interp, 0, sizeof(img.interp));
            file_decref(vf_exec);
            load_rc = 0;
        } else {
            vf_exec->pos = 0;
            serial_write("[exec] loading vfs elf size="); serial_write_dec64(size); serial_write("\n");
            load_rc = elf_load_user_from_vfs(new_pml4, vf_exec, size, &img);
            file_decref(vf_exec);
        }
    } else {
        /* initramfs path: Mach-O detection on the in-memory image. */
        {
            const uint8_t *p4 = (const uint8_t *)image;
            uint32_t m = (p4 && size >= 4)
                ? ((uint32_t)p4[0] | ((uint32_t)p4[1]<<8) | ((uint32_t)p4[2]<<16) | ((uint32_t)p4[3]<<24))
                : 0;
            if (m == 0xFEEDFACFU || m == 0xFEEDFACEU || m == 0xCAFEBABEU || m == 0xBEBAFECAU) {
                struct macho_image mimg;
                memset(&mimg, 0, sizeof(mimg));
                if (macho_load_user_from_image(new_pml4, image, size, &mimg) != 0) {
                    serial_write("[exec] macho load failed path="); serial_write(path); serial_write("\n");
                    vmm_destroy_user_pml4(new_pml4);
                    return (uint64_t)-8; /* ENOEXEC */
                }
                img.entry = mimg.entry;
                img.user_stack_top = mimg.user_stack_top;
                img.brk_start = mimg.brk_start;
                img.phdr_vaddr = 0;
                img.phnum = 0;
                memset(img.interp, 0, sizeof(img.interp));
                t->is_macho = 1;
                load_rc = 0;
            } else {
                load_rc = elf_load_user_into(new_pml4, image, size, &img);
            }
        }
    }
    if (load_rc != 0) {
        serial_write("[exec] elf load failed rc="); serial_write_dec64((uint64_t)(int64_t)load_rc); serial_write(" path="); serial_write(path); serial_write("\n");
        vmm_destroy_user_pml4(new_pml4);
        return (uint64_t)-EINVAL;
    }
    /* Dynamic ELF: load the PT_INTERP interpreter into the same address
     * space at ELF_INTERP_BIAS and start at its entry point. The main
     * image, its brk_start and (for static binaries) the entry point are
     * unchanged, so the static path behaves exactly as before. */
    uint64_t dyn_entry = 0;
    uint64_t dyn_base = 0;
    int is_dynamic = 0;
    if (img.interp[0]) {
        int err = 0;
        struct file *vf_interp = vfs_open(t, -1, img.interp, O_RDONLY, 0, &err);
        if (!vf_interp) {
            serial_write("[exec] PT_INTERP open fail "); serial_write(img.interp);
            serial_write(" err="); serial_write_dec64((uint64_t)(-err)); serial_write("\n");
            vmm_destroy_user_pml4(new_pml4);
            return err ? neg_errno(err) : (uint64_t)-ENOENT;
        }
        if (vf_interp->ino->kind != INODE_FILE ||
            vf_interp->ino->size > 256ULL * 1024 * 1024) {
            serial_write("[exec] PT_INTERP bad kind/size\n");
            file_decref(vf_interp);
            vmm_destroy_user_pml4(new_pml4);
            return (uint64_t)-EINVAL;
        }
        struct elf_image iimg;
        int irc = elf_load_interp_into(new_pml4, vf_interp,
                                       (size_t)vf_interp->ino->size, &iimg);
        file_decref(vf_interp);
        if (irc != 0) {
            serial_write("[exec] PT_INTERP load failed path="); serial_write(img.interp); serial_write("\n");
            vmm_destroy_user_pml4(new_pml4);
            return (uint64_t)-8; /* ENOEXEC */
        }
        dyn_entry = iimg.entry;
        dyn_base = iimg.load_bias;
        is_dynamic = 1;
        serial_write("[exec] PT_INTERP="); serial_write(img.interp);
        serial_write(" base="); serial_write_hex64(dyn_base);
        serial_write(" entry="); serial_write_hex64(dyn_entry); serial_write("\n");
    }

    /* The load succeeded: drop page-grant mapping leases tied to the old
     * address space before it is destroyed below.  Capability handles
     * intentionally survive exec. */
    ipc_task_before_exec(t);

    uint64_t old_cr3 = t->cr3;
    uint64_t new_cr3 = vmm_virt_to_phys(new_pml4);
    t->cr3 = new_cr3;
    wrcr3(new_cr3);
    if (old_cr3) vmm_destroy_user_pml4((uint64_t *)(HHDM_BASE + old_cr3));
    task_free_vmas(t);
    t->brk_start = img.brk_start;
    t->brk = img.brk_start;
    t->brk_limit = img.brk_start + MAX_BRK_GROWTH;
    t->user_stack_top = img.user_stack_top;
    { size_t n=strlen(path); if(n>=sizeof(t->exe_path)) n=sizeof(t->exe_path)-1; memcpy(t->exe_path,path,n); t->exe_path[n]=0; }

    /* Build initial user stack: argc, argv[], NULL, envp[], NULL, strings. */
    uint64_t sp = img.user_stack_top;
    uint64_t argv_ptrs[33];
    uint64_t envp_ptrs[33];
    for (int i = envc - 1; i >= 0; i--) {
        size_t len = strlen(envp_buf[i]) + 1;
        sp -= len;
        vmm_copy_to_user(new_pml4, sp, envp_buf[i], len);
        envp_ptrs[i] = sp;
    }
    envp_ptrs[envc] = 0;
    for (int i = argc - 1; i >= 0; i--) {
        size_t len = strlen(argv_buf[i]) + 1;
        sp -= len;
        vmm_copy_to_user(new_pml4, sp, argv_buf[i], len);
        argv_ptrs[i] = sp;
    }
    argv_ptrs[argc] = 0;
    /* Strings referenced from auxv (AT_EXECFN / AT_RANDOM). */
    uint64_t execfn_va = 0;
    uint64_t random_va = 0;
    if (is_dynamic) {
        uint8_t rnd[16];
        for (int i = 0; i < 16; i++) {
            random_state = random_state * 6364136223846793005ULL + 1442695040888963407ULL;
            rnd[i] = (uint8_t)(random_state >> 56);
        }
        sp -= sizeof(rnd);
        vmm_copy_to_user(new_pml4, sp, rnd, sizeof(rnd));
        random_va = sp;
        size_t plen = strlen(path) + 1;
        sp -= plen;
        vmm_copy_to_user(new_pml4, sp, path, plen);
        execfn_va = sp;
    }
    /* auxv pairs: static keeps the historical {AT_PAGESZ, AT_NULL};
     * dynamic adds what ld.so needs (AT_PHDR/PHENT/PHNUM/BASE/ENTRY/...). */
    uint64_t auxv_pairs[20][2];
    int naux = 0;
    if (is_dynamic) {
        auxv_pairs[naux][0] = 3;  auxv_pairs[naux][1] = img.phdr_vaddr; naux++; /* AT_PHDR */
        auxv_pairs[naux][0] = 4;  auxv_pairs[naux][1] = 56; naux++;             /* AT_PHENT (ELF64 phdr) */
        auxv_pairs[naux][0] = 5;  auxv_pairs[naux][1] = img.phnum; naux++;      /* AT_PHNUM */
        auxv_pairs[naux][0] = 6;  auxv_pairs[naux][1] = PAGE_SIZE; naux++;      /* AT_PAGESZ */
        auxv_pairs[naux][0] = 7;  auxv_pairs[naux][1] = dyn_base; naux++;       /* AT_BASE */
        auxv_pairs[naux][0] = 9;  auxv_pairs[naux][1] = img.entry; naux++;      /* AT_ENTRY */
        if (execfn_va) { auxv_pairs[naux][0] = 31; auxv_pairs[naux][1] = execfn_va; naux++; } /* AT_EXECFN */
        if (random_va) { auxv_pairs[naux][0] = 25; auxv_pairs[naux][1] = random_va; naux++; } /* AT_RANDOM */
        auxv_pairs[naux][0] = 11; auxv_pairs[naux][1] = 0; naux++; /* AT_UID */
        auxv_pairs[naux][0] = 12; auxv_pairs[naux][1] = 0; naux++; /* AT_EUID */
        auxv_pairs[naux][0] = 13; auxv_pairs[naux][1] = 0; naux++; /* AT_GID */
        auxv_pairs[naux][0] = 14; auxv_pairs[naux][1] = 0; naux++; /* AT_EGID */
        auxv_pairs[naux][0] = 16; auxv_pairs[naux][1] = 0; naux++; /* AT_HWCAP (conservative) */
        auxv_pairs[naux][0] = 17; auxv_pairs[naux][1] = 100; naux++; /* AT_CLKTCK */
        auxv_pairs[naux][0] = 26; auxv_pairs[naux][1] = 0; naux++; /* AT_SECURE */
    } else {
        auxv_pairs[naux][0] = 6; auxv_pairs[naux][1] = PAGE_SIZE; naux++; /* AT_PAGESZ */
    }
    sp &= ~15ULL;
    /* Final rsp 16-byte aligned: argc + argv + NULL + envp + NULL + auxv. */
    {
        uint64_t entries = 3ULL + (uint64_t)argc + (uint64_t)envc +
                           2ULL * (uint64_t)naux + 2ULL; /* + AT_NULL pair */
        if ((sp - entries * 8) & 0xFULL) sp -= 8;
    }
    /* auxv (pushed in reverse; AT_NULL terminator first) */
    sp -= 8; { uint64_t z = 0; vmm_copy_to_user(new_pml4, sp, &z, 8); }
    sp -= 8; { uint64_t z = 0; vmm_copy_to_user(new_pml4, sp, &z, 8); }
    for (int i = naux - 1; i >= 0; i--) {
        sp -= 8; vmm_copy_to_user(new_pml4, sp, &auxv_pairs[i][1], 8);
        sp -= 8; vmm_copy_to_user(new_pml4, sp, &auxv_pairs[i][0], 8);
    }
    /* envp NULL */
    sp -= 8; { uint64_t z = 0; vmm_copy_to_user(new_pml4, sp, &z, 8); }
    for (int i = envc - 1; i >= 0; i--) { sp -= 8; vmm_copy_to_user(new_pml4, sp, &envp_ptrs[i], 8); }
    /* argv NULL */
    sp -= 8; { uint64_t z = 0; vmm_copy_to_user(new_pml4, sp, &z, 8); }
    for (int i = argc - 1; i >= 0; i--) { sp -= 8; vmm_copy_to_user(new_pml4, sp, &argv_ptrs[i], 8); }
    uint64_t argc64 = (uint64_t)argc;
    sp -= 8; vmm_copy_to_user(new_pml4, sp, &argc64, 8);

    /* execve resets the user register state. */
    f->rax = 0;
    f->rbx = f->rdx = f->rsi = f->rdi = f->rbp = 0;
    f->r8 = f->r9 = f->r10 = f->r12 = f->r13 = f->r14 = f->r15 = 0;
    f->rip = is_dynamic ? dyn_entry : img.entry;
    f->user_rsp = sp;
    f->rflags = 0x202;

    /* execve resets caught signal handlers to SIG_DFL; ignored ones stay. */
    for (int i = 1; i < 65; i++) {
        if (t->sig.action[i].handler != SIG_DFL &&
            t->sig.action[i].handler != SIG_IGN)
            t->sig.action[i].handler = SIG_DFL;
    }

    serial_write("[proc] execve "); serial_write(path);
    serial_write(" entry="); serial_write_hex64(f->rip); serial_write("\n");
    return 0;
}

static uint64_t sys_wait4(struct task *t, struct user_context *f) {
    int pid = (int)(int64_t)f->rdi;
    if (pid <= 0 && pid != -1) return (uint64_t)-EINVAL;
    if (f->rdx && !vmm_user_range_valid(t->cr3, f->rdx, 4, 1))
        return (uint64_t)-EFAULT;

    for (;;) {
        struct task *found = NULL;
        int have_child = 0;
        for (int i = 0; i < MAX_TASKS; i++) {
            struct task *c = t->children[i];
            if (!c || (pid != -1 && c->id != pid)) continue;
            have_child = 1;
            if (c->state == TASK_ZOMBIE) { found = c; break; }
        }
        if (found) {
            int code = found->exit_code;
            int child_pid = found->id;
            if (f->rdx) {
                uint32_t status = (uint32_t)((code & 0xFF) << 8);
                vmm_copy_to_user(task_pml4(t), f->rdx, &status, sizeof(status));
            }
            task_reap(found);
            return (uint64_t)child_pid;
        }
        if (!have_child) return (uint64_t)-ECHILD;
        if (f->rsi & WNOHANG) return 0;
        sched_block_current(pid);
    }
}

struct futex_waiter {
    uint64_t addr;
    struct task *task;
    int used;
};
static struct futex_waiter futex_waiters[MAX_FUTEX_WAITERS];
static spinlock_t futex_lock = SPINLOCK_INIT;

static uint64_t sys_futex(struct task *t, struct user_context *f) {
    uint64_t addr = f->rdi;
    /* Linux futex ops are a command in the low 7 bits (FUTEX_CMD_MASK);
     * FUTEX_PRIVATE_FLAG (128) and clocks are separate bits. WAIT_BITSET
     * (9) and WAKE_OP (5) behave like WAIT/WAKE for our purposes. */
    int op = (int)(f->rsi & 0x7F);
    uint32_t expected = (uint32_t)f->rdx;
    if (!vmm_user_range_valid(t->cr3, addr, 4, 0)) return (uint64_t)-EFAULT;

    if (op == FUTEX_WAIT || op == 9 /* FUTEX_WAIT_BITSET */) {
        uint32_t value = 0;
        vmm_copy_from_user(task_pml4(t), addr, &value, sizeof(value));
        if (value != expected) return (uint64_t)-EAGAIN;
        uint64_t flags = spin_lock_irqsave(&futex_lock);
        int slot = -1;
        for (int i = 0; i < MAX_FUTEX_WAITERS; i++)
            if (!futex_waiters[i].used) { slot = i; break; }
        if (slot >= 0) {
            futex_waiters[slot].addr = addr;
            futex_waiters[slot].task = t;
            futex_waiters[slot].used = 1;
            /* Re-check under the lock (closes the lost-wakeup race: a
             * waker that changed the word and called FUTEX_WAKE before we
             * enqueued would otherwise be missed and we'd block forever). */
            uint32_t v2 = 0;
            vmm_copy_from_user(task_pml4(t), addr, &v2, sizeof(v2));
            if (v2 != expected) {
                futex_waiters[slot].used = 0;
                spin_unlock_irqrestore(&futex_lock, flags);
                return (uint64_t)-EAGAIN;
            }
        }
        spin_unlock_irqrestore(&futex_lock, flags);
        if (slot < 0) return (uint64_t)-EAGAIN;
        sched_block_current(0);
        futex_waiters[slot].used = 0;
        return 0;
    }
    if (op == FUTEX_WAKE || op == 5 /* FUTEX_WAKE_OP */) {
        int woken = 0;
        uint64_t flags = spin_lock_irqsave(&futex_lock);
        for (int i = 0; i < MAX_FUTEX_WAITERS && woken < (int)f->r10; i++) {
            if (futex_waiters[i].used && futex_waiters[i].addr == addr) {
                struct task *w = futex_waiters[i].task;
                futex_waiters[i].used = 0;
                sched_wake_task(w);
                woken++;
            }
        }
        spin_unlock_irqrestore(&futex_lock, flags);
        return (uint64_t)woken;
    }
    return (uint64_t)-ENOSYS;
}

static uint64_t sys_clock_gettime(struct task *t, struct user_context *f) {
    if (!vmm_user_range_valid(t->cr3, f->rsi, 16, 1)) return (uint64_t)-EFAULT;
    uint64_t ticks = g_timer_ticks;
    uint64_t words[2] = {ticks / 100, (ticks % 100) * 10000000ULL};
    vmm_copy_to_user(task_pml4(t), f->rsi, words, sizeof(words));
    return 0;
}

static uint64_t sys_getrandom(struct task *t, struct user_context *f) {
    uint64_t va = f->rdi, len = f->rsi;
    if (!len || len > 4096) return (uint64_t)-EINVAL;
    if (!vmm_user_range_valid(t->cr3, va, len, 1)) return (uint64_t)-EFAULT;
    uint8_t buf[256];
    uint64_t off = 0;
    while (off < len) {
        uint64_t chunk = len - off;
        if (chunk > sizeof(buf)) chunk = sizeof(buf);
        random_state = random_state * 6364136223846793005ULL + 1442695040888963407ULL;
        uint64_t v = random_state;
        for (uint64_t i = 0; i < chunk; i++) buf[i] = (uint8_t)(v >> ((i % 8) * 8));
        vmm_copy_to_user(task_pml4(t), va + off, buf, (size_t)chunk);
        off += chunk;
    }
    return len;
}

static uint64_t sys_nanosleep(struct task *t, struct user_context *f) {
    uint64_t req[2];
    if (!vmm_user_range_valid(t->cr3, f->rdi, 16, 0) ||
        vmm_copy_from_user(task_pml4(t), f->rdi, req, sizeof(req)) != 0)
        return (uint64_t)-EFAULT;
    uint64_t ticks = req[0] * 100 + (req[1] + 9999999ULL) / 10000000ULL;
    if (f->rsi && vmm_user_range_valid(t->cr3, f->rsi, 16, 1)) {
        uint64_t zero[2] = {0, 0};
        vmm_copy_to_user(task_pml4(t), f->rsi, zero, sizeof(zero));
    }
    if (ticks) sched_sleep_ticks(ticks); else sched_yield();
    return 0;
}

static void fill_utsname(char *dst[6]) {
    static const char *values[6] = {
        "Linux", "xnu-xp", "6.1.0-xnu-xp", "#1 SMP", "x86_64", ""
    };
    for (int i = 0; i < 6; i++) {
        const char *s = values[i];
        char *d = dst[i];
        int j = 0;
        while (s[j] && j < 64) { d[j] = s[j]; j++; }
        while (j < 65) d[j++] = 0;
    }
}

struct linux_sysinfo {
    int64_t uptime;
    uint64_t loads[3];
    uint64_t totalram;
    uint64_t freeram;
    uint64_t sharedram;
    uint64_t bufferram;
    uint64_t totalswap;
    uint64_t freeswap;
    uint16_t procs;
    uint16_t pad;
    uint64_t totalhigh;
    uint64_t freehigh;
    uint32_t mem_unit;
    char _f[20];
};

static uint64_t sys_sysinfo(struct task *t, struct user_context *f) {
    if (!vmm_user_range_valid(t->cr3, f->rdi, sizeof(struct linux_sysinfo), 1))
        return (uint64_t)-EFAULT;
    struct linux_sysinfo si;
    memset(&si, 0, sizeof(si));
    si.uptime = 0;
    si.totalram = pmm_total_pages() * 4096ULL;
    si.freeram = pmm_free_pages() * 4096ULL;
    si.mem_unit = 1;
    si.procs = 1;
    vmm_copy_to_user(task_pml4(t), f->rdi, &si, sizeof(si));
    return 0;
}

static uint64_t sys_uname(struct task *t, struct user_context *f) {
    if (!vmm_user_range_valid(t->cr3, f->rdi, 65 * 6, 1)) return (uint64_t)-EFAULT;
    char buf[65 * 6];
    char *fields[6];
    for (int i = 0; i < 6; i++) fields[i] = &buf[i * 65];
    fill_utsname(fields);
    vmm_copy_to_user(task_pml4(t), f->rdi, buf, sizeof(buf));
    return 0;
}


static uint64_t syscall_dispatch_inner(struct user_context *f);
uint64_t syscall_dispatch(struct user_context *f) {
    uint64_t r = syscall_dispatch_inner(f);
    /* Preempt at syscall boundaries: the timer tick cannot switch from
     * IRQ context, so it sets g_need_resched; honour it here so a
     * spinning userspace thread cannot starve runnable threads forever. */
    {
        struct task *cur = sched_current();
        if (cur && g_need_resched && g_timer_ticks > cur->slice_start) {
            g_need_resched = 0;
            sched_yield();
        }
    }
    return r;
}

static uint64_t syscall_dispatch_inner(struct user_context *f) {
    struct task *t = sched_current();
    if (!t) return (uint64_t)-ENOSYS;

    /* Darwin (Mach-O) BSD-class syscall personality:
     * rax = 0x2000000 + n.  Translate to the Linux number this kernel
     * dispatches.  Unmapped -> -ENOSYS.  Mach traps (negative rax as int64)
     * are routed to mach_trap_dispatch (stub subset below). */
    if (t->is_macho) {
        if ((int64_t)f->rax < 0) {
            return mach_trap_dispatch(t, (int32_t)f->rax);
        }
        if (f->rax >= 0x2000000ULL) {
            uint32_t dn = (uint32_t)(f->rax - 0x2000000ULL);
            uint32_t ln = darwin_to_linux(dn);
            if (ln == (uint32_t)-1) return (uint64_t)-ENOSYS;
            f->rax = ln;
        }
    }

    switch (f->rax) {
    case SYS_write:
        return t->cr3 ? sys_write_file(t, f) : (uint64_t)-EBADF;
    case SYS_read:
        return t->cr3 ? sys_read_file(t, f) : (uint64_t)-EBADF;
    case SYS_writev:
        return t->cr3 ? sys_iov_common(t, f, 0) : (uint64_t)-EBADF;
    case SYS_readv:
        return t->cr3 ? sys_iov_common(t, f, 1) : (uint64_t)-EBADF;
    case SYS_brk:
        return sys_brk(t, f);
    case SYS_mmap:
        return do_mmap(t, f->rdi, f->rsi, (int)f->rdx, (int)f->r10, (int)f->r8, f->r9);
    case SYS_munmap:
        return sys_munmap(t, f->rdi, f->rsi);
    case SYS_mprotect:
        return sys_mprotect(t, f->rdi, f->rsi, f->rdx);
    case SYS_getpid:
    case SYS_gettid:
        return (uint64_t)t->id;
    case SYS_getppid:
        return (uint64_t)(t->parent ? t->parent->id : 0);
    case SYS_getuid:
    case SYS_getgid:
    case 107: /* geteuid */
    case 108: /* getegid */
        return 0;
    case SYS_arch_prctl:
        if (f->rdi == ARCH_SET_FS) {
            t->fs_base = f->rsi;
            wrmsr(IA32_FS_BASE, f->rsi);
            return 0;
        }
        if (f->rdi == ARCH_GET_FS) {
            uint64_t fs = t->fs_base;
            if (!vmm_user_range_valid(t->cr3, f->rsi, 8, 1)) return (uint64_t)-EFAULT;
            vmm_copy_to_user(task_pml4(t), f->rsi, &fs, 8);
            return 0;
        }
        return (uint64_t)-EINVAL;
    case SYS_fork:
        /* musl fork() uses the native fork number (57); full address-space
         * copy (external/shared frames are shared, not copied). */
        return (uint64_t)task_clone_user(f, NULL);
    case SYS_vfork:
        /* Implement vfork as fork (no shared addr space). Good enough for compat. */
        return (uint64_t)task_clone_user(f, NULL);
    case SYS_clone:
        if (f->rdi & (0x00010000ULL /*CLONE_THREAD*/ | 0x00000100ULL /*CLONE_VM*/))
            return (uint64_t)task_clone_thread(f, f->rdi, f->rsi, f->rdx, f->r10, f->r8);
        return (uint64_t)task_clone_user(f, NULL);
    case SYS_execve:
        return sys_execve(t, f);
    case SYS_wait4:
        return sys_wait4(t, f);
    case SYS_kill:
    case SYS_tgkill: {
        int pid = (int)(int64_t)f->rdi;
        int sig = (int)f->rsi;
        struct task *target = (pid == t->id) ? t : task_by_pid(pid);
        if (!target || sig <= 0 || sig > 64) return (uint64_t)-EINVAL;
        signal_raise(target, sig);
        return 0;
    }
    case SYS_rt_sigaction:
        return (uint64_t)signal_rt_sigaction((int)f->rdi, f->rsi, f->rdx, f->r10);
    case SYS_rt_sigprocmask:
        return (uint64_t)signal_rt_sigprocmask((int)f->rdi, f->rsi, f->rdx, f->r10);
    case SYS_rt_sigreturn:
        return (uint64_t)signal_rt_sigreturn(f);
    case SYS_futex:
        return sys_futex(t, f);
    case SYS_clock_gettime:
        return sys_clock_gettime(t, f);
    case SYS_getrandom:
        return sys_getrandom(t, f);
    case SYS_nanosleep:
        return sys_nanosleep(t, f);
    case SYS_uname:
        return sys_uname(t, f);
    case SYS_sysinfo:
        return sys_sysinfo(t, f);
    case SYS_sched_yield:
        sched_yield();
        return 0;
    case SYS_set_tid_address:
        t->clear_child_tid = f->rdi;
        if (f->rdi && vmm_user_range_valid(t->cr3, f->rdi, 4, 1)) {
            uint32_t zero = 0;
            vmm_copy_to_user(task_pml4(t), f->rdi, &zero, sizeof(zero));
        }
        return (uint64_t)t->id;
    case SYS_set_robust_list:
        return 0;
    case SYS_exit:
    case SYS_exit_group: {
        if (t->clear_child_tid && vmm_user_range_valid(t->cr3, t->clear_child_tid, 4, 1)) {
            uint32_t zero = 0;
            vmm_copy_to_user(task_pml4(t), t->clear_child_tid, &zero, sizeof(zero));
            uint64_t flags = spin_lock_irqsave(&futex_lock);
            for (int i = 0; i < MAX_FUTEX_WAITERS; i++) {
                if (futex_waiters[i].used && futex_waiters[i].addr == t->clear_child_tid) {
                    struct task *w = futex_waiters[i].task;
                    futex_waiters[i].used = 0;
                    sched_wake_task(w);
                    break;
                }
            }
            spin_unlock_irqrestore(&futex_lock, flags);
        }
        serial_write("[syscall] exit code=");
        serial_write_dec64(f->rdi & 0xFF);
        serial_write("\n");
        sched_exit_current_with_code((int)(f->rdi & 0xFF));
        return 0;
    }
    case SYS_open:
        return t->cr3 ? sys_open_common(t, -1, f->rdi, f->rsi, f->rdx)
                      : (uint64_t)-ENOSYS;
    case SYS_input_event: {
        /* Phase 0: return the next keyboard input event, if any.
         * Returns 0 with EAGAIN if no event pending. */
        struct input_event ev;
        int have = devfs_input_next(&ev);
        if (have <= 0) return (uint64_t)-EAGAIN;
        if (!vmm_user_range_valid(t->cr3, f->rsi, sizeof(ev), 1)) return (uint64_t)-EFAULT;
        if (vmm_copy_to_user(task_pml4(t), f->rsi, &ev, sizeof(ev)) != 0)
            return (uint64_t)-EFAULT;
        return 0;
    }
    case SYS_fb_vblank_wait: {
        /* Wait for the next vblank: spin until g_timer_ticks advances
         * by n (n = ticks to wait). n==0 returns immediately. */
        uint64_t n = f->rdi;
        uint64_t start = g_timer_ticks;
        while (g_timer_ticks - start < n)
            __asm__ volatile("pause");
        return 0;
    }
    case SYS_fb_vblank_count: {
        /* Observable vblank/frame count (backed by g_timer_ticks). */
        return g_timer_ticks;
    }
    case SYS_ipc_endpoint_create:
        return t->cr3 ? sys_ipc_endpoint_create(t) : (uint64_t)-ENOSYS;
    case SYS_ipc_handle_close:
        return t->cr3 ? sys_ipc_handle_close(t, f->rdi) : (uint64_t)-ENOSYS;
    case SYS_ipc_send:
        return t->cr3 ? sys_ipc_send(t, f) : (uint64_t)-ENOSYS;
    case SYS_ipc_recv:
        return t->cr3 ? sys_ipc_recv(t, f) : (uint64_t)-ENOSYS;
    case SYS_ipc_grant_create:
        return t->cr3 ? sys_ipc_grant_create(t, f) : (uint64_t)-ENOSYS;
    case SYS_ipc_grant_map:
        return t->cr3 ? sys_ipc_grant_map_common(t, f, 0) : (uint64_t)-ENOSYS;
    case SYS_ipc_grant_map_token:
        return t->cr3 ? sys_ipc_grant_map_common(t, f, 1) : (uint64_t)-ENOSYS;
    case SYS_ipc_grant_revoke:
        return t->cr3 ? sys_ipc_grant_revoke(t, f) : (uint64_t)-ENOSYS;
    case SYS_ipc_grant_info:
        return t->cr3 ? sys_ipc_grant_info(t, f) : (uint64_t)-ENOSYS;
    case SYS_openat:
        return t->cr3 ? sys_open_common(t, (int)(int32_t)f->rdi, f->rsi,
                                        f->rdx, f->r10)
                      : (uint64_t)-ENOSYS;
    case SYS_close: {
        int rc = fd_close(t, (int)f->rdi);
        return rc < 0 ? neg_errno(rc) : 0;
    }
    case SYS_fstat: {
        struct file *file = fd_get(t, (int)f->rdi);
        if (!file || !file->ino) return (uint64_t)-EBADF;
        return fill_stat(t, file->ino, f->rsi);
    }
    case SYS_newfstatat:
        return t->cr3 ? sys_newfstatat(t, f) : (uint64_t)-EFAULT;
    case SYS_poll:
        return t->cr3 ? sys_poll(t, f) : (uint64_t)-EINVAL;
    case SYS_lseek:
        return sys_lseek(t, f);
    case SYS_fcntl:
        return sys_fcntl(t, f);
    case SYS_ioctl:
        return sys_ioctl(t, f);
    case SYS_dup: {
        int r = fd_dup(t, (int)f->rdi, 0);
        return r < 0 ? neg_errno(r) : (uint64_t)r;
    }
    case SYS_dup2: {
        int r = fd_dup2(t, (int)f->rdi, (int)f->rsi);
        return r < 0 ? neg_errno(r) : (uint64_t)r;
    }
    case SYS_dup3: {
        if (f->rdx & ~(uint64_t)O_CLOEXEC) return (uint64_t)-EINVAL;
        if (f->rdi == f->rsi) return (uint64_t)-EINVAL;
        int r = fd_dup2(t, (int)f->rdi, (int)f->rsi);
        return r < 0 ? neg_errno(r) : (uint64_t)r;
    }
    case SYS_access:
        return t->cr3 ? sys_access_common(t, -1, f->rdi, f->rsi)
                      : (uint64_t)-ENOENT;
    case SYS_faccessat:
        return t->cr3 ? sys_access_common(t, (int)(int32_t)f->rdi, f->rsi,
                                          f->rdx)
                      : (uint64_t)-ENOENT;
    case SYS_getcwd:
        return sys_getcwd_real(t, f);
    case SYS_chdir:
        return t->cr3 ? sys_chdir(t, f) : (uint64_t)-ENOENT;
    case SYS_getdents64:
        return t->cr3 ? sys_getdents64(t, f) : (uint64_t)-EBADF;
    case SYS_pipe:
        return t->cr3 ? sys_pipe_common(t, f, 0) : (uint64_t)-ENOSYS;
    case SYS_pipe2:
        return t->cr3 ? sys_pipe_common(t, f, 1) : (uint64_t)-ENOSYS;
    case SYS_pread64:
        return t->cr3 ? sys_pread_common(t, f, 1) : (uint64_t)-EBADF;
    case SYS_pwrite64:
        return t->cr3 ? sys_pread_common(t, f, 0) : (uint64_t)-EBADF;
    case SYS_stat:
        return t->cr3 ? sys_stat_common(t, f->rdi, f->rsi, 1)
                      : (uint64_t)-EFAULT;
    case SYS_lstat:
        return t->cr3 ? sys_stat_common(t, f->rdi, f->rsi, 0)
                      : (uint64_t)-EFAULT;
    case SYS_symlink:
        return t->cr3 ? sys_symlink(t, f) : (uint64_t)-EROFS;
    case SYS_readlink:
        return t->cr3 ? sys_readlink_common(t, -1, f->rdi, f->rsi, f->rdx)
                      : (uint64_t)-EINVAL;
    case SYS_readlinkat:
        return t->cr3 ? sys_readlink_common(t, (int)(int32_t)f->rdi, f->rsi,
                                            f->rdx, f->r10)
                      : (uint64_t)-EINVAL;
    case SYS_mkdir:
        return t->cr3 ? sys_mkdir(t, f) : (uint64_t)-EROFS;
    case SYS_rmdir:
        return t->cr3 ? sys_unlink_common(t, f, 1) : (uint64_t)-ENOENT;
    case SYS_unlink:
        return t->cr3 ? sys_unlink_common(t, f, 0) : (uint64_t)-ENOENT;
    case SYS_rename:
        return t->cr3 ? sys_rename(t, f) : (uint64_t)-ENOENT;
    case SYS_umask:
        return 022; /* stub */
    case SYS_madvise:
        return 0; /* advisory no-op */
    case 290: { /* eventfd2(initval, flags) */
        int fd = eventfd_create(t, (unsigned int)f->rdi, (int)f->rsi);
        return fd < 0 ? neg_errno(fd) : (uint64_t)fd;
    }
    case 291: { /* epoll_create1(flags) */
        int fd = epoll_create_fd(t, (int)f->rdi);
        return fd < 0 ? neg_errno(fd) : (uint64_t)fd;
    }
    case 233: { /* epoll_ctl(epfd, op, fd, event*) */
        int rc = epoll_ctl_fd(t, (int)f->rdi, (int)f->rsi, (int)f->rdx, f->r10);
        return rc < 0 ? neg_errno(rc) : (uint64_t)rc;
    }
    case 232: { /* epoll_wait(epfd, events, maxevents, timeout) */
        int rc = epoll_wait_fd(t, (int)f->rdi, f->rsi, (int)f->rdx, (int)f->r10);
        return rc < 0 ? neg_errno(rc) : (uint64_t)rc;
    }
    case 281: { /* epoll_pwait(epfd, events, maxevents, timeout, sigmask, sigsetsize) */
        /* sigmask handling omitted (minimal) */
        int rc = epoll_wait_fd(t, (int)f->rdi, f->rsi, (int)f->rdx, (int)f->r10);
        return rc < 0 ? neg_errno(rc) : (uint64_t)rc;
    }
    case SYS_sigaltstack:
        return 0; /* stub */
    case SYS_rt_sigpending:
        if (f->rdi && t->cr3) {
            uint8_t z[8]; memset(z,0,sizeof(z));
            if (!vmm_user_range_valid(t->cr3, f->rdi, sizeof(z), 1)) return (uint64_t)-EFAULT;
            vmm_copy_to_user(task_pml4(t), f->rdi, z, sizeof(z));
        }
        return 0;
    case SYS_clock_getres: {
        if (f->rsi && t->cr3) {
            uint64_t ts[2] = {0, 1000000}; /* 1ms */
            if (!vmm_user_range_valid(t->cr3, f->rsi, sizeof(ts), 1)) return (uint64_t)-EFAULT;
            vmm_copy_to_user(task_pml4(t), f->rsi, ts, sizeof(ts));
        }
        return 0;
    }
    case SYS_getrusage: {
        if (f->rsi && t->cr3) {
            uint8_t z[144]; memset(z,0,sizeof(z));
            if (!vmm_user_range_valid(t->cr3, f->rsi, sizeof(z), 1)) return (uint64_t)-EFAULT;
            vmm_copy_to_user(task_pml4(t), f->rsi, z, sizeof(z));
        }
        return 0;
    }
    case SYS_prlimit64: {
        /* (pid, resource, new_rlim, old_rlim) - stub: report unlimited */
        if (f->r10 && t->cr3) { /* old_rlim */
            struct { uint64_t cur; uint64_t max; } rl;
            rl.cur = (uint64_t)-1; rl.max = (uint64_t)-1;
            if (!vmm_user_range_valid(t->cr3, f->r10, sizeof(rl), 1)) return (uint64_t)-EFAULT;
            vmm_copy_to_user(task_pml4(t), f->r10, &rl, sizeof(rl));
        }
        return 0;
    }
    case SYS_sched_getaffinity: {
        /* (pid, len, mask) */
        if (f->rdx && t->cr3) {
            uint64_t len = f->rsi;
            if (len > 128) len = 128;
            uint8_t z[128]; memset(z,0,sizeof(z));
            z[0] = 0x03; /* 2 CPUs */
            if (!vmm_user_range_valid(t->cr3, f->rdx, len, 1)) return (uint64_t)-EFAULT;
            vmm_copy_to_user(task_pml4(t), f->rdx, z, len);
            return (uint64_t)len;
        }
        return (uint64_t)-EFAULT;
    }
    case SYS_statfs:
    case SYS_fstatfs: {
        /* minimal stub: return 0 and zero struct if pointer valid */
        uint64_t ptr = (f->rax == SYS_statfs) ? f->rsi : f->rsi;
        if (ptr && t->cr3) {
            uint8_t z[120]; memset(z,0,sizeof(z));
            if (vmm_user_range_valid(t->cr3, ptr, sizeof(z), 1))
                vmm_copy_to_user(task_pml4(t), ptr, z, sizeof(z));
        }
        return 0;
    }
    case SYS_rseq:
        return (uint64_t)-ENOSYS; /* musl handles absence */
    case SYS_fchmod:
    case SYS_fchown:
    case SYS_fchownat:
    case SYS_fchmodat:
    case SYS_utimensat:
    case 132: /* utime */
        return 0; /* no-op for compat */
    case SYS_fsync:
    case SYS_fdatasync:
        return 0;
    case SYS_ftruncate: {
        struct file *file = fd_get(t, (int)f->rdi);
        if (!file || !file->ino) return (uint64_t)-EBADF;
        if (file->ino->ops && file->ino->ops->truncate)
            return neg_errno(file->ino->ops->truncate(file->ino, f->rsi));
        return 0;
    }
    case SYS_mkdirat: {
        char path[VFS_PATH_MAX];
        if (copy_path_arg(t, f->rsi, path, sizeof(path)) != 0) return (uint64_t)-EFAULT;
        int dirfd = (int)(int32_t)f->rdi;
        /* make relative+dirfd paths absolute so resolve_for_mutation works */
        char usepath[VFS_PATH_MAX];
        const char *upath = path;
        if (path[0] != '/' && dirfd != -100) {
            struct file *df = fd_get(t, dirfd);
            if (df && df->ino) {
                char dirabs[VFS_PATH_MAX]; dirabs[0]=0;
                struct mount *dm=NULL; char drel[VFS_PATH_MAX]; drel[0]=0;
                struct inode *dino = vfs_lookup(t, dirfd, ".", 0, 0, dirabs, sizeof(dirabs), &dm, drel, sizeof(drel));
                if (dino) inode_decref(dino);
                if (dirabs[0]) {
                    size_t p=0; while(dirabs[p] && p+1<sizeof(usepath)) { usepath[p]=dirabs[p]; p++; }
                    if (p==0 || usepath[p-1] != '/') { if (p+1<sizeof(usepath)) usepath[p++]='/'; }
                    size_t j=0; while(path[j] && p+1<sizeof(usepath)) { usepath[p++]=path[j++]; }
                    usepath[p]=0; upath = usepath;
                }
            }
        }
        char abspath[VFS_PATH_MAX];
        struct mount *mnt = NULL;
        char rel[VFS_PATH_MAX]; rel[0]=0;
        /* mkdir -p style for toolchain cache dirs */
        char tmp[VFS_PATH_MAX];
        size_t n = strlen(upath); if (n >= sizeof(tmp)) return (uint64_t)-36;
        memcpy(tmp, upath, n+1);
        for (size_t i = 1; i <= n; i++) {
            if (tmp[i] == '/' || tmp[i] == 0) {
                char c = tmp[i]; tmp[i] = 0;
                struct inode *ex = vfs_lookup(t, -1, tmp, 0, 0, abspath, sizeof(abspath), &mnt, rel, sizeof(rel));
                if (ex) { inode_decref(ex); tmp[i]=c; continue; }
                if (resolve_for_mutation(t, tmp, abspath, sizeof(abspath), &mnt, rel, sizeof(rel)) == 0 && mnt->writable && mnt->ops && mnt->ops->mkdir) {
                    (void)mnt->ops->mkdir(mnt, rel, 0755);
                }
                tmp[i] = c;
            }
        }
        struct inode *existing = vfs_lookup(t, -1, upath, 0, 0, abspath, sizeof(abspath), &mnt, rel, sizeof(rel));
        if (existing) { int isdir = (existing->kind == INODE_DIR); inode_decref(existing); return isdir ? 0 : (uint64_t)-EEXIST; }
        if (resolve_for_mutation(t, upath, abspath, sizeof(abspath), &mnt, rel, sizeof(rel)) != 0) { return (uint64_t)-ENOENT; }
        if (!mnt->writable || !mnt->ops || !mnt->ops->mkdir) { return (uint64_t)-EROFS; }
        int rc = mnt->ops->mkdir(mnt, rel, f->rdx ? (uint32_t)f->rdx : 0755);
        if (rc == -17) return 0;
        return rc < 0 ? neg_errno(rc) : 0;
    }
    case SYS_unlinkat: {
        char path[VFS_PATH_MAX];
        if (copy_path_arg(t, f->rsi, path, sizeof(path)) != 0) return (uint64_t)-EFAULT;
        int dirfd = (int)(int32_t)f->rdi;
        int flags = (int)f->rdx;
        (void)flags;
        /* resolve relative dirfd */
        char usepath[VFS_PATH_MAX]; const char *upath = path;
        if (path[0] != '/' && dirfd != -100) {
            struct file *df = fd_get(t, dirfd);
            if (df && df->ino) {
                char dirabs[VFS_PATH_MAX]; dirabs[0]=0; struct mount *dm=NULL; char drel[VFS_PATH_MAX]; drel[0]=0;
                struct inode *dino = vfs_lookup(t, dirfd, ".", 0, 0, dirabs, sizeof(dirabs), &dm, drel, sizeof(drel));
                if (dino) inode_decref(dino);
                if (dirabs[0]) {
                    size_t p=0; while(dirabs[p] && p+1<sizeof(usepath)) { usepath[p]=dirabs[p]; p++; }
                    if (p==0 || usepath[p-1] != '/') { if (p+1<sizeof(usepath)) usepath[p++]='/'; }
                    size_t j=0; while(path[j] && p+1<sizeof(usepath)) { usepath[p++]=path[j++]; }
                    usepath[p]=0; upath = usepath;
                }
            }
        }
        char abspath[VFS_PATH_MAX]; struct mount *mnt=NULL; char rel[VFS_PATH_MAX]; rel[0]=0;
        if (resolve_for_mutation(t, upath, abspath, sizeof(abspath), &mnt, rel, sizeof(rel)) != 0) return (uint64_t)-ENOENT;
        if (!mnt->writable || !mnt->ops) return (uint64_t)-EROFS;
        if (!mnt->ops->unlink) return (uint64_t)-EROFS;
        int rc = mnt->ops->unlink(mnt, rel);
        return rc < 0 ? neg_errno(rc) : 0;
    }
    case SYS_renameat:
    case 316: { /* renameat2 */
        char oldp[VFS_PATH_MAX], newp[VFS_PATH_MAX];
        if (copy_path_arg(t, f->rsi, oldp, sizeof(oldp)) != 0) return (uint64_t)-EFAULT;
        if (copy_path_arg(t, f->r10, newp, sizeof(newp)) != 0) return (uint64_t)-EFAULT;
        int olddirfd = (int)(int32_t)f->rdi;
        int newdirfd = (int)(int32_t)f->rdx;
        char ouse[VFS_PATH_MAX]; const char *ou = oldp;
        if (oldp[0] != '/' && olddirfd != -100) {
            struct file *df = fd_get(t, olddirfd);
            if (df && df->ino) { char dirabs[VFS_PATH_MAX]; dirabs[0]=0; struct mount *dm=NULL; char drel[VFS_PATH_MAX]; drel[0]=0;
                struct inode *dino = vfs_lookup(t, olddirfd, ".", 0, 0, dirabs, sizeof(dirabs), &dm, drel, sizeof(drel));
                if (dino) inode_decref(dino);
                if (dirabs[0]) { size_t p=0; while(dirabs[p]&&p+1<sizeof(ouse)){ouse[p]=dirabs[p];p++;} if(p==0||ouse[p-1]!='/'){if(p+1<sizeof(ouse))ouse[p++]='/';} size_t j=0; while(oldp[j]&&p+1<sizeof(ouse)){ouse[p++]=oldp[j++];} ouse[p]=0; ou=ouse; }
            }
        }
        char nuse[VFS_PATH_MAX]; const char *nu = newp;
        if (newp[0] != '/' && newdirfd != -100) {
            struct file *df = fd_get(t, newdirfd);
            if (df && df->ino) { char dirabs[VFS_PATH_MAX]; dirabs[0]=0; struct mount *dm=NULL; char drel[VFS_PATH_MAX]; drel[0]=0;
                struct inode *dino = vfs_lookup(t, newdirfd, ".", 0, 0, dirabs, sizeof(dirabs), &dm, drel, sizeof(drel));
                if (dino) inode_decref(dino);
                if (dirabs[0]) { size_t p=0; while(dirabs[p]&&p+1<sizeof(nuse)){nuse[p]=dirabs[p];p++;} if(p==0||nuse[p-1]!='/'){if(p+1<sizeof(nuse))nuse[p++]='/';} size_t j=0; while(newp[j]&&p+1<sizeof(nuse)){nuse[p++]=newp[j++];} nuse[p]=0; nu=nuse; }
            }
        }
        char oabs[VFS_PATH_MAX], nabs[VFS_PATH_MAX], orel[VFS_PATH_MAX], nrel[VFS_PATH_MAX];
        struct mount *om=NULL,*nm=NULL; orel[0]=nrel[0]=0;
        if (resolve_for_mutation(t, ou, oabs, sizeof(oabs), &om, orel, sizeof(orel)) != 0) return (uint64_t)-ENOENT;
        if (resolve_for_mutation(t, nu, nabs, sizeof(nabs), &nm, nrel, sizeof(nrel)) != 0) return (uint64_t)-ENOENT;
        if (om != nm) return (uint64_t)-EXDEV;
        if (!om->writable || !om->ops || !om->ops->rename) return (uint64_t)-EROFS;
        int rc = om->ops->rename(om, orel, nrel);
        return rc < 0 ? neg_errno(rc) : 0;
    }
    case SYS_linkat:
    case SYS_statx:
        return (uint64_t)-ENOSYS; /* TODO */
    case 73: /* flock - advisory, no-op */ return 0;
    case SYS_faccessat2:
        return t->cr3 ? sys_access_common(t, (int)(int32_t)f->rdi, f->rsi, f->rdx) : (uint64_t)-ENOENT;
    case SYS_getxattr:
    case SYS_lgetxattr:
    case SYS_listxattr:
    case SYS_llistxattr:
        return (uint64_t)-ENOSYS;
    case SYS_socket:
        return sys_sock_socket(f->rdi, f->rsi, f->rdx);
    case SYS_connect:
        return sys_sock_connect(f->rdi, f->rsi, f->rdx);
    case SYS_accept:
        return sys_sock_accept(f->rdi, f->rsi, f->rdx);
    case SYS_sendto:
        return sys_sock_sendto(f->rdi, f->rsi, f->rdx, f->r10, f->r8, f->r9);
    case SYS_recvfrom:
        return sys_sock_recvfrom(f->rdi, f->rsi, f->rdx, f->r10, f->r8, f->r9);
    case SYS_bind:
        return sys_sock_bind(f->rdi, f->rsi, f->rdx);
    case SYS_listen:
        return sys_sock_listen(f->rdi, f->rsi);
    case SYS_getsockname:
    case SYS_getpeername:
    case SYS_socketpair:
    case SYS_setsockopt:
    case SYS_getsockopt:
        return (uint64_t)-ENOSYS;
    case SYS_prctl: {
        /* (int option, unsigned long arg2, unsigned long arg3, unsigned long arg4, unsigned long arg5) */
        int option = (int)f->rdi;
        /* stub: support PR_GET_NAME/PR_SET_NAME as no-op, others return 0 */
        (void)option;
        return 0;
    }
    case SYS_signalfd:
    case SYS_signalfd4: {
        /* (int fd, const sigset_t *mask, size_t sigsetsize) for signalfd;
         * (int fd, const sigset_t *mask, size_t sigsetsize, int flags) for signalfd4 */
        int flags = (f->rax == SYS_signalfd4) ? (int)f->rdx : 0;
        uint64_t mask = 0;
        if (f->rsi && t->cr3) {
            if (!vmm_user_range_valid(t->cr3, f->rsi, 8, 0)) return (uint64_t)-EFAULT;
            vmm_copy_from_user(task_pml4(t), f->rsi, &mask, 8);
        }
        int fd = signalfd_create(t, flags);
        if (fd < 0) return (uint64_t)neg_errno(fd);
        signalfd_set_mask(t, fd, mask);
        return (uint64_t)fd;
    }
    case SYS_ppoll: {
        /* (struct pollfd *fds, nfds_t nfds, const struct timespec *timeout_tsp, const sigset_t *sigmask) */
        /* stub: defer to poll, ignore timeout/sigmask */
        return sys_poll(t, f);
    }
    case SYS_timerfd_create: {
        /* (int clockid, int flags) */
        int clockid = (int)f->rdi;
        int flags = (int)f->rsi;
        int fd = timerfd_create_fd(t, clockid, flags);
        return fd < 0 ? (uint64_t)neg_errno(fd) : (uint64_t)fd;
    }
    case SYS_timerfd_settime: {
        /* (int fd, int flags, const struct itimerspec *new_value, struct itimerspec *old_value) */
        int fd = (int)f->rdi;
        int flags = (int)f->rsi;
        int rc = timerfd_settime_fd(t, fd, flags, f->rdx, f->r10);
        return rc < 0 ? (uint64_t)neg_errno(rc) : (uint64_t)rc;
    }
    case SYS_timerfd_gettime: {
        /* (int fd, struct itimerspec *curr_value) */
        int fd = (int)f->rdi;
        int rc = timerfd_gettime_fd(t, fd, f->rsi);
        return rc < 0 ? (uint64_t)neg_errno(rc) : (uint64_t)rc;
    }

    default:
        serial_write("[syscall] unknown nr=");
        serial_write_dec64(f->rax);
        serial_write("\n");
        return (uint64_t)-ENOSYS;
    }
}
