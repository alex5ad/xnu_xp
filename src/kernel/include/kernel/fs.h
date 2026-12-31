#pragma once
#include <kernel/types.h>

/*
 * M3 VFS core.
 *
 * A tiny original design: a mount table routes absolute paths to backend
 * filesystems (initramfs at /, devfs at /dev, procfs at /proc, ramfs at
 * /tmp). Backends fabricate or own struct inode objects; struct file is
 * the open file description (shared offset/refcount across dup/fork).
 * Path lookup is lexical normalization plus longest-prefix mount routing;
 * there are no symlinks in this increment.
 */

#define MAX_FD 64
#define VFS_PATH_MAX 128

struct task;
struct inode;
struct file;
struct mount;

/* Linux open() flags (values mirror the x86_64 ABI). */
#ifndef O_RDONLY
#define O_RDONLY   00000000
#define O_WRONLY   00000001
#define O_RDWR     00000002
#define O_ACCMODE  00000003
#define O_CREAT    00000100
#define O_EXCL     00000200
#define O_TRUNC    00001000
#define O_APPEND   00002000
#define O_NONBLOCK 00004000
#define O_DIRECTORY 00200000
#define O_CLOEXEC  02000000
#define O_NOFOLLOW 00400000
#endif

enum inode_kind {
    INODE_FILE = 1,
    INODE_DIR = 2,
    INODE_CHRDEV = 3,
    INODE_PIPE = 4,
    INODE_LINK = 5,
    INODE_EVENTFD = 6,
    INODE_EPOLL = 7,
    INODE_SIGNALFD = 8,
    INODE_TIMERFD = 9,
};

/* Linux x86_64 struct stat (144 bytes); kernel mirror for fstat/newfstatat. */
struct kstat {
    uint64_t st_dev;
    uint64_t st_ino;
    uint64_t st_nlink;
    uint32_t st_mode;
    uint32_t st_uid;
    uint32_t st_gid;
    uint32_t st_pad0;
    uint64_t st_rdev;
    uint64_t st_size;
    uint64_t st_blksize;
    uint64_t st_blocks;
    int64_t st_atime;
    uint64_t st_atime_nsec;
    int64_t st_mtime;
    uint64_t st_mtime_nsec;
    int64_t st_ctime;
    uint64_t st_ctime_nsec;
    uint64_t st_unused[3];
};
_Static_assert(sizeof(struct kstat) == 144, "struct kstat must match Linux x86_64 struct stat");

/* st_mode file-type bits (Linux values). */
#define S_IFIFO  0010000u
#define S_IFCHR  0020000u
#define S_IFDIR  0040000u
#define S_IFBLK  0060000u
#define S_IFREG  0100000u
#define S_IFLNK  0120000u

/* getdents64 d_type values (Linux). */
#define DT_UNKNOWN 0
#define DT_FIFO    1
#define DT_CHR     2
#define DT_DIR     4
#define DT_BLK     6
#define DT_REG     8
#define DT_LNK     10

typedef int (*vfs_dentry_cb)(void *ctx, const char *name, uint64_t ino,
                             uint8_t type);

struct inode_ops {
    /* 0 on success (*out bytes transferred), negative errno otherwise. */
    int (*read)(struct file *f, void *buf, size_t len, size_t *out);
    int (*write)(struct file *f, const void *buf, size_t len, size_t *out);
    int (*readdir)(struct inode *ino, vfs_dentry_cb cb, void *ctx);
    int (*truncate)(struct inode *ino, uint64_t size);
    int64_t (*llseek)(struct file *f, int64_t off, int whence); /* -errno or new pos */
    int (*ioctl)(struct file *f, uint64_t cmd, uint64_t arg); /* -errno or 0 */
    void (*release)(struct file *f);     /* last close of this file */
    void (*destroy)(struct inode *ino);  /* refs dropped to zero */
    /* Map file range [off, off+len) into task t at page-aligned addr.
     * Backing frames are owned by the filesystem (map with
     * vmm_map_external_user_page). 0 or -errno. Optional. */
    int (*mmap)(struct file *f, struct task *t, uint64_t addr,
                uint64_t len, uint64_t off, int prot);
};

struct inode {
    uint64_t ino;
    uint32_t mode;          /* type bits | permissions */
    uint64_t size;
    uint64_t rdev;
    enum inode_kind kind;
    const struct inode_ops *ops;
    struct mount *mnt;
    void *data;             /* backend-private */
    char *linkname;         /* symlink target (INODE_LINK only, owned) */
    int refs;
};

struct file {
    struct inode *ino;
    uint64_t pos;
    int flags;              /* access mode | O_APPEND | O_NONBLOCK | ... */
    int refs;
    void *priv;             /* backend-private per-open state (devfs/pipe) */
    char path[VFS_PATH_MAX]; /* resolved absolute path (openat base) */
};

struct mount_ops {
    /* rel is "" for the mount root, else "/sub/path". NULL if not found. */
    struct inode *(*lookup)(struct mount *mnt, const char *rel,
                            int create, uint32_t mode);
    int (*mkdir)(struct mount *mnt, const char *rel, uint32_t mode);
    int (*unlink)(struct mount *mnt, const char *rel); /* files and empty dirs */
    int (*rename)(struct mount *mnt, const char *oldrel, const char *newrel);
    int (*symlink)(struct mount *mnt, const char *rel, const char *target);
};

struct mount {
    char mp[VFS_PATH_MAX];  /* mountpoint, e.g. "/dev"; root is "/" */
    const struct mount_ops *ops;
    struct inode *root;
    void *data;             /* backend-private mount state */
    int writable;
};

/* vfs.c */
void vfs_init(void);
struct inode *inode_new(enum inode_kind kind, uint32_t mode, uint64_t size,
                        uint64_t rdev, const struct inode_ops *ops,
                        void *data, struct mount *mnt, uint64_t ino);
struct inode *inode_incref(struct inode *ino);
void inode_decref(struct inode *ino);
struct mount *vfs_register_mount(const char *mp, const struct mount_ops *ops,
                                 struct inode *root, void *data, int writable);
struct mount *vfs_find_mount(const char *abspath, const char **rel_out);
int vfs_normalize(const char *cwd, const char *path, char *out, size_t cap);
void vfs_stat_inode(struct inode *ino, struct kstat *st);

/* Per-task fd table + cwd (used by the syscall layer). */
void vfs_task_init(struct task *t);                 /* stdio + cwd=/ */
struct file *file_incref(struct file *f);
void file_decref(struct file *f);
struct file *fd_get(struct task *t, int fd);
int fd_alloc(struct task *t, struct file *f);       /* returns fd or -EMFILE */
int fd_close(struct task *t, int fd);
int fd_dup(struct task *t, int oldfd, int minfd);   /* F_DUPFD semantics */
int fd_dup2(struct task *t, int oldfd, int newfd);
void fdtab_copy(struct task *dst, struct task *src); /* fork */
int fdtab_share(struct task *dst, struct task *src); /* CLONE_FILES: share table */
void fdtab_close_all(struct task *t);                /* exit */
const char *task_cwd(struct task *t);
int task_set_cwd(struct task *t, const char *abspath);

/* Path resolution + open. dirfd < 0 means "use cwd" (open()/AT_FDCWD). */
struct inode *vfs_lookup(struct task *t, int dirfd, const char *path,
                         int create, uint32_t mode, char *abspath_out,
                         size_t abspath_cap, struct mount **mnt_out,
                         char *rel_out, size_t rel_cap);
struct inode *vfs_lookup_ex(struct task *t, int dirfd, const char *path,
                            int create, uint32_t mode, char *abspath_out,
                            size_t abspath_cap, struct mount **mnt_out,
                            char *rel_out, size_t rel_cap, int follow);
struct file *vfs_open(struct task *t, int dirfd, const char *path,
                      int flags, uint32_t mode, int *err_out);

/* File I/O with access-mode checks. 0 on success, -errno otherwise. */
int vfs_read(struct file *f, void *buf, size_t len, size_t *out);
int vfs_write(struct file *f, const void *buf, size_t len, size_t *out);
int vfs_readdir(struct task *t, struct file *f, vfs_dentry_cb cb, void *ctx);
int vfs_pipe(struct task *t, int fds[2], int flags);
int pipe_poll(struct file *f, short events, short *rev);

/* eventfd/epoll (minimal Linux-compat). */
int eventfd_create(struct task *t, unsigned int initval, int flags);
int epoll_create_fd(struct task *t, int flags);
int epoll_ctl_fd(struct task *t, int epfd, int op, int fd, uint64_t event_uva);
int epoll_wait_fd(struct task *t, int epfd, uint64_t events_uva, int maxevents, int timeout_ms);
int eventpoll_poll(struct file *f, short events, short *rev);

int signalfd_create(struct task *t, int flags);
int signalfd_set_mask(struct task *t, int fd, uint64_t mask);
int timerfd_create_fd(struct task *t, int clockid, int flags);
int timerfd_settime_fd(struct task *t, int fd, int flags, uint64_t new_value_uva, uint64_t old_value_uva);
int timerfd_gettime_fd(struct task *t, int fd, uint64_t curr_value_uva);
void timerfd_tick_check(void);

/* Backend mount registrars (called from vfs_init). */
void initramfs_mount_init(void);
void devfs_mount_init(void);
void procfs_mount_init(void);
void ramfs_mount_register(void);
void shmfs_mount_register(void); /* /dev/shm page-backed shared memory */
void fatfs_mount_init(void);
struct blkdev; int ext4_probe_and_mount(struct blkdev *blk, uint64_t part_lba);
struct blkdev; int squashfs_probe_and_mount(struct blkdev *blk, uint64_t part_lba);
int squashfs_detect(const void *data, size_t len);
struct inode *devfs_console_inode(void); /* fresh refcounted console inode */
