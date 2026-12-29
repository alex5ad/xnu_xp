.section .text
.global syscall_entry
.global syscall_resume_user
.extern syscall_dispatch
.extern signal_dispatch

/* Linux aarch64 syscall ABI:
   x8 = syscall number
   x0-x6 = arguments
   x0 = return value
   ELR_EL1 = user PC, SPSR_EL1 = user state
   SP_EL0 = user stack pointer */
syscall_entry:
    mrs x9, sp_el0               /* x9 = user sp */
    adr x10, kstack_ptr_lit      /* x10 = &syscall_kernel_rsp */
    ldr x10, [x10]               /* x10 = kernel stack top */
    mov sp, x10                  /* sp = kernel stack top */
    str x9, [sp, #-8]!           /* stash user sp, pre-decrement */
    add sp, sp, #-8              /* room for alignment */

    stp x29, x30, [sp, #-16]!    /* save fp/lr */
    mrs x29, spsr_el1
    mrs x30, elr_el1
    stp x29, x30, [sp, #-16]!    /* spsr, elr */
    adr x29, usp_ptr_lit
    str x9, [x29]                /* syscall_user_rsp = user sp */
    stp x0, x1, [sp, #-16]!
    stp x2, x3, [sp, #-16]!
    stp x4, x5, [sp, #-16]!
    stp x6, x7, [sp, #-16]!
    stp x8, x9, [sp, #-16]!      /* x8=sysnum */
    stp x10, x11, [sp, #-16]!
    stp x12, x13, [sp, #-16]!
    stp x14, x15, [sp, #-16]!
    stp x16, x17, [sp, #-16]!
    stp x18, x19, [sp, #-16]!
    stp x20, x21, [sp, #-16]!
    stp x22, x23, [sp, #-16]!
    stp x24, x25, [sp, #-16]!
    stp x26, x27, [sp, #-16]!
    str x28, [sp, #-8]!

    mov x0, sp                   /* pointer to register frame */
    bl syscall_dispatch

    ldr x29, [sp]                /* saved x0 slot */
    str x0, [x29]                /* return value into saved x0 */

    bl signal_dispatch

syscall_resume_user:
    ldr x28, [sp], #8
    ldp x26, x27, [sp], #16
    ldp x24, x25, [sp], #16
    ldp x22, x23, [sp], #16
    ldp x20, x21, [sp], #16
    ldp x18, x19, [sp], #16
    ldp x16, x17, [sp], #16
    ldp x14, x15, [sp], #16
    ldp x12, x13, [sp], #16
    ldp x10, x11, [sp], #16
    ldp x8, x9, [sp], #16
    ldp x6, x7, [sp], #16
    ldp x4, x5, [sp], #16
    ldp x2, x3, [sp], #16
    ldp x0, x1, [sp], #16
    ldp x29, x30, [sp], #16      /* spsr, elr */
    msr spsr_el1, x29
    msr elr_el1, x30
    ldp x29, x30, [sp], #16      /* restore fp/lr */
    adr x29, usp_ptr_lit
    ldr x9, [x29]                /* user sp */
    msr sp_el0, x9
    add sp, sp, #8               /* undo alignment */
    ldr x9, [sp], #8             /* discard stashed user sp slot */
    eret

kstack_ptr_lit:
    .quad syscall_kernel_rsp
usp_ptr_lit:
    .quad syscall_user_rsp

.section .data
.align 8
syscall_user_rsp:
    .zero 8
syscall_kernel_rsp:
    .zero 8

.section .note.GNU-stack,"",@progbits
