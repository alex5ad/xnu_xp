.intel_syntax noprefix
.section .text
.global _start
.extern main
.extern exit

_start:
    xor rbp, rbp
    mov rdi, [rsp]        # argc
    lea rsi, [rsp + 8]    # argv
    call main
    mov rdi, rax
    call exit
1:  hlt
    jmp 1b

.section .note.GNU-stack,"",@progbits
