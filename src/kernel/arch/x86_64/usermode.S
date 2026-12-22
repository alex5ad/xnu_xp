.intel_syntax noprefix
.section .text
.global enter_usermode
.global user_task_trampoline

# void enter_usermode(uint64_t entry_rip, uint64_t user_rsp,
#                     uint64_t user_rax) __attribute__((noreturn))
# rdi = user RIP, rsi = user RSP, rdx = user RAX
enter_usermode:
    cli
    mov ax, 0x1B          # user data selector (GDT index 3, RPL3)
    mov ds, ax
    mov es, ax
    mov fs, ax
    # GS remains kernel-owned; syscall path does not use swapgs in M2.
    mov rax, rdx          # segment loads clobber AX; restore user RAX last
    push 0x1B             # SS
    push rsi              # user RSP
    push 0x202            # RFLAGS (IF=1)
    push 0x23             # CS (GDT index 4, RPL3)
    push rdi              # RIP
    iretq

# First entry for a kernel-created user task.
# r12 = user RIP, r13 = user RSP, r14 = user CR3 (physical), rbx = user RAX
user_task_trampoline:
    mov rdi, r14
    mov cr3, rdi
    mov rdi, r12
    mov rsi, r13
    mov rdx, rbx
    jmp enter_usermode

.section .note.GNU-stack,"",@progbits
