.intel_syntax noprefix
.section .text
.global write
.global exit
.global _exit
.global getpid
.global brk

# long write(int fd, const void *buf, size_t len)
write:
    mov rax, 1
    syscall
    ret

# void exit(int status)
exit:
_exit:
    mov rax, 60
    syscall
1:  hlt
    jmp 1b

# int getpid(void)
getpid:
    mov rax, 39
    syscall
    ret

# void *brk(void *addr)
brk:
    mov rax, 12
    syscall
    ret

.section .note.GNU-stack,"",@progbits
