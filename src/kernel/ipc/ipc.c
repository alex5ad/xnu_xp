/*
 * ipc.c - phase 2 hybrid-kernel IPC substrate.
 *
 * Implements per-task capability handle tables, bounded message endpoints
 * with blocking send/recv, and page grants backed by externally owned
 * physical frames (the same PTE_EXTERNAL mechanism used by shmfs).
 *
 * Object tables are static and never move: tasks hold pointers to slots,
 * and a slot is only recycled after every handle/mapping reference to it
 * has been dropped.  Lock order is ipc_lock -> endpoint/grant lock; waiter
 * wakeups are collected under the object lock and delivered after dropping
 * both locks.  The blocking pattern mirrors fs/pipe.c (condition recheck
 * loop around sched_block_current()).
 */
#include <kernel/ipc.h>
#include <kernel/heap.h>
#include <kernel/pmm.h>
#include <kernel/proc.h>
#include <kernel/serial.h>
#include <kernel/spinlock.h>
#include <kernel/vmm.h>

extern void *memset(void *dst, int c, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);

#define IPC_EPERM   1
#define IPC_ENOENT  2
#define IPC_EIO     5
#define IPC_EBADF   9
#define IPC_EAGAIN  11
#define IPC_ENOMEM  12
#define IPC_EFAULT  14
#define IPC_EINVAL  22
#define IPC_EMFILE  24
#define IPC_ENOSPC  28
#define IPC_EPIPE   32

#define PROT_READ_VALUE  0x1U
#define PROT_WRITE_VALUE 0x2U
#define PROT_EXEC_VALUE  0x4U

struct ipc_endpoint {
    int used;
    uint64_t generation;
    int owner_pid;
    int send_refs;
    int recv_refs;
    struct ipc_msg queue[IPC_QUEUE_CAP];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    struct task *send_waiters[IPC_MAX_WAITERS];
    int send_wait_count;
    struct task *recv_waiters[IPC_MAX_WAITERS];
    int recv_wait_count;
    spinlock_t lock;
};

struct ipc_grant {
    int used;
    uint64_t generation;
    uint64_t token;
    int owner_pid;
    uint64_t len;              /* requested length */
    uint32_t max_prot;
    uint32_t npages;           /* allocated capacity */
    paddr_t *pages;
    int owner_refs;
    int map_refs;
    int revoked;
    spinlock_t lock;
};

static spinlock_t ipc_lock = SPINLOCK_INIT;
static struct ipc_endpoint ipc_endpoints[IPC_MAX_ENDPOINTS];
static struct ipc_grant ipc_grants[IPC_MAX_GRANTS];

static uint64_t next_endpoint_generation = 1;
static uint64_t next_grant_generation = 1;
static uint64_t next_handle_generation = 1;
static uint64_t grant_token_counter = 0x9e3779b97f4a7c15ULL;

void ipc_init(void) {
    for (int i = 0; i < IPC_MAX_ENDPOINTS; i++)
        spinlock_init(&ipc_endpoints[i].lock);
    for (int i = 0; i < IPC_MAX_GRANTS; i++)
        spinlock_init(&ipc_grants[i].lock);
    serial_write("[ipc] hybrid IPC substrate initialized "
                 "(endpoints/handles/page-grants)\n");
}

/* ------------------------------------------------------------------ */
/* waiter lists (caller holds the endpoint lock)                       */
/* ------------------------------------------------------------------ */

static int waiter_contains(struct task **list, int count, struct task *t) {
    for (int i = 0; i < count; i++)
        if (list[i] == t) return 1;
    return 0;
}

static void waiter_remove(struct task **list, int *count, struct task *t) {
    for (int i = 0; i < *count; i++) {
        if (list[i] == t) {
            for (int j = i + 1; j < *count; j++) list[j - 1] = list[j];
            (*count)--;
            list[*count] = NULL;
            return;
        }
    }
}

static int waiter_add(struct task **list, int *count, struct task *t) {
    if (waiter_contains(list, *count, t)) return 0;
    if (*count >= IPC_MAX_WAITERS) return -1;
    list[*count] = t;
    (*count)++;
    return 0;
}

static struct task *waiter_pop(struct task **list, int *count) {
    if (*count <= 0) return NULL;
    struct task *t = list[0];
    for (int i = 1; i < *count; i++) list[i - 1] = list[i];
    (*count)--;
    list[*count] = NULL;
    return t;
}

static void waiters_pop_all(struct task **list, int *count,
                            struct task **wake, int *nwake, int wake_cap) {
    while (*count > 0) {
        struct task *t = waiter_pop(list, count);
        if (t && *nwake < wake_cap) wake[(*nwake)++] = t;
    }
}

static void wake_tasks(struct task **wake, int nwake) {
    for (int i = 0; i < nwake; i++) sched_wake_task(wake[i]);
}

/* ------------------------------------------------------------------ */
/* handle table helpers (caller holds ipc_lock for *_locked)           */
/* ------------------------------------------------------------------ */

static uint64_t make_handle(uint64_t generation, int slot) {
    return (generation << 6) | (uint64_t)(uint32_t)slot;
}

static struct ipc_handle *handle_lookup_locked(struct task *t,
                                               uint64_t handle) {
    if (!t) return NULL;
    int slot = (int)(handle & (IPC_MAX_HANDLES - 1));
    uint64_t generation = handle >> 6;
    struct ipc_handle *h = &t->ipc_handles[slot];
    if (!h->used || h->generation != generation) return NULL;
    return h;
}

static int handle_alloc_locked(struct task *t, enum ipc_handle_kind kind,
                               void *object, uint32_t rights,
                               uint64_t *handle_out) {
    for (int i = 0; i < IPC_MAX_HANDLES; i++) {
        struct ipc_handle *h = &t->ipc_handles[i];
        if (h->used) continue;
        uint64_t generation = next_handle_generation++;
        if (generation == 0) generation = next_handle_generation++;
        memset(h, 0, sizeof(*h));
        h->used = 1;
        h->kind = kind;
        h->generation = generation;
        h->object = object;
        h->rights = rights;
        *handle_out = make_handle(generation, i);
        return 0;
    }
    return -IPC_EMFILE;
}

/* ------------------------------------------------------------------ */
/* endpoint lifecycle                                                  */
/* ------------------------------------------------------------------ */

static void endpoint_clear_locked(struct ipc_endpoint *ep) {
    /* ipc_lock held; ep->lock held by caller (or never published). */
    memset(ep, 0, sizeof(*ep));
    spinlock_init(&ep->lock);
}

static void endpoint_maybe_free_locked(struct ipc_endpoint *ep) {
    if (ep->used && ep->send_refs <= 0 && ep->recv_refs <= 0)
        endpoint_clear_locked(ep);
}

/* Drop one handle entry.  Caller holds ipc_lock and passes a valid entry.
 * Woken waiters are appended to wake[] for delivery after unlock. */
static void handle_drop_entry_locked(struct task *t,
                                     struct ipc_handle *entry,
                                     struct task **wake, int *nwake,
                                     int wake_cap) {
    enum ipc_handle_kind kind = entry->kind;
    void *object = entry->object;
    uint32_t rights = entry->rights;
    memset(entry, 0, sizeof(*entry));

    if (kind == IPC_HANDLE_ENDPOINT) {
        struct ipc_endpoint *ep = (struct ipc_endpoint *)object;
        uint64_t flags = spin_lock_irqsave(&ep->lock);
        waiter_remove(ep->send_waiters, &ep->send_wait_count, t);
        waiter_remove(ep->recv_waiters, &ep->recv_wait_count, t);
        if ((rights & IPC_RIGHT_SEND) && ep->send_refs > 0) ep->send_refs--;
        if ((rights & IPC_RIGHT_RECV) && ep->recv_refs > 0) ep->recv_refs--;
        if ((rights & IPC_RIGHT_SEND) && ep->send_refs == 0)
            waiters_pop_all(ep->recv_waiters, &ep->recv_wait_count,
                            wake, nwake, wake_cap);
        if ((rights & IPC_RIGHT_RECV) && ep->recv_refs == 0)
            waiters_pop_all(ep->send_waiters, &ep->send_wait_count,
                            wake, nwake, wake_cap);
        endpoint_maybe_free_locked(ep);
        spin_unlock_irqrestore(&ep->lock, flags);
    } else if (kind == IPC_HANDLE_GRANT) {
        struct ipc_grant *g = (struct ipc_grant *)object;
        uint64_t flags = spin_lock_irqsave(&g->lock);
        if ((rights & IPC_RIGHT_OWNER) && g->owner_refs > 0) g->owner_refs--;
        /* grant_maybe_free_locked is defined below via a helper call. */
        extern void ipc_grant_maybe_free_locked(struct ipc_grant *g);
        ipc_grant_maybe_free_locked(g);
        spin_unlock_irqrestore(&g->lock, flags);
    }
}

int ipc_endpoint_create(struct task *t) {
    if (!t) return -IPC_EINVAL;
    uint64_t handle = 0;
    uint64_t flags = spin_lock_irqsave(&ipc_lock);

    struct ipc_endpoint *ep = NULL;
    for (int i = 0; i < IPC_MAX_ENDPOINTS; i++) {
        if (!ipc_endpoints[i].used) { ep = &ipc_endpoints[i]; break; }
    }
    if (!ep) {
        spin_unlock_irqrestore(&ipc_lock, flags);
        return -IPC_ENOSPC;
    }

    memset(ep, 0, sizeof(*ep));
    spinlock_init(&ep->lock);
    ep->used = 1;
    ep->generation = next_endpoint_generation++;
    if (ep->generation == 0) ep->generation = next_endpoint_generation++;
    ep->owner_pid = t->id;
    ep->send_refs = 1;
    ep->recv_refs = 1;

    int rc = handle_alloc_locked(t, IPC_HANDLE_ENDPOINT, ep,
                                 IPC_RIGHT_SEND | IPC_RIGHT_RECV, &handle);
    if (rc != 0) {
        endpoint_clear_locked(ep);
        spin_unlock_irqrestore(&ipc_lock, flags);
        return rc;
    }
    spin_unlock_irqrestore(&ipc_lock, flags);
    return (int)handle;
}

int ipc_handle_close(struct task *t, uint64_t handle) {
    if (!t) return -IPC_EINVAL;
    struct task *wake[64];
    int nwake = 0;
    uint64_t flags = spin_lock_irqsave(&ipc_lock);
    struct ipc_handle *entry = handle_lookup_locked(t, handle);
    if (!entry) {
        spin_unlock_irqrestore(&ipc_lock, flags);
        return -IPC_EBADF;
    }
    handle_drop_entry_locked(t, entry, wake, &nwake, 64);
    spin_unlock_irqrestore(&ipc_lock, flags);
    wake_tasks(wake, nwake);
    return 0;
}

static struct ipc_endpoint *endpoint_lookup(struct task *t, uint64_t handle,
                                            uint32_t *rights_out) {
    if (!t) return NULL;
    uint64_t flags = spin_lock_irqsave(&ipc_lock);
    struct ipc_handle *entry = handle_lookup_locked(t, handle);
    if (!entry || entry->kind != IPC_HANDLE_ENDPOINT) {
        spin_unlock_irqrestore(&ipc_lock, flags);
        return NULL;
    }
    struct ipc_endpoint *ep = (struct ipc_endpoint *)entry->object;
    if (rights_out) *rights_out = entry->rights;
    spin_unlock_irqrestore(&ipc_lock, flags);
    return ep;
}

int ipc_send(struct task *t, uint64_t handle, const struct ipc_msg *msg,
             uint32_t flags) {
    if (!t || !msg) return -IPC_EINVAL;
    if (flags & ~IPC_SEND_NONBLOCK) return -IPC_EINVAL;
    if (msg->len > IPC_MSG_MAX) return -IPC_EINVAL;

    uint32_t rights = 0;
    struct ipc_endpoint *ep = endpoint_lookup(t, handle, &rights);
    if (!ep) return -IPC_EBADF;
    if (!(rights & IPC_RIGHT_SEND)) return -IPC_EPERM;

    /* Build the stored message once: zero-fill beyond len so userspace
     * never receives stale kernel stack bytes in the payload tail. */
    struct ipc_msg stored;
    memset(&stored, 0, sizeof(stored));
    stored.len = msg->len;
    stored.type = msg->type;
    stored.sender_pid = (int32_t)t->id;
    stored.flags = msg->flags;
    if (msg->len) memcpy(stored.data, msg->data, msg->len);

    for (;;) {
        uint64_t eflags = spin_lock_irqsave(&ep->lock);
        if (!ep->used || ep->recv_refs == 0) {
            spin_unlock_irqrestore(&ep->lock, eflags);
            return -IPC_EPIPE;
        }
        if (ep->count < IPC_QUEUE_CAP) {
            ep->queue[ep->tail] = stored;
            ep->tail = (ep->tail + 1) % IPC_QUEUE_CAP;
            ep->count++;
            struct task *w = waiter_pop(ep->recv_waiters,
                                        &ep->recv_wait_count);
            spin_unlock_irqrestore(&ep->lock, eflags);
            if (w) sched_wake_task(w);
            return 0;
        }
        if (flags & IPC_SEND_NONBLOCK) {
            spin_unlock_irqrestore(&ep->lock, eflags);
            return -IPC_EAGAIN;
        }
        if (waiter_add(ep->send_waiters, &ep->send_wait_count, t) != 0) {
            spin_unlock_irqrestore(&ep->lock, eflags);
            return -IPC_EAGAIN; /* waiter table full: treated as try-later */
        }
        spin_unlock_irqrestore(&ep->lock, eflags);
        sched_block_current(0);
    }
}

int ipc_recv(struct task *t, uint64_t handle, struct ipc_msg *out,
             uint32_t flags) {
    if (!t || !out) return -IPC_EINVAL;
    if (flags & ~IPC_RECV_NONBLOCK) return -IPC_EINVAL;

    uint32_t rights = 0;
    struct ipc_endpoint *ep = endpoint_lookup(t, handle, &rights);
    if (!ep) return -IPC_EBADF;
    if (!(rights & IPC_RIGHT_RECV)) return -IPC_EPERM;

    for (;;) {
        uint64_t eflags = spin_lock_irqsave(&ep->lock);
        if (!ep->used) {
            spin_unlock_irqrestore(&ep->lock, eflags);
            return -IPC_EPIPE;
        }
        if (ep->count > 0) {
            *out = ep->queue[ep->head];
            ep->head = (ep->head + 1) % IPC_QUEUE_CAP;
            ep->count--;
            struct task *w = waiter_pop(ep->send_waiters,
                                        &ep->send_wait_count);
            spin_unlock_irqrestore(&ep->lock, eflags);
            if (w) sched_wake_task(w);
            return 0;
        }
        if (ep->send_refs == 0) {
            /* EOF: all SEND rights are gone and the queue is drained. */
            memset(out, 0, sizeof(*out));
            spin_unlock_irqrestore(&ep->lock, eflags);
            return 0;
        }
        if (flags & IPC_RECV_NONBLOCK) {
            spin_unlock_irqrestore(&ep->lock, eflags);
            return -IPC_EAGAIN;
        }
        if (waiter_add(ep->recv_waiters, &ep->recv_wait_count, t) != 0) {
            spin_unlock_irqrestore(&ep->lock, eflags);
            return -IPC_EAGAIN;
        }
        spin_unlock_irqrestore(&ep->lock, eflags);
        sched_block_current(0);
    }
}

/* ------------------------------------------------------------------ */
/* page grants                                                          */
/* ------------------------------------------------------------------ */

static uint64_t splitmix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

static void grant_clear_locked(struct ipc_grant *g) {
    /* ipc_lock held.  Frees backing frames and resets the slot. */
    if (g->pages) {
        for (uint32_t i = 0; i < g->npages; i++)
            if (g->pages[i]) pmm_free_page(g->pages[i]);
        kfree(g->pages);
    }
    memset(g, 0, sizeof(*g));
    spinlock_init(&g->lock);
}

void ipc_grant_maybe_free_locked(struct ipc_grant *g) {
    /* ipc_lock and g->lock held. */
    if (g && g->used && g->owner_refs <= 0 && g->map_refs <= 0)
        grant_clear_locked(g);
}

int ipc_grant_create(struct task *t, uint64_t len, uint32_t max_prot) {
    if (!t || len == 0 || len > IPC_GRANT_MAX_BYTES) return -IPC_EINVAL;
    if ((max_prot & ~(PROT_READ_VALUE | PROT_WRITE_VALUE | PROT_EXEC_VALUE)) ||
        max_prot == 0)
        return -IPC_EINVAL;
    if ((max_prot & PROT_WRITE_VALUE) && (max_prot & PROT_EXEC_VALUE))
        return -IPC_EPERM; /* W^X, matching the mmap policy */

    uint32_t npages = (uint32_t)((len + PAGE_SIZE - 1) / PAGE_SIZE);
    uint64_t handle = 0;
    uint64_t flags = spin_lock_irqsave(&ipc_lock);

    struct ipc_grant *g = NULL;
    for (int i = 0; i < IPC_MAX_GRANTS; i++) {
        if (!ipc_grants[i].used) { g = &ipc_grants[i]; break; }
    }
    if (!g) {
        spin_unlock_irqrestore(&ipc_lock, flags);
        return -IPC_ENOSPC;
    }

    memset(g, 0, sizeof(*g));
    spinlock_init(&g->lock);
    g->used = 1;
    g->generation = next_grant_generation++;
    if (g->generation == 0) g->generation = next_grant_generation++;
    g->owner_pid = t->id;
    g->len = len;
    g->max_prot = max_prot;
    g->npages = npages;
    g->owner_refs = 1;

    g->pages = (paddr_t *)kzalloc((size_t)npages * sizeof(paddr_t));
    if (!g->pages) {
        grant_clear_locked(g);
        spin_unlock_irqrestore(&ipc_lock, flags);
        return -IPC_ENOMEM;
    }
    for (uint32_t i = 0; i < npages; i++) {
        g->pages[i] = pmm_alloc_page();
        if (!g->pages[i]) {
            grant_clear_locked(g);
            spin_unlock_irqrestore(&ipc_lock, flags);
            return -IPC_ENOMEM;
        }
    }

    /* Unique bearer token for this live grant. */
    for (;;) {
        uint64_t z = __atomic_add_fetch(&grant_token_counter,
                                        0x9e3779b97f4a7c15ULL,
                                        __ATOMIC_SEQ_CST);
        uint64_t token = splitmix64(z ^ (g->generation << 32) ^
                                    (uint64_t)(uint32_t)t->id ^
                                    (t->cr3 ? t->cr3 : 0x13579bdfULL) ^
                                    (uint64_t)(uintptr_t)g);
        if (token == 0) continue;
        int collision = 0;
        for (int i = 0; i < IPC_MAX_GRANTS; i++) {
            if (&ipc_grants[i] != g && ipc_grants[i].used &&
                ipc_grants[i].token == token) { collision = 1; break; }
        }
        if (!collision) { g->token = token; break; }
    }

    int rc = handle_alloc_locked(t, IPC_HANDLE_GRANT, g,
                                 IPC_RIGHT_OWNER | IPC_RIGHT_MAP |
                                 IPC_RIGHT_REVOKE, &handle);
    if (rc != 0) {
        grant_clear_locked(g);
        spin_unlock_irqrestore(&ipc_lock, flags);
        return rc;
    }
    spin_unlock_irqrestore(&ipc_lock, flags);
    return (int)handle;
}

static struct ipc_grant *grant_lookup_locked(struct task *t, uint64_t handle,
                                             uint32_t needed_rights,
                                             uint32_t *rights_out) {
    struct ipc_handle *entry = handle_lookup_locked(t, handle);
    if (!entry || entry->kind != IPC_HANDLE_GRANT) return NULL;
    if ((entry->rights & needed_rights) != needed_rights) return NULL;
    if (rights_out) *rights_out = entry->rights;
    return (struct ipc_grant *)entry->object;
}

int ipc_grant_info(struct task *t, uint64_t handle,
                   struct ipc_grant_info *out) {
    if (!t || !out) return -IPC_EINVAL;
    uint64_t flags = spin_lock_irqsave(&ipc_lock);
    struct ipc_grant *g = grant_lookup_locked(t, handle, IPC_RIGHT_OWNER,
                                              NULL);
    if (!g) {
        spin_unlock_irqrestore(&ipc_lock, flags);
        return -IPC_EBADF;
    }
    uint64_t gflags = spin_lock_irqsave(&g->lock);
    memset(out, 0, sizeof(*out));
    out->token = g->token;
    out->len = g->len;
    out->max_prot = g->max_prot;
    out->owner_pid = (uint32_t)g->owner_pid;
    out->owner_refs = (uint32_t)g->owner_refs;
    out->map_refs = (uint32_t)g->map_refs;
    out->revoked = g->revoked ? 1 : 0;
    spin_unlock_irqrestore(&g->lock, gflags);
    spin_unlock_irqrestore(&ipc_lock, flags);
    return 0;
}

int ipc_grant_revoke(struct task *t, uint64_t handle) {
    if (!t) return -IPC_EINVAL;
    uint64_t flags = spin_lock_irqsave(&ipc_lock);
    struct ipc_grant *g = grant_lookup_locked(t, handle,
                                              IPC_RIGHT_OWNER |
                                              IPC_RIGHT_REVOKE, NULL);
    if (!g) {
        spin_unlock_irqrestore(&ipc_lock, flags);
        return -IPC_EBADF;
    }
    /* Phase 2 revoke semantics: seal the grant against new mappings.
     * Already-established mappings stay live until munmap/exit; a later
     * phase will forcibly unmap them (see the plan doc). */
    uint64_t gflags = spin_lock_irqsave(&g->lock);
    g->revoked = 1;
    spin_unlock_irqrestore(&g->lock, gflags);
    spin_unlock_irqrestore(&ipc_lock, flags);
    return 0;
}

/* Insert PTE_EXTERNAL mappings for g into t at [base, base+len).
 * Caller holds ipc_lock.  Takes g->lock itself. */
static int grant_map_into(struct task *t, struct ipc_grant *g,
                          uint64_t base, uint64_t len, uint32_t prot) {
    if (!t || !t->cr3 || !g) return -IPC_EINVAL;
    if ((base & (PAGE_SIZE - 1)) || (len & (PAGE_SIZE - 1)) || len == 0)
        return -IPC_EINVAL;
    if (prot & ~(PROT_READ_VALUE | PROT_WRITE_VALUE | PROT_EXEC_VALUE))
        return -IPC_EINVAL;
    if ((prot & PROT_WRITE_VALUE) && (prot & PROT_EXEC_VALUE))
        return -IPC_EPERM;

    struct ipc_map_record *rec =
        (struct ipc_map_record *)kzalloc(sizeof(*rec));
    uint32_t *mm_refs = (uint32_t *)kzalloc(sizeof(uint32_t));
    if (!rec || !mm_refs) {
        kfree(rec);
        kfree(mm_refs);
        return -IPC_ENOMEM;
    }
    *mm_refs = 1;

    uint64_t gflags = spin_lock_irqsave(&g->lock);
    if (!g->used) {
        spin_unlock_irqrestore(&g->lock, gflags);
        kfree(rec); kfree(mm_refs);
        return -IPC_ENOENT;
    }
    if (g->revoked) {
        spin_unlock_irqrestore(&g->lock, gflags);
        kfree(rec); kfree(mm_refs);
        return -IPC_EPERM;
    }
    if ((prot & ~g->max_prot) != 0) {
        spin_unlock_irqrestore(&g->lock, gflags);
        kfree(rec); kfree(mm_refs);
        return -IPC_EPERM;
    }
    if (len > (uint64_t)g->npages * PAGE_SIZE) {
        spin_unlock_irqrestore(&g->lock, gflags);
        kfree(rec); kfree(mm_refs);
        return -IPC_EINVAL;
    }

    uint64_t pte_flags = PTE_NX;
    if (prot & PROT_WRITE_VALUE) pte_flags |= PTE_WRITE;
    if (prot & PROT_EXEC_VALUE) pte_flags &= ~PTE_NX;

    uint64_t *pml4 = (uint64_t *)(HHDM_BASE + t->cr3);
    uint64_t count = len / PAGE_SIZE;
    g->map_refs++;
    for (uint64_t i = 0; i < count; i++) {
        if (vmm_map_external_user_page(pml4, base + i * PAGE_SIZE,
                                       g->pages[i], pte_flags) != 0) {
            for (uint64_t j = 0; j < i; j++)
                vmm_unmap_user_page(pml4, base + j * PAGE_SIZE);
            g->map_refs--;
            spin_unlock_irqrestore(&g->lock, gflags);
            kfree(rec); kfree(mm_refs);
            return -IPC_ENOMEM;
        }
    }

    memset(rec, 0, sizeof(*rec));
    rec->task = t;
    rec->grant = g;
    rec->base = base;
    rec->len = len;
    rec->outstanding = len;
    rec->mm_lease_refs = mm_refs;
    rec->next = t->ipc_maps;
    t->ipc_maps = rec;
    spin_unlock_irqrestore(&g->lock, gflags);
    return 0;
}

int ipc_grant_map_handle(struct task *t, uint64_t handle, uint64_t base,
                         uint64_t len, uint32_t prot) {
    if (!t) return -IPC_EINVAL;
    uint64_t flags = spin_lock_irqsave(&ipc_lock);
    struct ipc_grant *g = grant_lookup_locked(t, handle, IPC_RIGHT_MAP,
                                              NULL);
    if (!g) {
        spin_unlock_irqrestore(&ipc_lock, flags);
        return -IPC_EBADF;
    }
    int rc = grant_map_into(t, g, base, len, prot);
    spin_unlock_irqrestore(&ipc_lock, flags);
    return rc;
}

int ipc_grant_map_token(struct task *t, uint64_t token, uint64_t base,
                        uint64_t len, uint32_t prot) {
    if (!t || token == 0) return -IPC_EINVAL;
    uint64_t flags = spin_lock_irqsave(&ipc_lock);
    struct ipc_grant *g = NULL;
    for (int i = 0; i < IPC_MAX_GRANTS; i++) {
        if (ipc_grants[i].used && ipc_grants[i].token == token) {
            g = &ipc_grants[i];
            break;
        }
    }
    if (!g) {
        spin_unlock_irqrestore(&ipc_lock, flags);
        return -IPC_ENOENT;
    }
    int rc = grant_map_into(t, g, base, len, prot);
    spin_unlock_irqrestore(&ipc_lock, flags);
    return rc;
}

/* ------------------------------------------------------------------ */
/* mapping-record release                                              */
/* ------------------------------------------------------------------ */

/* Unmap pages of rec that still point at the grant's frames.  Protects
 * against holes that were munmap()ed and remapped to something else.
 * Caller holds ipc_lock and g->lock. */
static void grant_unmap_matching_pages(struct task *t,
                                       struct ipc_map_record *rec) {
    struct ipc_grant *g = rec->grant;
    if (!t || !t->cr3 || !g || !g->pages) return;
    uint64_t *pml4 = (uint64_t *)(HHDM_BASE + t->cr3);
    for (uint64_t va = rec->base; va < rec->base + rec->len; va += PAGE_SIZE) {
        uint64_t idx = (va - rec->base) / PAGE_SIZE;
        if (idx >= g->npages) continue;
        if (vmm_user_va_to_phys(pml4, va) == g->pages[idx])
            vmm_unmap_user_page(pml4, va);
    }
}

/* Drop one mapping record's lease.  Caller holds ipc_lock.  The record
 * itself is freed by the caller.  When unmap_matching is set and this was
 * the last alias for the mm, the mapping is torn down first. */
static void release_map_record_locked(struct task *t,
                                      struct ipc_map_record *rec,
                                      int unmap_matching) {
    struct ipc_grant *g = rec->grant;
    uint32_t left = 1;
    if (rec->mm_lease_refs)
        left = __atomic_sub_fetch(rec->mm_lease_refs, 1, __ATOMIC_SEQ_CST);
    if (left != 0) return; /* sibling threads still share this mm lease */

    uint64_t gflags = spin_lock_irqsave(&g->lock);
    if (unmap_matching) grant_unmap_matching_pages(t, rec);
    if (g->used && g->map_refs > 0) g->map_refs--;
    ipc_grant_maybe_free_locked(g);
    spin_unlock_irqrestore(&g->lock, gflags);
    kfree(rec->mm_lease_refs);
    rec->mm_lease_refs = NULL;
}

void ipc_grant_note_unmap(struct task *t, uint64_t base, uint64_t len) {
    if (!t || len == 0) return;
    uint64_t end = base + len;
    if (end < base) return;
    uint64_t flags = spin_lock_irqsave(&ipc_lock);
    struct ipc_map_record **pp = &t->ipc_maps;
    while (*pp) {
        struct ipc_map_record *rec = *pp;
        uint64_t rec_end = rec->base + rec->len;
        uint64_t lo = base > rec->base ? base : rec->base;
        uint64_t hi = end < rec_end ? end : rec_end;
        if (hi > lo) {
            uint64_t overlap = hi - lo;
            if (overlap > rec->outstanding) overlap = rec->outstanding;
            rec->outstanding -= overlap;
            if (rec->outstanding == 0) {
                *pp = rec->next;
                rec->next = NULL;
                release_map_record_locked(t, rec, 0);
                kfree(rec);
                continue;
            }
        }
        pp = &rec->next;
    }
    spin_unlock_irqrestore(&ipc_lock, flags);
}

/* ------------------------------------------------------------------ */
/* task lifecycle                                                      */
/* ------------------------------------------------------------------ */

static void copy_handles_locked(struct task *child, struct task *parent) {
    for (int i = 0; i < IPC_MAX_HANDLES; i++) {
        struct ipc_handle *src = &parent->ipc_handles[i];
        if (!src->used) continue;
        struct ipc_handle *dst = &child->ipc_handles[i];
        *dst = *src;
        if (src->kind == IPC_HANDLE_ENDPOINT) {
            struct ipc_endpoint *ep =
                (struct ipc_endpoint *)src->object;
            uint64_t eflags = spin_lock_irqsave(&ep->lock);
            if (src->rights & IPC_RIGHT_SEND) ep->send_refs++;
            if (src->rights & IPC_RIGHT_RECV) ep->recv_refs++;
            spin_unlock_irqrestore(&ep->lock, eflags);
        } else if (src->kind == IPC_HANDLE_GRANT) {
            struct ipc_grant *g = (struct ipc_grant *)src->object;
            uint64_t gflags = spin_lock_irqsave(&g->lock);
            if (src->rights & IPC_RIGHT_OWNER) g->owner_refs++;
            spin_unlock_irqrestore(&g->lock, gflags);
        }
    }
}

void ipc_task_after_fork(struct task *child, struct task *parent) {
    if (!child || !parent || child == parent) return;
    uint64_t flags = spin_lock_irqsave(&ipc_lock);
    copy_handles_locked(child, parent);
    /* Fork gets a new mm: each inherited mapping is a new counted lease. */
    for (struct ipc_map_record *rec = parent->ipc_maps; rec; rec = rec->next) {
        struct ipc_map_record *copy =
            (struct ipc_map_record *)kzalloc(sizeof(*copy));
        uint32_t *refs = (uint32_t *)kzalloc(sizeof(uint32_t));
        if (!copy || !refs) { kfree(copy); kfree(refs); continue; }
        *refs = 1;
        *copy = *rec;
        copy->task = child;
        copy->mm_lease_refs = refs;
        copy->next = child->ipc_maps;
        child->ipc_maps = copy;
        struct ipc_grant *g = rec->grant;
        uint64_t gflags = spin_lock_irqsave(&g->lock);
        if (g->used) g->map_refs++;
        spin_unlock_irqrestore(&g->lock, gflags);
    }
    spin_unlock_irqrestore(&ipc_lock, flags);
}

void ipc_task_after_thread_clone(struct task *child, struct task *parent) {
    if (!child || !parent || child == parent) return;
    uint64_t flags = spin_lock_irqsave(&ipc_lock);
    copy_handles_locked(child, parent);
    /* Threads share one mm: alias records bump the shared lease counter
     * instead of taking a new grant lease. */
    for (struct ipc_map_record *rec = parent->ipc_maps; rec; rec = rec->next) {
        struct ipc_map_record *copy =
            (struct ipc_map_record *)kzalloc(sizeof(*copy));
        if (!copy) continue;
        *copy = *rec;
        copy->task = child;
        copy->mm_lease_refs = rec->mm_lease_refs;
        if (copy->mm_lease_refs)
            __atomic_add_fetch(copy->mm_lease_refs, 1, __ATOMIC_SEQ_CST);
        copy->next = child->ipc_maps;
        child->ipc_maps = copy;
    }
    spin_unlock_irqrestore(&ipc_lock, flags);
}

void ipc_task_before_exec(struct task *t) {
    if (!t) return;
    uint64_t flags = spin_lock_irqsave(&ipc_lock);
    while (t->ipc_maps) {
        struct ipc_map_record *rec = t->ipc_maps;
        t->ipc_maps = rec->next;
        rec->next = NULL;
        /* The old pml4 is destroyed by the exec path right after this;
         * external frames survive via PTE_EXTERNAL, so only leases drop. */
        release_map_record_locked(t, rec, 0);
        kfree(rec);
    }
    spin_unlock_irqrestore(&ipc_lock, flags);
    /* Handles intentionally survive exec (capability table is per-task,
     * not per-mm). */
}

void ipc_task_exit(struct task *t) {
    if (!t) return;
    struct task *wake[64];
    int nwake = 0;
    uint64_t flags = spin_lock_irqsave(&ipc_lock);

    while (t->ipc_maps) {
        struct ipc_map_record *rec = t->ipc_maps;
        t->ipc_maps = rec->next;
        rec->next = NULL;
        release_map_record_locked(t, rec, 1);
        kfree(rec);
    }

    for (int i = 0; i < IPC_MAX_HANDLES; i++) {
        if (t->ipc_handles[i].used)
            handle_drop_entry_locked(t, &t->ipc_handles[i],
                                     wake, &nwake, 64);
    }
    spin_unlock_irqrestore(&ipc_lock, flags);
    wake_tasks(wake, nwake);
}
