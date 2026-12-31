#include <kernel/proc.h>
#include <kernel/heap.h>
#include <kernel/vmm.h>
#include <kernel/fs.h>
#include <kernel/serial.h>
#include "../arch/x86_64/cpu.h"

extern void syscall_resume_user(void);
extern void *memset(void *dst, int c, size_t n);

static void fork_child_stub(void *arg) { (void)arg; }

struct task *task_by_pid(int pid) {
    /* Task slots are private to sched.c; scan via the global current tree. */
    struct task *cur = sched_current();
    if (!cur) return NULL;
    if (cur->id == pid) return cur;

    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *child = cur->children[i];
        if (child && child->id == pid) return child;
    }
    return NULL;
}

int task_add_vma(struct task *t, vaddr_t base, uint64_t len, uint64_t flags,
                 enum vma_kind kind) {
    if (!t) return -1;
    struct user_vma *v = (struct user_vma *)kmalloc(sizeof(*v));
    if (!v) return -1;
    v->base = base;
    v->len = len;
    v->flags = flags;
    v->kind = kind;
    v->next = t->vmas;
    t->vmas = v;
    return 0;
}

void task_free_vmas(struct task *t) {
    if (!t) return;
    struct user_vma *v = t->vmas;
    while (v) {
        struct user_vma *next = v->next;
        kfree(v);
        v = next;
    }
    t->vmas = NULL;
}

int task_clone_user(struct user_context *f, struct task **child_out) {
    struct task *parent = sched_current();
    if (!parent || !parent->cr3 || !f) return -22; /* -EINVAL */

    uint64_t *parent_pml4 = (uint64_t *)(HHDM_BASE + parent->cr3);
    uint64_t *child_pml4 = vmm_clone_user_pml4(parent_pml4);
    if (!child_pml4) return -12; /* -ENOMEM */

    struct task *child = task_create_kernel("fork-child", fork_child_stub, NULL);
    if (!child) {
        vmm_destroy_user_pml4(child_pml4);
        return -11; /* -EAGAIN */
    }

    /* Reserve the parent's child slot first: later failure paths memset
     * the child slot, so no fd references may be taken before this. */
    int slot = -1;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (!parent->children[i]) { slot = i; break; }
    }
    if (slot < 0) {
        vmm_destroy_user_pml4(child_pml4);
        kfree(child->kernel_stack_base);
        memset(child, 0, sizeof(*child));
        child->state = TASK_UNUSED;
        return -11;
    }

    child->parent = parent;
    fdtab_copy(child, parent); /* M3: shared open files + cwd */
    child->cr3 = vmm_virt_to_phys(child_pml4);
    child->user_rip = f->rip;
    child->user_rsp = f->user_rsp;
    child->user_rax = 0;
    child->user_stack_top = parent->user_stack_top;
    child->brk_start = parent->brk_start;
    child->brk = parent->brk;
    child->brk_limit = parent->brk_limit;
    /* Fork inherits the parent's TLS (musl accesses errno/thread state via
     * %fs).  The thread-clone path overrides this with CLONE_SETTLS. */
    child->fs_base = parent->fs_base;
    child->sig = parent->sig;
    child->sig.pending = 0;

    for (struct user_vma *v = parent->vmas; v; v = v->next) {
        if (task_add_vma(child, v->base, v->len, v->flags, v->kind) != 0) {
            fdtab_close_all(child);
            vmm_destroy_user_pml4(child_pml4);
            kfree(child->kernel_stack_base);
            memset(child, 0, sizeof(*child));
            child->state = TASK_UNUSED;
            return -12;
        }
    }

    /* Inherit IPC capability handles and take counted leases on the
     * parent's page-grant mappings (the cloned mm shares external frames). */
    ipc_task_after_fork(child, parent);

    /* The child resumes in the syscall epilogue with the parent's full user
     * register state, except RAX=0 as Linux fork() requires. */
    struct user_context cf = *f;
    cf.rax = 0;
    uint64_t *sp = (uint64_t *)child->kernel_stack_top;

    /* context_switch pops six callee-saved registers before `ret`, so place
     * six dummies below the return address; after `ret`, RSP must land on the
     * copied syscall frame for syscall_resume_user's pop sequence. */
    for (int i = 15; i >= 0; i--) *(--sp) = ((uint64_t *)&cf)[i];
    *(--sp) = (uint64_t)syscall_resume_user;
    for (int i = 0; i < 6; i++) *(--sp) = 0;
    child->rsp = (uint64_t)sp;
    child->state = TASK_RUNNABLE;

    parent->children[slot] = child;

    serial_write("[proc] fork child pid=");
    serial_write_dec64(child->id);
    serial_write("\n");

    if (child_out) *child_out = child;
    return child->id;
}

#define CLONE_VM             0x00000100ULL
#define CLONE_THREAD         0x00010000ULL
#define CLONE_SETTLS         0x00080000ULL
#define CLONE_PARENT_SETTID  0x00100000ULL
#define CLONE_CHILD_CLEARTID 0x00200000ULL
#define CLONE_CHILD_SETTID   0x01000000ULL

int task_clone_thread(struct user_context *f, uint64_t flags, uint64_t child_stack,
                      uint64_t ptid, uint64_t ctid, uint64_t tls) {
    struct task *parent = sched_current();
    if (!parent || !parent->cr3 || !f) return -22;

    /* Only used for thread-like clones; fork path stays in task_clone_user. */
    struct task *child = task_create_kernel("thread", fork_child_stub, NULL);
    if (!child) return -11;

    int slot = -1;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (!parent->children[i]) { slot = i; break; }
    }
    if (slot < 0) {
        kfree(child->kernel_stack_base);
        memset(child, 0, sizeof(*child));
        child->state = TASK_UNUSED;
        return -11;
    }

    /* Shared mm */
    if (parent->mm_refs) {
        __atomic_add_fetch(parent->mm_refs, 1, __ATOMIC_SEQ_CST);
        child->mm_refs = parent->mm_refs;
    } else {
        uint32_t *refs = (uint32_t *)kmalloc(sizeof(uint32_t));
        if (!refs) {
            kfree(child->kernel_stack_base);
            memset(child, 0, sizeof(*child));
            child->state = TASK_UNUSED;
            return -12;
        }
        *refs = 2;
        parent->mm_refs = refs;
        child->mm_refs = refs;
    }

    child->parent = parent;
    /* Thread clones share the fd table (CLONE_FILES): fds opened by the
     * parent after this clone must be visible to the child. */
    if (fdtab_share(child, parent) != 0) {
        /* roll back the mm ref taken above */
        if (child->mm_refs) {
            uint32_t prev = __atomic_sub_fetch(child->mm_refs, 1, __ATOMIC_SEQ_CST);
            if (prev == 0) { kfree(child->mm_refs); parent->mm_refs = NULL; }
            child->mm_refs = NULL;
        }
        kfree(child->kernel_stack_base);
        memset(child, 0, sizeof(*child));
        child->state = TASK_UNUSED;
        return -12;
    }
    child->cr3 = parent->cr3; /* shared address space */
    child->user_rip = f->rip;
    child->user_rsp = child_stack ? child_stack : f->user_rsp;
    child->user_rax = 0;
    child->user_stack_top = parent->user_stack_top;
    child->brk_start = parent->brk_start;
    child->brk = parent->brk;
    child->brk_limit = parent->brk_limit;
    child->sig = parent->sig;
    child->sig.pending = 0;
    child->fs_base = (flags & CLONE_SETTLS) ? tls : parent->fs_base;
    child->clear_child_tid = (flags & CLONE_CHILD_CLEARTID) ? ctid : 0;
    child->vmas = NULL; /* shared mm owner tracks vmas */
    {
        size_t n=0; const char *p=parent->exe_path;
        while(p[n] && n+1<sizeof(child->exe_path)){child->exe_path[n]=p[n]; n++;}
        child->exe_path[n]=0;
    }

    /* Inherit IPC handles; page-grant mappings become shared-mm aliases
     * of the parent's records (no new grant lease). */
    ipc_task_after_thread_clone(child, parent);

    if ((flags & CLONE_PARENT_SETTID) && ptid) {
        int tid = child->id;
        vmm_copy_to_user((uint64_t *)(HHDM_BASE + parent->cr3), ptid, &tid, sizeof(tid));
    }
    if ((flags & CLONE_CHILD_SETTID) && ctid) {
        int tid = child->id;
        vmm_copy_to_user((uint64_t *)(HHDM_BASE + child->cr3), ctid, &tid, sizeof(tid));
    }

    struct user_context cf = *f;
    cf.rax = 0;
    if (child_stack) cf.user_rsp = child_stack;
    uint64_t *sp = (uint64_t *)child->kernel_stack_top;
    for (int i = 15; i >= 0; i--) *(--sp) = ((uint64_t *)&cf)[i];
    *(--sp) = (uint64_t)syscall_resume_user;
    for (int i = 0; i < 6; i++) *(--sp) = 0;
    child->rsp = (uint64_t)sp;
    child->state = TASK_RUNNABLE;

    parent->children[slot] = child;
    serial_write("[proc] thread child pid=");
    serial_write_dec64(child->id);
    serial_write("\n");
    return child->id;
}

void task_reap(struct task *t) {
    if (!t) return;
    struct task *parent = t->parent;
    if (parent) {
        for (int i = 0; i < MAX_TASKS; i++) {
            if (parent->children[i] == t) { parent->children[i] = NULL; break; }
        }
    }

    task_free_vmas(t);
    uint64_t pml4_phys = t->cr3;
    uint32_t *mm_refs = t->mm_refs;
    uint32_t *fdtab_refs = t->fdtab_refs;
    void *stack = t->kernel_stack_base;
    uint64_t id = t->id;
    memset(t, 0, sizeof(*t));
    t->state = TASK_UNUSED;
    t->id = 0;

    if (fdtab_refs) {
        uint32_t prev = __atomic_sub_fetch(fdtab_refs, 1, __ATOMIC_SEQ_CST);
        if (prev == 0) kfree(fdtab_refs);
    }
    int destroy_mm = 1;
    if (mm_refs) {
        uint32_t prev = __atomic_sub_fetch(mm_refs, 1, __ATOMIC_SEQ_CST);
        if (prev > 0) destroy_mm = 0;
        else kfree(mm_refs);
    }
    if (destroy_mm && pml4_phys) vmm_destroy_user_pml4((uint64_t *)(HHDM_BASE + pml4_phys));
    if (stack) kfree(stack);

    serial_write("[proc] reaped pid=");
    serial_write_dec64(id);
    serial_write("\n");
}
