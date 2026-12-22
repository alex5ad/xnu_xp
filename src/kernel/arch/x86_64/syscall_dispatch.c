#include <kernel/syscall.h>
#include <kernel/heap.h>
#include <kernel/proc.h>
#include <kernel/signal.h>
#include <kernel/vmm.h>
#include <kernel/serial.h>
#include <kernel/elf.h>
#include <kernel/initramfs.h>
#include <kernel/spinlock.h>
#include "../arch/x86_64/cpu.h"

extern void *memset(void *dst, int c, size_t n);
extern volatile uint64_t g_timer_ticks;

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

#define IA32_FS_BASE 0xC0000100u

#define USER_MMAP_BASE 0x0000700000000000ULL
#define MAX_BRK_GROWTH (4ULL * 1024 * 1024)
#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#define MAX_FUTEX_WAITERS 64

static uint64_t next_mmap_va = USER_MMAP_BASE;
static uint64_t random_state = 0x123456789ABCDEFULL;

static inline void wrmsr(uint32_t msr, uint64_t v) {
    uint32_t lo = (uint32_t)v, hi = (uint32_t)(v >> 32);
    __asm__ volatile("wrmsr" :: "a"(lo), "d"(hi), "c"(msr));
}

static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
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

static uint64_t sys_write(struct task *t, struct user_context *f) {
    if (f->rdi != 1 && f->rdi != 2) return (uint64_t)-EBADF;
    uint64_t len = f->rdx;
    if (!len) return 0;
    if (len > 1024 * 1024) return (uint64_t)-EINVAL;
    if (!vmm_user_range_valid(t->cr3, f->rsi, len, 0)) return (uint64_t)-EFAULT;

    char buf[256];
    uint64_t off = 0;
    while (off < len) {
        uint64_t chunk = len - off;
        if (chunk > sizeof(buf)) chunk = sizeof(buf);
        if (vmm_copy_from_user(task_pml4(t), f->rsi + off, buf, (size_t)chunk) != 0)
            return (uint64_t)-EFAULT;
        for (uint64_t i = 0; i < chunk; i++) serial_putc(buf[i]);
        off += chunk;
    }
    return len;
}

static uint64_t sys_read(struct user_context *f) {
    if (f->rdi != 0) return (uint64_t)-EBADF;
    return 0; /* no input devices in the M2 subset */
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
                        int prot, int flags) {
    if (!t->cr3 || !len) return (uint64_t)-EINVAL;
    if (prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) return (uint64_t)-EINVAL;
    if ((prot & PROT_WRITE) && (prot & PROT_EXEC)) return (uint64_t)-EPERM; /* W^X */
    len = align_up(len, PAGE_SIZE);
    if (!(flags & MAP_ANONYMOUS)) return (uint64_t)-ENOMEM;

    uint64_t base;
    if (flags & MAP_FIXED) {
        base = align_down(addr, PAGE_SIZE);
        if (base == 0 || base >= 0x0000800000000000ULL) return (uint64_t)-EINVAL;
    } else {
        base = align_up(addr ? addr : next_mmap_va, PAGE_SIZE);
        if (base < USER_MMAP_BASE) base = USER_MMAP_BASE;
        while (range_used(t, base, len)) base += PAGE_SIZE;
        if (base + len >= 0x0000800000000000ULL) return (uint64_t)-ENOMEM;
        next_mmap_va = base + len;
    }
    if (range_used(t, base, len)) return (uint64_t)-ENOMEM;

    uint64_t pte_flags = 0;
    if (prot & PROT_WRITE) pte_flags |= PTE_WRITE;
    if (prot & PROT_EXEC) pte_flags &= ~PTE_NX; /* executable: NX must be clear */
    else pte_flags |= PTE_NX;

    uint64_t *pml4 = task_pml4(t);
    for (uint64_t va = base; va < base + len; va += PAGE_SIZE)
        if (vmm_map_user_page(pml4, va, pte_flags) != 0) return (uint64_t)-ENOMEM;
    if (task_add_vma(t, base, len, (uint64_t)prot, VMA_ANON) != 0)
        return (uint64_t)-ENOMEM;
    serial_write("[mm] mmap "); serial_write_hex64(base);
    serial_write(" len="); serial_write_hex64(len); serial_write("\n");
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

    vmas_trim_range(t, addr, end);
    return 0;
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

    const uint8_t *image = NULL;
    size_t size = 0;
    if (!initramfs_lookup(path, &image, &size)) return (uint64_t)-ENOENT;

    uint64_t *new_pml4 = vmm_new_user_pml4();
    if (!new_pml4) return (uint64_t)-ENOMEM;
    struct elf_image img;
    if (elf_load_user_into(new_pml4, image, size, &img) != 0) {
        vmm_destroy_user_pml4(new_pml4);
        return (uint64_t)-EINVAL;
    }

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

    /* execve resets the user register state. */
    f->rax = 0;
    f->rbx = f->rdx = f->rsi = f->rdi = f->rbp = 0;
    f->r8 = f->r9 = f->r10 = f->r12 = f->r13 = f->r14 = f->r15 = 0;
    f->rip = img.entry;
    f->user_rsp = img.user_stack_top;
    f->rflags = 0x202;

    /* execve resets caught signal handlers to SIG_DFL; ignored ones stay. */
    for (int i = 1; i < 65; i++) {
        if (t->sig.action[i].handler != SIG_DFL &&
            t->sig.action[i].handler != SIG_IGN)
            t->sig.action[i].handler = SIG_DFL;
    }

    serial_write("[proc] execve "); serial_write(path);
    serial_write(" entry="); serial_write_hex64(img.entry); serial_write("\n");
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
    int op = (int)(f->rsi & 3);
    uint32_t expected = (uint32_t)f->rdx;
    if (!vmm_user_range_valid(t->cr3, addr, 4, 0)) return (uint64_t)-EFAULT;

    if (op == FUTEX_WAIT) {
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
        }
        spin_unlock_irqrestore(&futex_lock, flags);
        if (slot < 0) return (uint64_t)-EAGAIN;
        sched_block_current(0);
        futex_waiters[slot].used = 0;
        return 0;
    }
    if (op == FUTEX_WAKE) {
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

static uint64_t sys_uname(struct task *t, struct user_context *f) {
    if (!vmm_user_range_valid(t->cr3, f->rdi, 65 * 6, 1)) return (uint64_t)-EFAULT;
    char buf[65 * 6];
    char *fields[6];
    for (int i = 0; i < 6; i++) fields[i] = &buf[i * 65];
    fill_utsname(fields);
    vmm_copy_to_user(task_pml4(t), f->rdi, buf, sizeof(buf));
    return 0;
}

static uint64_t sys_writev(struct task *t, struct user_context *f) {
    if (f->rdi != 1 && f->rdi != 2) return (uint64_t)-EBADF;
    if (f->rsi > 16) return (uint64_t)-EINVAL;
    if (!vmm_user_range_valid(t->cr3, f->rdx, (size_t)f->rsi * 16, 0))
        return (uint64_t)-EFAULT;
    uint64_t total = 0;
    for (uint64_t i = 0; i < f->rsi; i++) {
        uint64_t vec[2];
        if (vmm_copy_from_user(task_pml4(t), f->rdx + i * 16, vec, 16) != 0)
            return (uint64_t)-EFAULT;
        uint64_t saved = f->rsi;
        f->rsi = vec[0]; f->rdx = vec[1];
        uint64_t n = sys_write(t, f);
        f->rsi = saved;
        if ((int64_t)n < 0) return n;
        total += n;
    }
    return total;
}

uint64_t syscall_dispatch(struct user_context *f) {
    struct task *t = sched_current();
    if (!t) return (uint64_t)-ENOSYS;

    switch (f->rax) {
    case SYS_write:
        return t->cr3 ? sys_write(t, f) : (uint64_t)-EBADF;
    case SYS_read:
        return sys_read(f);
    case SYS_writev:
        return t->cr3 ? sys_writev(t, f) : (uint64_t)-EBADF;
    case SYS_readv:
        return 0;
    case SYS_brk:
        return sys_brk(t, f);
    case SYS_mmap:
        return do_mmap(t, f->rdi, f->rsi, (int)f->rdx, (int)f->r10);
    case SYS_munmap:
        return sys_munmap(t, f->rdi, f->rsi);
    case SYS_mprotect:
        return sys_mprotect(t, f->rdi, f->rsi, f->rdx);
    case SYS_getpid:
    case SYS_gettid:
        return (uint64_t)t->id;
    case SYS_getuid:
    case SYS_getgid:
        return 0;
    case SYS_arch_prctl:
        if (f->rdi == ARCH_SET_FS) { wrmsr(IA32_FS_BASE, f->rsi); return 0; }
        if (f->rdi == ARCH_GET_FS) {
            uint64_t fs = rdmsr(IA32_FS_BASE);
            if (!vmm_user_range_valid(t->cr3, f->rsi, 8, 1)) return (uint64_t)-EFAULT;
            vmm_copy_to_user(task_pml4(t), f->rsi, &fs, 8);
            return 0;
        }
        return (uint64_t)-EINVAL;
    case SYS_clone:
        if (f->rdi & ~(0xFFULL | 17ULL)) return (uint64_t)-EINVAL;
        if ((f->rdi & 17ULL) != 17ULL && (f->rdi & 0xFFULL) != 17ULL)
            return (uint64_t)-EINVAL;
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
    case SYS_sched_yield:
        sched_yield();
        return 0;
    case SYS_set_tid_address:
        if (f->rdi && vmm_user_range_valid(t->cr3, f->rdi, 4, 1)) {
            uint32_t zero = 0;
            vmm_copy_to_user(task_pml4(t), f->rdi, &zero, sizeof(zero));
        }
        return (uint64_t)t->id;
    case SYS_set_robust_list:
        return 0;
    case SYS_exit:
    case SYS_exit_group:
        serial_write("[syscall] exit code=");
        serial_write_dec64(f->rdi & 0xFF);
        serial_write("\n");
        sched_exit_current_with_code((int)(f->rdi & 0xFF));
        return 0;
    case SYS_open:
    case SYS_openat:
        return (uint64_t)-ENOENT;
    case SYS_close:
    case SYS_fstat:
    case SYS_newfstatat:
    case SYS_lseek:
    case SYS_fcntl:
    case SYS_ioctl:
    case SYS_dup:
    case SYS_dup2:
        return (uint64_t)-EBADF;
    case SYS_access:
        return (uint64_t)-ENOENT;
    case SYS_getcwd:
        if (f->rsi && vmm_user_range_valid(t->cr3, f->rdi, f->rsi, 1)) {
            const char *root = "/";
            vmm_copy_to_user(task_pml4(t), f->rdi, root, 2);
            return 2;
        }
        return (uint64_t)-EFAULT;
    case SYS_getdents64:
        return 0;
    case SYS_pipe:
        return (uint64_t)-ENOSYS;
    case SYS_pread64:
    case SYS_pwrite64:
        return (uint64_t)-EBADF;
    case SYS_mkdir:
    case SYS_rmdir:
    case SYS_unlink:
    case SYS_rename:
    case SYS_readlink:
        return (uint64_t)-ENOENT;
    default:
        serial_write("[syscall] unknown nr=");
        serial_write_dec64(f->rax);
        serial_write("\n");
        return (uint64_t)-ENOSYS;
    }
}
