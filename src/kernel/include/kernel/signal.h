#pragma once
#include <kernel/proc.h>

/* Minimal Linux-compatible signal frame for the implemented subset.
 * On entry to a handler, user RSP points at `restorer`; after `ret`, RSP
 * points at `uc`, which is what rt_sigreturn expects. */
struct signal_context {
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t rdi, rsi, rbp, rbx, rdx, rax, rcx;
    uint64_t rsp, rip, rflags;
    uint64_t sig;
    uint64_t mask;
};

struct signal_frame {
    uint64_t restorer;
    struct signal_context uc;
};

void signal_raise(struct task *t, int sig);
void signal_dispatch(struct user_context *f);
int signal_rt_sigreturn(struct user_context *f);
int signal_rt_sigaction(int sig, uint64_t act, uint64_t oldact, uint64_t sigsetsize);
int signal_rt_sigprocmask(int how, uint64_t set, uint64_t oldset, uint64_t sigsetsize);
