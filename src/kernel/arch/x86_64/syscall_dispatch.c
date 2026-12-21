#include <kernel/syscall.h>
#include <kernel/serial.h>
#include <kernel/proc.h>
#include <kernel/vmm.h>
#include "../arch/x86_64/cpu.h"

#define IA32_FS_BASE 0xC0000100u

#define EFAULT 14
#define EINVAL 22
#define EBADF  9
#define ENOSYS 38

/* Must match the push order in syscall_entry.S. */
struct syscall_frame {
    uint64_t rax;      /* syscall number */
    uint64_t rbx;
    uint64_t rdx;
    uint64_t rsi;
    uint64_t rdi;
    uint64_t rbp;
    uint64_t r8;
    uint64_t r9;
    uint64_t r10;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;
    uint64_t rip;
    uint64_t rflags;
    uint64_t user_rsp;
};

static inline void wrmsr(uint32_t msr, uint64_t v) {
    uint32_t lo = (uint32_t)v, hi = (uint32_t)(v >> 32);
    __asm__ volatile("wrmsr" :: "a"(lo), "d"(hi), "c"(msr));
}

static uint64_t sys_write(struct syscall_frame *f) {
    if (f->rdi != 1 && f->rdi != 2) return (uint64_t)-EBADF;

    uint64_t len = f->rdx;
    if (len == 0) return 0;
    if (len > 65536) return (uint64_t)-EINVAL;

    uint64_t cr3 = rdcr3() & 0x000FFFFFFFFFF000ULL;
    if (!vmm_user_range_valid(cr3, f->rsi, len, 0)) return (uint64_t)-EFAULT;

    const char *buf = (const char *)(uintptr_t)f->rsi;
    for (uint64_t i = 0; i < len; i++) serial_putc(buf[i]);
    return len;
}

static uint64_t sys_brk(struct syscall_frame *f) {
    static uint64_t brk = 0x0000000000600000ULL;
    uint64_t req = f->rdi;
    if (req == 0) return brk;
    if (req > brk && req < brk + 0x100000) brk = req;
    return brk;
}

uint64_t syscall_dispatch(struct syscall_frame *f) {
    switch (f->rax) {
    case SYS_write:
        return sys_write(f);
    case SYS_read:
        return 0;
    case SYS_brk:
        return sys_brk(f);
    case SYS_getpid:
    case SYS_gettid: {
        struct task *t = sched_current();
        return t ? (uint64_t)t->id : 1;
    }
    case SYS_arch_prctl:
        if (f->rdi == ARCH_SET_FS) {
            wrmsr(IA32_FS_BASE, f->rsi);
            return 0;
        }
        return (uint64_t)-EINVAL;
    case SYS_exit:
    case SYS_exit_group:
        serial_write("[syscall] exit code=");
        serial_write_dec64(f->rdi);
        serial_write("\n");
        sched_exit_current();
        for (;;) hlt();
        return 0;
    default:
        serial_write("[syscall] unknown nr=");
        serial_write_dec64(f->rax);
        serial_write("\n");
        return (uint64_t)-ENOSYS;
    }
}
