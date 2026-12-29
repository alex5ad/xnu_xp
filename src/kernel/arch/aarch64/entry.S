.section .text
.global _start
_start:
    /* set stack */
    ldr x0, =_stack_top
    mov sp, x0
    bl kmain
1:  wfe
    b 1b

.section .bss
.align 16
_stack:
    .space 0x4000
_stack_top:
