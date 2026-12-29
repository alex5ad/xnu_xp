.section .text
.global arch_switch_to
.global arch_task_entry

/* void arch_switch_to(uint64_t *old_sp_storage, uint64_t new_sp, uint64_t arg);
   Saves current sp to *old_sp_storage, switches to new_sp, restores the new
   task's x29/x30, sets x0=arg, and returns to x30 (lr).
   
   Fresh task stack layout (at new_sp):
     [new_sp+0]  = x29 = 0
     [new_sp+8]  = x30 = arch_task_entry
     [new_sp+16] = entry function pointer
   After ldp, sp = new_sp+16, and [sp] = entry function. */
arch_switch_to:
    stp x29, x30, [sp, #-16]!    /* save caller's x29/x30 */
    mov x9, sp                   /* x9 = current sp */
    str x9, [x0]                 /* *old_sp_storage = current sp */
    mov sp, x1                   /* sp = new_sp */
    ldp x29, x30, [sp], #16      /* restore new task's x29, x30(lr); sp += 16 */
    mov x0, x2                   /* x0 = argument for new task */
    ret                          /* jump to x30 (arch_task_entry for fresh, sched_yield return for resumed) */

/* void arch_task_entry(void);
   Entered by arch_switch_to for a brand-new task.
   x0 = task argument. [sp] = entry function pointer. */
arch_task_entry:
    ldr x1, [sp]                 /* load entry function */
    br x1                        /* jump to entry, x0 = argument */

.section .note.GNU-stack,"",@progbits
