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

/* ------------------------------------------------------------------ */
/* signalfd                                                           */
/* ------------------------------------------------------------------ */

#define SFD_NONBLOCK  00004000
#define SFD_CLOEXEC   02000000

struct signalfd_state {
    uint64_t mask;
    int flags;
    struct task *rwait;
    spinlock_t lock;
};

static int signalfd_read(struct file *f, void *buf, size_t len, size_t *out) {
    struct signalfd_state *s = (struct signalfd_state *)f->ino->data;
    if (!s || len < 8) return -EINVAL;
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&s->lock);
        struct task *t = sched_current();
        if (!t) { spin_unlock_irqrestore(&s->lock, flags); return -EINVAL; }
        uint64_t pending = t->sig.pending & s->mask;
        if (pending) {
            uint8_t siginfo[8];
            memset(siginfo, 0, sizeof(siginfo));
            /* signal number at offset 0 */
            siginfo[0] = (uint8_t)__builtin_ctzll(pending) + 1;
            memcpy(buf, siginfo, 8);
            t->sig.pending &= ~pending;
            *out = 8;
            spin_unlock_irqrestore(&s->lock, flags);
            return 0;
        }
        if (f->flags & O_NONBLOCK) {
            spin_unlock_irqrestore(&s->lock, flags);
            return -EAGAIN;
        }
        s->rwait = t;
        spin_unlock_irqrestore(&s->lock, flags);
        sched_block_current(0);
    }
}

static int signalfd_write(struct file *f, const void *buf, size_t len, size_t *out) {
    (void)f;(void)buf;(void)len;(void)out;
    return -EINVAL;
}

static void signalfd_release(struct file *f) {
    struct signalfd_state *s = (struct signalfd_state *)f->ino->data;
    if (!s) return;
    struct task *r = NULL;
    uint64_t flags = spin_lock_irqsave(&s->lock);
    r = s->rwait; s->rwait = NULL;
    spin_unlock_irqrestore(&s->lock, flags);
    if (r) sched_wake_task(r);
}

static void signalfd_destroy(struct inode *ino) {
    kfree(ino->data);
    kfree(ino);
}

static const struct inode_ops signalfd_ops = {
    .read = signalfd_read,
    .write = signalfd_write,
    .readdir = NULL,
    .truncate = NULL,
    .llseek = NULL,
    .release = signalfd_release,
    .destroy = signalfd_destroy,
};

int signalfd_create(struct task *t, int flags) {
    if (flags & ~(SFD_NONBLOCK | SFD_CLOEXEC)) return -EINVAL;
    struct signalfd_state *s = (struct signalfd_state *)kzalloc(sizeof(*s));
    if (!s) return -ENOMEM;
    s->mask = 0;
    s->flags = flags;
    s->rwait = NULL;
    struct inode *ino = inode_new(INODE_SIGNALFD, 0644, 0, 0, &signalfd_ops, s, NULL, 0);
    if (!ino) { kfree(s); return -ENOMEM; }
    struct file *f = (struct file *)kzalloc(sizeof(*f));
    if (!f) { inode_decref(ino); return -ENOMEM; }
    f->ino = ino;
    f->refs = 1;
    f->flags = O_RDWR | ((flags & SFD_NONBLOCK) ? O_NONBLOCK : 0);
    f->path[0] = 's'; f->path[1] = 'i'; f->path[2] = 'g'; f->path[3] = 'n'; f->path[4] = 0;
    int fd = fd_alloc(t, f);
    if (fd < 0) { file_decref(f); return fd; }
    return fd;
}

int signalfd_set_mask(struct task *t, int fd, uint64_t mask) {
    (void)t;
    struct file *sf = fd_get(t, fd);
    if (!sf || sf->ino->kind != INODE_SIGNALFD) { if (sf) file_decref(sf); return -EBADF; }
    struct signalfd_state *ss = (struct signalfd_state *)sf->ino->data;
    if (!ss) { file_decref(sf); return -EINVAL; }
    uint64_t sflags = spin_lock_irqsave(&ss->lock);
    ss->mask = mask;
    spin_unlock_irqrestore(&ss->lock, sflags);
    file_decref(sf);
    return 0;
}

/* ------------------------------------------------------------------ */
/* timerfd                                                            */
/* ------------------------------------------------------------------ */

#define TFD_NONBLOCK  00004000
#define TFD_CLOEXEC   02000000
#define TFD_TIMER_ABSTIME 1

struct timerfd_state {
    int clockid;
    int flags;
    uint64_t expiry;      /* g_timer_ticks value when timer expires */
    uint64_t interval;    /* interval in ticks (0 = one-shot) */
    struct task *rwait;
    spinlock_t lock;
    struct timerfd_state *next; /* global list */
};

#define MAX_TIMERFDS 32
static struct timerfd_state *g_timerfd_list[MAX_TIMERFDS];
static spinlock_t g_timerfd_lock = SPINLOCK_INIT;

static int timerfd_read(struct file *f, void *buf, size_t len, size_t *out) {
    struct timerfd_state *s = (struct timerfd_state *)f->ino->data;
    if (!s || len < 8) return -EINVAL;
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&s->lock);
        uint64_t now = g_timer_ticks;
        if (s->expiry > 0 && now >= s->expiry) {
            uint64_t n = 1;
            if (s->interval > 0) {
                s->expiry = now + s->interval;
            } else {
                s->expiry = 0; /* one-shot: consumed */
            }
            memcpy(buf, &n, 8);
            *out = 8;
            spin_unlock_irqrestore(&s->lock, flags);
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

static int timerfd_write(struct file *f, const void *buf, size_t len, size_t *out) {
    (void)f;(void)buf;(void)len;(void)out;
    return -EINVAL;
}

static void timerfd_release(struct file *f) {
    struct timerfd_state *s = (struct timerfd_state *)f->ino->data;
    if (!s) return;
    struct task *r = NULL;
    uint64_t flags = spin_lock_irqsave(&s->lock);
    r = s->rwait; s->rwait = NULL;
    spin_unlock_irqrestore(&s->lock, flags);
    if (r) sched_wake_task(r);
}

static void timerfd_destroy(struct inode *ino) {
    struct timerfd_state *s = (struct timerfd_state *)ino->data;
    if (s) {
        uint64_t tflags = spin_lock_irqsave(&g_timerfd_lock);
        for (int i = 0; i < MAX_TIMERFDS; i++) {
            if (g_timerfd_list[i] == s) {
                g_timerfd_list[i] = NULL;
                break;
            }
        }
        spin_unlock_irqrestore(&g_timerfd_lock, tflags);
        kfree(s);
    }
    kfree(ino);
}

static const struct inode_ops timerfd_ops = {
    .read = timerfd_read,
    .write = timerfd_write,
    .readdir = NULL,
    .truncate = NULL,
    .llseek = NULL,
    .release = timerfd_release,
    .destroy = timerfd_destroy,
};

int timerfd_create_fd(struct task *t, int clockid, int flags) {
    if (flags & ~(TFD_NONBLOCK | TFD_CLOEXEC)) return -EINVAL;
    if (clockid != 0 && clockid != 1 && clockid != 4 && clockid != 6 && clockid != 7)
        return -EINVAL; /* CLOCK_MONOTONIC=1, CLOCK_REALTIME=0, others not supported */
    struct timerfd_state *s = (struct timerfd_state *)kzalloc(sizeof(*s));
    if (!s) return -ENOMEM;
    s->clockid = clockid;
    s->flags = flags;
    s->expiry = 0;
    s->interval = 0;
    s->next = NULL;
    struct inode *ino = inode_new(INODE_TIMERFD, 0644, 0, 0, &timerfd_ops, s, NULL, 0);
    if (!ino) { kfree(s); return -ENOMEM; }
    struct file *f = (struct file *)kzalloc(sizeof(*f));
    if (!f) { inode_decref(ino); return -ENOMEM; }
    f->ino = ino;
    f->refs = 1;
    f->flags = O_RDWR | ((flags & TFD_NONBLOCK) ? O_NONBLOCK : 0);
    f->path[0] = 't'; f->path[1] = 'i'; f->path[2] = 'm'; f->path[3] = 'e'; f->path[4] = 'r'; f->path[5] = 0;
    int fd = fd_alloc(t, f);
    if (fd < 0) { file_decref(f); return fd; }
    /* register in global timerfd list for tick expiry */
    {
        uint64_t tflags = spin_lock_irqsave(&g_timerfd_lock);
        int placed = 0;
        for (int i = 0; i < MAX_TIMERFDS; i++) {
            if (!g_timerfd_list[i]) {
                g_timerfd_list[i] = s;
                placed = 1;
                break;
            }
        }
        if (!placed) {
            spin_unlock_irqrestore(&g_timerfd_lock, tflags);
            file_decref(f);
            return -ENOMEM;
        }
        spin_unlock_irqrestore(&g_timerfd_lock, tflags);
    }
    return fd;
}

int timerfd_settime_fd(struct task *t, int fd, int flags, uint64_t new_value_uva, uint64_t old_value_uva) {
    (void)t;(void)flags;
    struct file *f = fd_get(t, fd);
    if (!f || f->ino->kind != INODE_TIMERFD) return -EBADF;
    struct timerfd_state *s = (struct timerfd_state *)f->ino->data;
    if (!s) { file_decref(f); return -EINVAL; }
    /* new_value_uva points to struct itimerspec { it_interval, it_value }; each 8 bytes sec + 8 nsec */
    uint64_t its[4];
    uint64_t *pml4 = (uint64_t *)(HHDM_BASE + t->cr3);
    if (!vmm_user_range_valid(t->cr3, new_value_uva, 32, 1)) { file_decref(f); return -EFAULT; }
    vmm_copy_from_user(pml4, new_value_uva, its, 32);
    uint64_t sec = its[0]; /* it_value.tv_sec */
    (void)its[1]; /* it_value.tv_nsec */
    uint64_t interval_sec = its[2]; /* it_interval.tv_sec */
    (void)its[3]; /* it_interval.tv_nsec */
    uint64_t flags_set = (flags & TFD_TIMER_ABSTIME) ? 1 : 0;
    uint64_t flags_cur = spin_lock_irqsave(&s->lock);
    if (old_value_uva && vmm_user_range_valid(t->cr3, old_value_uva, 32, 1)) {
        uint64_t old_its[4] = { s->expiry > g_timer_ticks ? s->expiry - g_timer_ticks : 0, 0,
                                s->interval, 0 };
        vmm_copy_to_user(pml4, old_value_uva, old_its, 32);
    }
    s->expiry = flags_set ? sec : g_timer_ticks + sec;
    s->interval = interval_sec;
    spin_unlock_irqrestore(&s->lock, flags_cur);
    file_decref(f);
    return 0;
}

int timerfd_gettime_fd(struct task *t, int fd, uint64_t curr_value_uva) {
    struct file *f = fd_get(t, fd);
    if (!f || f->ino->kind != INODE_TIMERFD) return -EBADF;
    struct timerfd_state *s = (struct timerfd_state *)f->ino->data;
    if (!s) { file_decref(f); return -EINVAL; }
    uint64_t its[4] = { 0 };
    uint64_t *pml4 = (uint64_t *)(HHDM_BASE + t->cr3);
    uint64_t flags = spin_lock_irqsave(&s->lock);
    if (s->expiry > g_timer_ticks) its[0] = s->expiry - g_timer_ticks;
    its[2] = s->interval;
    spin_unlock_irqrestore(&s->lock, flags);
    if (!vmm_user_range_valid(t->cr3, curr_value_uva, 32, 1)) { file_decref(f); return -EFAULT; }
    vmm_copy_to_user(pml4, curr_value_uva, its, 32);
    file_decref(f);
    return 0;
}

/* timer tick expiry check - called from sched_on_timer_tick */
void timerfd_tick_check(void) {
    uint64_t now = g_timer_ticks;
    uint64_t tflags = spin_lock_irqsave(&g_timerfd_lock);
    for (int i = 0; i < MAX_TIMERFDS; i++) {
        struct timerfd_state *s = g_timerfd_list[i];
        if (!s) continue;
        if (s->expiry > 0 && now >= s->expiry && s->rwait) {
            struct task *w = s->rwait;
            s->rwait = NULL;
            if (s->interval > 0) {
                s->expiry = now + s->interval;
            } else {
                s->expiry = 0; /* one-shot consumed */
            }
            spin_unlock_irqrestore(&g_timerfd_lock, tflags);
            sched_wake_task(w);
            /* re-acquire and continue */
            tflags = spin_lock_irqsave(&g_timerfd_lock);
        }
    }
    spin_unlock_irqrestore(&g_timerfd_lock, tflags);
}
