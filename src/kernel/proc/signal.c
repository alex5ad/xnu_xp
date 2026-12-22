#include <kernel/signal.h>
#include <kernel/vmm.h>
#include <kernel/serial.h>
#include "../arch/x86_64/cpu.h"

extern void *memset(void *dst, int c, size_t n);

#define SIG_BLOCK   0
#define SIG_UNBLOCK 1
#define SIG_SETMASK 2

static uint64_t *current_pml4(struct task *t) {
    return (uint64_t *)(HHDM_BASE + t->cr3);
}

static int default_is_fatal(int sig) {
    return sig == SIGKILL || sig == SIGSTOP || sig == SIGABRT ||
           sig == SIGFPE || sig == SIGILL || sig == SIGSEGV ||
           sig == SIGTERM || sig == SIGPIPE;
}

void signal_raise(struct task *t, int sig) {
    if (!t || sig <= 0 || sig > 64) return;
    t->sig.pending |= sigbit(sig);
    sched_wake_task(t);
}

static void terminate_current(int sig) {
    serial_write("[signal] terminate sig=");
    serial_write_dec64(sig);
    serial_write("\n");
    sched_exit_current_with_code(128 + sig);
}

static void deliver(struct task *t, struct user_context *f, int sig) {
    struct kernel_sigaction *act = &t->sig.action[sig];

    if (act->handler == SIG_IGN) return;
    if (act->handler == SIG_DFL) {
        if (default_is_fatal(sig)) terminate_current(sig);
        return; /* SIGCHLD, SIGCONT and other default-ignored signals */
    }
    if (!act->restorer) {
        serial_write("[signal] handler without restorer ignored sig=");
        serial_write_dec64(sig);
        serial_write("\n");
        return;
    }

    uint64_t frame_va = (f->user_rsp - sizeof(struct signal_frame)) & ~15ULL;
    uint64_t frame_size = sizeof(struct signal_frame);
    if (!vmm_user_range_valid(t->cr3, frame_va, frame_size, 1)) {
        terminate_current(SIGSEGV);
        return;
    }

    struct signal_frame sf;
    memset(&sf, 0, sizeof(sf));
    sf.restorer = act->restorer;
    sf.uc.r8 = f->r8;
    sf.uc.r9 = f->r9;
    sf.uc.r10 = f->r10;
    sf.uc.r12 = f->r12;
    sf.uc.r13 = f->r13;
    sf.uc.r14 = f->r14;
    sf.uc.r15 = f->r15;
    sf.uc.rdi = f->rdi;
    sf.uc.rsi = f->rsi;
    sf.uc.rbp = f->rbp;
    sf.uc.rbx = f->rbx;
    sf.uc.rdx = f->rdx;
    sf.uc.rax = f->rax;
    sf.uc.rcx = 0; /* syscall clobbers RCX */
    sf.uc.r11 = 0; /* syscall clobbers R11 */
    sf.uc.rsp = f->user_rsp;
    sf.uc.rip = f->rip;
    sf.uc.rflags = f->rflags;
    sf.uc.sig = (uint64_t)sig;
    sf.uc.mask = t->sig.blocked;

    if (vmm_copy_to_user(current_pml4(t), frame_va, &sf, frame_size) != 0) {
        terminate_current(SIGSEGV);
        return;
    }

    if (!(act->flags & SA_NODEFER)) t->sig.blocked |= sigbit(sig);
    t->sig.blocked |= act->mask;

    f->rdi = (uint64_t)sig;
    f->rsi = 0;
    f->rdx = 0;
    f->rax = 0;
    f->rip = act->handler;
    f->user_rsp = frame_va;
    f->rflags = (f->rflags & ~(1ULL << 8)) | 0x200;
    serial_write("[signal] deliver sig=");
    serial_write_dec64(sig);
    serial_write(" handler=");
    serial_write_hex64(act->handler);
    serial_write("\n");
}

void signal_dispatch(struct user_context *f) {
    struct task *t = sched_current();
    if (!t || !t->cr3 || !f) return;

    uint64_t pending = t->sig.pending & ~t->sig.blocked;
    if (!pending) return;

    int sig = 1;
    while (!(pending & 1ULL)) { pending >>= 1; sig++; }
    t->sig.pending &= ~sigbit(sig);
    deliver(t, f, sig);
}

int signal_rt_sigreturn(struct user_context *f) {
    struct task *t = sched_current();
    if (!t || !t->cr3 || !f) return -22;

    uint64_t uc_va = f->user_rsp;
    struct signal_context sc;
    if (!vmm_user_range_valid(t->cr3, uc_va, sizeof(sc), 0) ||
        vmm_copy_from_user(current_pml4(t), uc_va, &sc, sizeof(sc)) != 0)
        return -14;

    t->sig.blocked = sc.mask;
    f->r8 = sc.r8;
    f->r9 = sc.r9;
    f->r10 = sc.r10;
    f->r12 = sc.r12;
    f->r13 = sc.r13;
    f->r14 = sc.r14;
    f->r15 = sc.r15;
    f->rdi = sc.rdi;
    f->rsi = sc.rsi;
    f->rbp = sc.rbp;
    f->rbx = sc.rbx;
    f->rdx = sc.rdx;
    f->rax = sc.rax;
    f->rip = sc.rip;
    f->user_rsp = sc.rsp;
    f->rflags = sc.rflags;
    return (int)sc.rax;
}

int signal_rt_sigaction(int sig, uint64_t act, uint64_t oldact, uint64_t sigsetsize) {
    struct task *t = sched_current();
    if (!t || !t->cr3 || sig <= 0 || sig > 64 || sigsetsize != 8) return -22;
    if (sig == SIGKILL || sig == SIGSTOP) return -22;

    uint64_t *pml4 = current_pml4(t);
    struct kernel_sigaction old = t->sig.action[sig];
    if (oldact && vmm_copy_to_user(pml4, oldact, &old, sizeof(old)) != 0) return -14;
    if (!act) return 0;

    struct kernel_sigaction sa;
    if (!vmm_user_range_valid(t->cr3, act, sizeof(sa), 0) ||
        vmm_copy_from_user(pml4, act, &sa, sizeof(sa)) != 0)
        return -14;
    t->sig.action[sig] = sa;
    return 0;
}

int signal_rt_sigprocmask(int how, uint64_t set, uint64_t oldset, uint64_t sigsetsize) {
    struct task *t = sched_current();
    if (!t || !t->cr3 || sigsetsize != 8) return -22;
    uint64_t *pml4 = current_pml4(t);
    if (oldset && vmm_copy_to_user(pml4, oldset, &t->sig.blocked,
                                   sizeof(t->sig.blocked)) != 0) return -14;
    if (!set) return 0;
    uint64_t value;
    if (!vmm_user_range_valid(t->cr3, set, sizeof(value), 0) ||
        vmm_copy_from_user(pml4, set, &value, sizeof(value)) != 0)
        return -14;
    value &= ~(sigbit(SIGKILL) | sigbit(SIGSTOP));
    if (how == SIG_BLOCK) t->sig.blocked |= value;
    else if (how == SIG_UNBLOCK) t->sig.blocked &= ~value;
    else if (how == SIG_SETMASK) t->sig.blocked = value;
    else return -22;
    return 0;
}
