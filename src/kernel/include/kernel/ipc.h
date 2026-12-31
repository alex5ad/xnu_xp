#pragma once
#include <kernel/types.h>

/*
 * Hybrid-kernel IPC substrate (phase 2 scaffold).
 *
 * This header is the kernel/user ABI for the first xnu_xp IPC increment:
 * per-task capability handle tables, bounded message endpoints, and
 * page grants backed by externally owned physical frames.
 *
 * It intentionally does not move VFS, lwIP, or drivers out of the kernel
 * yet.  Those migrations are sequenced in docs/hybrid-kernel-plan.md.
 * The goal of this phase is to prove the mechanisms a hybrid kernel needs:
 *
 *   - an unguessable-enough local handle (slot + generation);
 *   - inheritable capabilities across fork and thread clone;
 *   - blocking send/recv with wakeups and close/EOF semantics;
 *   - bulk data transfer through shared pages instead of copying; and
 *   - cleanup when tasks exit or exec.
 *
 * Security note: grant tokens are bearer capability identifiers for this
 * prototype.  They are unique per live grant and disappear on revoke/close,
 * but the eventual service model must add sender authentication, rights
 * attenuation, revocation of existing mappings, and audit checks.
 */

#define IPC_MAX_HANDLES      64
#define IPC_MAX_ENDPOINTS    64
#define IPC_MAX_GRANTS       32
#define IPC_QUEUE_CAP        16
#define IPC_MAX_WAITERS      16
#define IPC_MSG_MAX          256
#define IPC_GRANT_MAX_PAGES  64
#define IPC_GRANT_MAX_BYTES  (IPC_GRANT_MAX_PAGES * PAGE_SIZE)

#define IPC_SEND_NONBLOCK    0x00000001U
#define IPC_RECV_NONBLOCK    0x00000001U

#define IPC_RIGHT_SEND       0x00000001U
#define IPC_RIGHT_RECV       0x00000002U
#define IPC_RIGHT_OWNER      0x00000004U
#define IPC_RIGHT_MAP        0x00000008U
#define IPC_RIGHT_REVOKE     0x00000010U

enum ipc_handle_kind {
    IPC_HANDLE_FREE = 0,
    IPC_HANDLE_ENDPOINT = 1,
    IPC_HANDLE_GRANT = 2,
};

/* One entry in a task's capability table.  The user-visible handle is
 * (generation << 6) | slot, with IPC_MAX_HANDLES == 64. */
struct ipc_handle {
    int used;
    enum ipc_handle_kind kind;
    uint64_t generation;
    void *object;       /* struct ipc_endpoint or struct ipc_grant */
    uint32_t rights;
};

/* Fixed-size IPC message.  `len` is the payload byte count (<=256);
 * bytes after `len` are zeroed by the kernel before delivery. */
struct ipc_msg {
    uint32_t len;
    uint32_t type;
    int32_t sender_pid;
    uint32_t flags;
    uint8_t data[IPC_MSG_MAX];
};
_Static_assert(sizeof(struct ipc_msg) == 272,
               "struct ipc_msg ABI size must remain stable");

/* Owner-visible grant metadata.  The token is the bearer capability a
 * receiver presents to SYS_ipc_grant_map_token. */
struct ipc_grant_info {
    uint64_t token;
    uint64_t len;
    uint32_t max_prot;
    uint32_t owner_pid;
    uint32_t owner_refs;
    uint32_t map_refs;
    uint32_t revoked;
    uint32_t reserved;
};
_Static_assert(sizeof(struct ipc_grant_info) == 40,
               "struct ipc_grant_info ABI size must remain stable");

struct ipc_endpoint;
struct ipc_grant;
struct task;

/* A live page-grant mapping inside one task/address space.  Thread clones
 * that share an mm get alias records pointing at the same mm_lease_refs
 * counter; forked children get fresh counters because they get a new mm. */
struct ipc_map_record {
    struct task *task;
    struct ipc_grant *grant;
    uint64_t base;
    uint64_t len;
    uint64_t outstanding;        /* bytes not yet munmap()ed */
    uint32_t *mm_lease_refs;
    struct ipc_map_record *next;
};

void ipc_init(void);

int ipc_endpoint_create(struct task *t);
int ipc_handle_close(struct task *t, uint64_t handle);
int ipc_send(struct task *t, uint64_t handle,
             const struct ipc_msg *msg, uint32_t flags);
int ipc_recv(struct task *t, uint64_t handle,
             struct ipc_msg *out, uint32_t flags);

int ipc_grant_create(struct task *t, uint64_t len, uint32_t max_prot);
int ipc_grant_info(struct task *t, uint64_t handle,
                   struct ipc_grant_info *out);
int ipc_grant_map_handle(struct task *t, uint64_t handle, uint64_t base,
                         uint64_t len, uint32_t prot);
int ipc_grant_map_token(struct task *t, uint64_t token, uint64_t base,
                        uint64_t len, uint32_t prot);
int ipc_grant_revoke(struct task *t, uint64_t handle);
void ipc_grant_note_unmap(struct task *t, uint64_t base, uint64_t len);

void ipc_task_after_fork(struct task *child, struct task *parent);
void ipc_task_after_thread_clone(struct task *child, struct task *parent);
void ipc_task_before_exec(struct task *t);
void ipc_task_exit(struct task *t);
