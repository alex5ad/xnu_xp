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
.global open
.global close
.global read
.global lseek
.global fstat
.global access
.global pipe
.global sigrestorer

/* aarch64 Linux syscall ABI: x8=number, x0-x6=args, x0=result, SVC #0 */
write:
    mov x8, #64
    svc #0
    ret

exit:
_exit:
    mov x8, #93
    svc #0
1:  wfe
    b 1b

getpid:
    mov x8, #172
    svc #0
    ret

brk:
    mov x8, #224
    svc #0
    ret

execve:
    mov x8, #221
    svc #0
    ret

syscall0:
    mov x8, x0
    svc #0
    ret
syscall1:
    mov x8, x0
    mov x0, x1
    svc #0
    ret
syscall2:
    mov x8, x0
    mov x0, x1
    mov x1, x2
    svc #0
    ret
syscall3:
    mov x8, x0
    mov x0, x1
    mov x1, x2
    mov x2, x3
    svc #0
    ret
syscall4:
    mov x8, x0
    mov x0, x1
    mov x1, x2
    mov x2, x3
    mov x3, x4
    svc #0
    ret
syscall5:
    mov x8, x0
    mov x0, x1
    mov x1, x2
    mov x2, x3
    mov x3, x4
    mov x4, x5
    svc #0
    ret
syscall6:
    mov x8, x0
    mov x0, x1
    mov x1, x2
    mov x2, x3
    mov x3, x4
    mov x4, x5
    mov x5, x6
    svc #0
    ret

open:
    mov x8, #56
    svc #0
    ret

close:
    mov x8, #57
    svc #0
    ret

read:
    mov x8, #63
    svc #0
    ret

lseek:
    mov x8, #62
    svc #0
    ret

fstat:
    mov x8, #80
    svc #0
    ret

access:
    mov x8, #73
    svc #0
    ret

pipe:
    mov x8, #59
    svc #0
    ret

/* aarch64 rt_sigreturn restorer: handler returns here, x8=139, svc #0 */
sigrestorer:
    mov x8, #139
    svc #0
    ret

.section .note.GNU-stack,"",@progbits
