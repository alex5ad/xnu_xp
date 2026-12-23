#include <kernel/fs.h>
#include <kernel/proc.h>
#include <kernel/heap.h>
#include <kernel/spinlock.h>
#include <kernel/vmm.h>

extern void *memset(void *dst, int c, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);
extern volatile uint64_t g_timer_ticks;
extern int serial_rx_ready(void);

#define EINVAL 22
#define EAGAIN 11
#define ENOMEM 12
#define EBADF   9
#define EFAULT 14
#define EMFILE 24
#define EINTR   4
#define ENOENT  2
#define EEXIST  17

#define EFD_SEMAPHORE 1
#define EFD_NONBLOCK  00004000
#define EFD_CLOEXEC   02000000

#define EPOLL_CTL_ADD 1
#define EPOLL_CTL_DEL 2
#define EPOLL_CTL_MOD 3

#define EPOLLIN  0x001
#define EPOLLOUT 0x004
#define EPOLLERR 0x008
#define EPOLLHUP 0x010

#define EPOLL_MAX_WATCH 32

struct eventfd_state {
    uint64_t count;
    int flags;
    struct task *rwait;
    struct task *wwait;
    spinlock_t lock;
};

static int eventfd_read(struct file *f, void *buf, size_t len, size_t *out) {
    struct eventfd_state *s = (struct eventfd_state *)f->ino->data;
    if (!s || len < 8) return -EINVAL;
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&s->lock);
        if (s->count > 0) {
            uint64_t v = (s->flags & EFD_SEMAPHORE) ? 1 : s->count;
            s->count -= v;
            struct task *w = s->wwait; s->wwait = NULL;
            spin_unlock_irqrestore(&s->lock, flags);
            memcpy(buf, &v, 8);
            *out = 8;
            if (w) sched_wake_task(w);
            return 0;
        }
        if (f->flags & O_NONBLOCK) {
            spin_unlock_irqrestore(&s->lock, flags);
            return -EAGAIN;
        }
        s->rwait = sched_current();
        spin_unlock_irqrestore(&s->lock, flags);
        sched_block_current(0);
    }
}

static int eventfd_write(struct file *f, const void *buf, size_t len, size_t *out) {
    struct eventfd_state *s = (struct eventfd_state *)f->ino->data;
    uint64_t v = 0;
    if (!s || len < 8) return -EINVAL;
    memcpy(&v, buf, 8);
    if (v == (uint64_t)-1) return -EINVAL;
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&s->lock);
        if (s->count <= (uint64_t)-2 - v) {
            s->count += v;
            struct task *r = s->rwait; s->rwait = NULL;
            spin_unlock_irqrestore(&s->lock, flags);
            *out = 8;
            if (r) sched_wake_task(r);
            return 0;
        }
        if (f->flags & O_NONBLOCK) {
            spin_unlock_irqrestore(&s->lock, flags);
            return -EAGAIN;
        }
        s->wwait = sched_current();
        spin_unlock_irqrestore(&s->lock, flags);
        sched_block_current(0);
    }
}

static void eventfd_release(struct file *f) {
    struct eventfd_state *s = (struct eventfd_state *)f->ino->data;
    if (!s) return;
    struct task *r = NULL, *w = NULL;
    uint64_t flags = spin_lock_irqsave(&s->lock);
    r = s->rwait; s->rwait = NULL;
    w = s->wwait; s->wwait = NULL;
    spin_unlock_irqrestore(&s->lock, flags);
    if (r) sched_wake_task(r);
    if (w) sched_wake_task(w);
}

static void eventfd_destroy(struct inode *ino) {
    kfree(ino->data);
    kfree(ino);
}

static const struct inode_ops eventfd_ops = {
    .read = eventfd_read,
    .write = eventfd_write,
    .readdir = NULL,
    .truncate = NULL,
    .llseek = NULL,
    .release = eventfd_release,
    .destroy = eventfd_destroy,
};

int eventfd_create(struct task *t, unsigned int initval, int flags) {
    if (flags & ~(EFD_SEMAPHORE | EFD_NONBLOCK | EFD_CLOEXEC)) return -EINVAL;
    struct eventfd_state *s = (struct eventfd_state *)kzalloc(sizeof(*s));
    if (!s) return -ENOMEM;
    s->count = initval;
    s->flags = flags;
    struct inode *ino = inode_new(INODE_EVENTFD, 0644, 0, 0, &eventfd_ops, s, NULL, 0);
    if (!ino) { kfree(s); return -ENOMEM; }
    struct file *f = (struct file *)kzalloc(sizeof(*f));
    if (!f) { inode_decref(ino); return -ENOMEM; }
    f->ino = ino;
    f->refs = 1;
    f->flags = O_RDWR | ((flags & EFD_NONBLOCK) ? O_NONBLOCK : 0);
    f->path[0] = 'e'; f->path[1] = 'f'; f->path[2] = 'd'; f->path[3] = 0;
    int fd = fd_alloc(t, f);
    if (fd < 0) { file_decref(f); return fd; }
    (void)EFD_CLOEXEC; /* close-on-exec tracked by fd flags in full impl; ignored here */
    return fd;
}

struct epoll_watch {
    int fd;
    uint32_t events;
    uint64_t data;
    int in_use;
};

struct epoll_state {
    struct epoll_watch w[EPOLL_MAX_WATCH];
    spinlock_t lock;
};

static void epoll_destroy(struct inode *ino) {
    kfree(ino->data);
    kfree(ino);
}

static const struct inode_ops epoll_ops = {
    .read = NULL,
    .write = NULL,
    .readdir = NULL,
    .truncate = NULL,
    .llseek = NULL,
    .release = NULL,
    .destroy = epoll_destroy,
};

int epoll_create_fd(struct task *t, int flags) {
    if (flags & ~(EFD_CLOEXEC)) return -EINVAL;
    struct epoll_state *s = (struct epoll_state *)kzalloc(sizeof(*s));
    if (!s) return -ENOMEM;
    struct inode *ino = inode_new(INODE_EPOLL, 0644, 0, 0, &epoll_ops, s, NULL, 0);
    if (!ino) { kfree(s); return -ENOMEM; }
    struct file *f = (struct file *)kzalloc(sizeof(*f));
    if (!f) { inode_decref(ino); return -ENOMEM; }
    f->ino = ino;
    f->refs = 1;
    f->flags = O_RDWR;
    f->path[0] = 'e'; f->path[1] = 'p'; f->path[2] = 0;
    int fd = fd_alloc(t, f);
    if (fd < 0) { file_decref(f); return fd; }
    return fd;
}

/* Linux x86_64 epoll_event is packed (12 bytes). */
struct epoll_event_k {
    uint32_t events;
    uint64_t data;
} __attribute__((packed));

int epoll_ctl_fd(struct task *t, int epfd, int op, int fd, uint64_t event_uva) {
    struct file *ef = fd_get(t, epfd);
    if (!ef || !ef->ino || ef->ino->kind != INODE_EPOLL) return -EBADF;
    struct epoll_state *s = (struct epoll_state *)ef->ino->data;
    if (!s) return -EINVAL;
    struct file *tf = fd_get(t, fd);
    if (!tf) return -EBADF;

    struct epoll_event_k ev;
    memset(&ev, 0, sizeof(ev));
    if (op != EPOLL_CTL_DEL) {
        if (!t->cr3) return -EFAULT;
        if (vmm_copy_from_user((uint64_t *)(HHDM_BASE + t->cr3), event_uva, &ev, sizeof(ev)) != 0)
            return -EFAULT;
    }

    uint64_t flags = spin_lock_irqsave(&s->lock);
    int slot = -1;
    int existing = -1;
    for (int i = 0; i < EPOLL_MAX_WATCH; i++) {
        if (s->w[i].in_use && s->w[i].fd == fd) existing = i;
        if (!s->w[i].in_use && slot < 0) slot = i;
    }
    int rc = 0;
    if (op == EPOLL_CTL_ADD) {
        if (existing >= 0) { rc = -EEXIST; }
        else if (slot < 0) { rc = -ENOMEM; }
        else { s->w[slot].in_use = 1; s->w[slot].fd = fd; s->w[slot].events = ev.events; s->w[slot].data = ev.data; }
    } else if (op == EPOLL_CTL_MOD) {
        if (existing < 0) rc = -ENOENT;
        else { s->w[existing].events = ev.events; s->w[existing].data = ev.data; }
    } else if (op == EPOLL_CTL_DEL) {
        if (existing < 0) rc = -ENOENT;
        else s->w[existing].in_use = 0;
    } else {
        rc = -EINVAL;
    }
    spin_unlock_irqrestore(&s->lock, flags);
    return rc;
}

int epoll_wait_fd(struct task *t, int epfd, uint64_t events_uva, int maxevents, int timeout_ms) {
    if (maxevents <= 0) return -EINVAL;
    if (maxevents > 16) maxevents = 16;
    struct file *ef = fd_get(t, epfd);
    if (!ef || !ef->ino || ef->ino->kind != INODE_EPOLL) return -EBADF;
    struct epoll_state *s = (struct epoll_state *)ef->ino->data;
    if (!s) return -EINVAL;

    uint64_t deadline = 0;
    if (timeout_ms > 0) deadline = g_timer_ticks + (uint64_t)((timeout_ms + 9) / 10);
    /* timeout_ms == 0 => poll once; timeout_ms < 0 => infinite */

    struct epoll_event_k out[16];
    for (;;) {
        int nready = 0;
        /* snapshot watches under lock */
        struct epoll_watch snap[EPOLL_MAX_WATCH];
        uint64_t flags = spin_lock_irqsave(&s->lock);
        for (int i = 0; i < EPOLL_MAX_WATCH; i++) snap[i] = s->w[i];
        spin_unlock_irqrestore(&s->lock, flags);

        for (int i = 0; i < EPOLL_MAX_WATCH && nready < maxevents; i++) {
            if (!snap[i].in_use) continue;
            struct file *tf = fd_get(t, snap[i].fd);
            if (!tf) continue;
            short rev = 0;
            int ready = 0;
            /* use eventpoll_poll/pipe_poll semantics */
            if (tf->ino && (tf->ino->kind == INODE_PIPE)) ready = pipe_poll(tf, (short)snap[i].events, &rev);
            else ready = eventpoll_poll(tf, (short)snap[i].events, &rev);
            if (!ready) continue;
            out[nready].events = (uint32_t)rev & snap[i].events;
            if (!out[nready].events) out[nready].events = (uint32_t)rev;
            out[nready].data = snap[i].data;
            nready++;
        }
        if (nready > 0) {
            if (!t->cr3) return -EFAULT;
            if (vmm_copy_to_user((uint64_t *)(HHDM_BASE + t->cr3), events_uva, out,
                                 (size_t)nready * sizeof(out[0])) != 0)
                return -EFAULT;
            return nready;
        }
        if (timeout_ms == 0) return 0;
        if (timeout_ms > 0 && g_timer_ticks >= deadline) return 0;
        /* Sleep/yield a tick so we don't spin hot; wakes on timer tick. */
        sched_sleep_ticks(1);
    }
}

int eventpoll_poll(struct file *f, short events, short *rev) {
    *rev = 0;
    if (!f || !f->ino) { *rev = EPOLLHUP; return 1; }
    if (f->ino->kind == INODE_EVENTFD) {
        struct eventfd_state *s = (struct eventfd_state *)f->ino->data;
        if (!s) return 0;
        uint64_t flags = spin_lock_irqsave(&s->lock);
        short r = 0;
        if (s->count > 0) r |= EPOLLIN;
        if (s->count < (uint64_t)-2) r |= EPOLLOUT;
        spin_unlock_irqrestore(&s->lock, flags);
        *rev = r & (events | EPOLLERR | EPOLLHUP);
        if (*rev == 0 && (events == 0)) *rev = r;
        return *rev != 0;
    }
    if (f->ino->kind == INODE_EPOLL) {
        /* Epoll fd itself readable when? not implemented; report none. */
        return 0;
    }
    /* Fallback for regular files/devices: reuse poll_one logic by inlining common cases */
    switch (f->ino->kind) {
    case INODE_PIPE:
        return pipe_poll(f, events, rev);
    case INODE_CHRDEV: {
        uint64_t major = f->ino->rdev >> 8;
        uint64_t minor = f->ino->rdev & 0xFF;
        short r = 0;
        if (major == 1 && minor == 3) r = EPOLLIN | EPOLLOUT;
        else if (major == 1 && minor == 5) r = EPOLLIN | EPOLLOUT;
        else if (major == 1 && minor == 7) r = EPOLLIN;
        else if (major == 5) { if (serial_rx_ready()) r |= EPOLLIN; r |= EPOLLOUT; }
        *rev = r;
        return r != 0;
    }
    default:
        *rev = (short)(events ? events : (EPOLLIN | EPOLLOUT));
        return 1;
    }
}
