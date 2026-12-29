.section .text
.global _start
.extern main
.extern exit

/* aarch64 entry: x0=argc, x1=argv, x2=envp */
_start:
    mov x29, #0                 /* fp = 0 */
    mov x30, #0                 /* lr = 0 */
    mov x0, x0                  /* argc */
    mov x1, x1                  /* argv */
    mov x2, x2                  /* envp */
    bl __libc_init
    mov x0, x0                  /* argc in x0 */
    mov x1, x1                  /* argv in x1 */
    bl main
    mov x0, x0                  /* return code */
    bl exit
1:  wfe
    b 1b

.section .note.GNU-stack,"",@progbits
