.intel_syntax noprefix
.section .text
.global _start
.extern main
.extern exit

_start:
    xor rbp, rbp
    mov rdi, [rsp]        # argc
    lea rsi, [rsp + 8]    # argv
    lea rdx, [rsi + rdi*8 + 8] # envp (after argv NULL terminator)
    push rdi
    push rsi
    push rdx
    call __libc_init
    pop rdx
    pop rsi
    pop rdi
    call main
    mov rdi, rax
    call exit
1:  hlt
    jmp 1b

.section .note.GNU-stack,"",@progbits
