.intel_syntax noprefix
.section .text
.global write
.global exit
.global _exit
.global getpid
.global brk
.global execve
.global syscall0
.global syscall1
.global syscall2
.global syscall3
.global syscall4
.global syscall5
.global syscall6
.global sigrestorer
.global open
.global close
.global read
.global lseek
.global fstat
.global access
.global pipe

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

# long execve(const char *path, char *const argv[], char *const envp[])
execve:
    mov rax, 59
    syscall
    ret

syscall0:
    mov rax, rdi
    syscall
    ret
syscall1:
    mov rax, rdi
    mov rdi, rsi
    syscall
    ret
syscall2:
    mov rax, rdi
    mov rdi, rsi
    mov rsi, rdx
    syscall
    ret
syscall3:
    mov rax, rdi
    mov rdi, rsi
    mov rsi, rdx
    mov rdx, rcx
    syscall
    ret
syscall4:
    mov rax, rdi
    mov rdi, rsi
    mov rsi, rdx
    mov rdx, rcx
    mov r10, r8
    syscall
    ret
syscall5:
    mov rax, rdi
    mov rdi, rsi
    mov rsi, rdx
    mov rdx, rcx
    mov r10, r8
    mov r8, r9
    syscall
    ret
syscall6:
    mov rax, rdi
    mov rdi, rsi
    mov rsi, rdx
    mov rdx, rcx
    mov r10, r8
    mov r8, r9
    mov r9, qword ptr [rsp + 8]
    syscall
    ret

# long open(const char *path, int flags, int mode)
open:
    mov rax, 2
    syscall
    ret

# int close(int fd)
close:
    mov rax, 3
    syscall
    ret

# long read(int fd, void *buf, size_t len)
read:
    mov rax, 0
    syscall
    ret

# long lseek(int fd, long off, int whence)
lseek:
    mov rax, 8
    syscall
    ret

# long fstat(int fd, void *buf)
fstat:
    mov rax, 5
    syscall
    ret

# long access(const char *path, int mode)
access:
    mov rax, 21
    syscall
    ret

# long pipe(int fds[2])
pipe:
    mov rax, 22
    syscall
    ret

# Linux x86_64 SA_RESTORER trampoline: handler `ret` lands here with RSP
# pointing at the signal context; rt_sigreturn restores the interrupted frame.
sigrestorer:
    mov eax, 15
    syscall

.section .note.GNU-stack,"",@progbits
