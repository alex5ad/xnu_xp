.intel_syntax noprefix
.section .text
.global syscall_entry
.global syscall_resume_user
.extern syscall_dispatch
.extern signal_dispatch

# Linux x86_64 syscall ABI:
#   rax=number, rdi,rsi,rdx,r10,r8,r9
#   rcx=user RIP, r11=user RFLAGS
#
# M2: syscall_kernel_rsp is the current task's kernel stack top. A forked
# child resumes at syscall_resume_user with a copied syscall frame and RAX=0.
syscall_entry:
    mov [rip + syscall_user_rsp], rsp
    mov rsp, [rip + syscall_kernel_rsp]

    push qword ptr [rip + syscall_user_rsp] # user_rsp
    push r11                                 # rflags
    push rcx                                 # rip
    push r15
    push r14
    push r13
    push r12
    push r10
    push r9
    push r8
    push rbp
    push rdi
    push rsi
    push rdx
    push rbx
    push rax                                 # syscall number / return slot

    mov rdi, rsp
    call syscall_dispatch
    mov [rsp], rax                           # return value replaces saved rax

    mov rdi, rsp
    call signal_dispatch                     # may rewrite the saved frame

syscall_resume_user:
    pop rax
    pop rbx
    pop rdx
    pop rsi
    pop rdi
    pop rbp
    pop r8
    pop r9
    pop r10
    pop r12
    pop r13
    pop r14
    pop r15
    pop rcx
    pop r11
    pop rsp                                  # restore user RSP
    sysretq

.section .bss
.align 8
.global syscall_user_rsp
syscall_user_rsp:
    .quad 0
.global syscall_kernel_rsp
syscall_kernel_rsp:
    .quad 0

.section .note.GNU-stack,"",@progbits
