#include <kernel/fs.h>
#include <kernel/proc.h>
#include <kernel/heap.h>
#include <kernel/spinlock.h>

extern void *memset(void *dst, int c, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);

#define EAGAIN 11
#define ENOMEM 12
#define EINVAL 22
#define EPIPE 32

#define PIPE_CAP 4096

struct pipebuf {
    char buf[PIPE_CAP];
    size_t rpos;
    size_t wpos;
    size_t count;
    int readers;
    int writers;
    struct task *rwait;
    struct task *wwait;
    spinlock_t lock;
};

/* file->priv: 0 = read end, 1 = write end. */

static int pipe_read(struct file *f, void *buf, size_t len, size_t *out) {
    struct pipebuf *p = (struct pipebuf *)f->ino->data;
    if (!p) return -EINVAL;
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&p->lock);
        if (p->count > 0) {
            size_t n = len < p->count ? len : p->count;
            char *dst = (char *)buf;
            size_t first = PIPE_CAP - p->rpos;
            if (first > n) first = n;
            memcpy(dst, p->buf + p->rpos, first);
            if (n > first)
                memcpy(dst + first, p->buf, n - first);
            p->rpos = (p->rpos + n) % PIPE_CAP;
            p->count -= n;
            struct task *w = p->wwait;
            p->wwait = NULL;
            spin_unlock_irqrestore(&p->lock, flags);
            if (w) sched_wake_task(w);
            *out = n;
            return 0;
        }
        if (p->writers == 0) {
            spin_unlock_irqrestore(&p->lock, flags);
            *out = 0; /* EOF */
            return 0;
        }
        if (f->flags & O_NONBLOCK) {
            spin_unlock_irqrestore(&p->lock, flags);
            return -EAGAIN;
        }
        p->rwait = sched_current();
        spin_unlock_irqrestore(&p->lock, flags);
        sched_block_current(0);
    }
}

static int pipe_write(struct file *f, const void *buf, size_t len, size_t *out) {
    struct pipebuf *p = (struct pipebuf *)f->ino->data;
    if (!p) return -EINVAL;
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&p->lock);
        if (p->readers == 0) {
            spin_unlock_irqrestore(&p->lock, flags);
            return -EPIPE;
        }
        if (p->count < PIPE_CAP) {
            size_t space = PIPE_CAP - p->count;
            size_t n = len < space ? len : space;
            const char *src = (const char *)buf;
            size_t first = PIPE_CAP - p->wpos;
            if (first > n) first = n;
            memcpy(p->buf + p->wpos, src, first);
            if (n > first)
                memcpy(p->buf, src + first, n - first);
            p->wpos = (p->wpos + n) % PIPE_CAP;
            p->count += n;
            struct task *r = p->rwait;
            p->rwait = NULL;
            spin_unlock_irqrestore(&p->lock, flags);
            if (r) sched_wake_task(r);
            *out = n;
            return 0;
        }
        if (f->flags & O_NONBLOCK) {
            spin_unlock_irqrestore(&p->lock, flags);
            return -EAGAIN;
        }
        p->wwait = sched_current();
        spin_unlock_irqrestore(&p->lock, flags);
        sched_block_current(0);
    }
}

static void pipe_release(struct file *f) {
    struct pipebuf *p = (struct pipebuf *)f->ino->data;
    if (!p) return;
    int is_write = (f->priv != NULL);
    struct task *other = NULL;
    uint64_t flags = spin_lock_irqsave(&p->lock);
    if (is_write) {
        if (p->writers > 0) p->writers--;
        other = p->rwait;
        p->rwait = NULL;
    } else {
        if (p->readers > 0) p->readers--;
        other = p->wwait;
        p->wwait = NULL;
    }
    spin_unlock_irqrestore(&p->lock, flags);
    if (other) sched_wake_task(other);
}

static void pipe_destroy(struct inode *ino) {
    kfree(ino->data);
    kfree(ino);
}

static const struct inode_ops pipe_ops = {
    .read = pipe_read,
    .write = pipe_write,
    .readdir = NULL,
    .truncate = NULL,
    .llseek = NULL,
    .release = pipe_release,
    .destroy = pipe_destroy,
};

int vfs_pipe(struct task *t, int fds[2], int flags) {
    struct pipebuf *p = (struct pipebuf *)kzalloc(sizeof(*p));
    if (!p) return -ENOMEM;
    p->readers = 1;
    p->writers = 1;
    struct inode *ino = inode_new(INODE_PIPE, 0644, 0, 0, &pipe_ops, p, NULL, 0);
    if (!ino) { kfree(p); return -ENOMEM; }
    inode_incref(ino); /* second file holds the second ref */

    struct file *rf = (struct file *)kzalloc(sizeof(*rf));
    struct file *wf = (struct file *)kzalloc(sizeof(*wf));
    if (!rf || !wf) {
        kfree(rf); kfree(wf);
        inode_decref(ino);
        inode_decref(ino);
        return -ENOMEM;
    }
    rf->ino = ino;
    rf->flags = O_RDONLY | (flags & O_NONBLOCK);
    rf->refs = 1;
    rf->priv = NULL;
    rf->path[0] = '|';
    rf->path[1] = 0;
    wf->ino = ino;
    wf->flags = O_WRONLY | (flags & O_NONBLOCK);
    wf->refs = 1;
    wf->priv = (void *)(uintptr_t)1;
    wf->path[0] = '|';
    wf->path[1] = 0;

    int rfd = fd_alloc(t, rf);
    if (rfd < 0) {
        /* Undo the reader end (writers count adjusted in release). */
        file_decref(rf);
        file_decref(wf);
        return rfd;
    }
    int wfd = fd_alloc(t, wf);
    if (wfd < 0) {
        fd_close(t, rfd);
        file_decref(wf);
        return wfd;
    }
    fds[0] = rfd;
    fds[1] = wfd;
    return 0;
}

/* Poll readiness for one pipe end. events/revents use Linux POLL* bits. */
int pipe_poll(struct file *f, short events, short *rev) {
    struct pipebuf *p = (struct pipebuf *)f->ino->data;
    (void)events;
    if (!p) { *rev = 0x20; return 1; } /* POLLNVAL */
    uint64_t flags = spin_lock_irqsave(&p->lock);
    short r = 0;
    if (f->priv == NULL) { /* read end */
        if (p->count > 0) r |= 0x001; /* POLLIN */
        if (p->writers == 0) r |= 0x010 | 0x001; /* POLLHUP on EOF */
    } else { /* write end */
        if (p->readers == 0) r |= 0x008; /* POLLERR */
        else if (p->count < PIPE_CAP) r |= 0x004; /* POLLOUT */
    }
    spin_unlock_irqrestore(&p->lock, flags);
    *rev = r;
    return r != 0;
}
