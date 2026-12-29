.section .text
.global irq_init_vectors
.extern syscall_entry
.extern sched_on_timer_tick
irq_init_vectors:
    ldr x0, =vectors
    msr vbar_el1, x0
    isb
    ret

.balign 2048
vectors:
    /* 0x000 Current EL with SP0 - SVC from EL0 */
    .balign 128; b syscall_entry
    /* 0x080 Current EL with SP0 - IRQ */
    .balign 128; b irq_handler
    /* 0x100 Current EL with SP0 - FIQ */
    .balign 128; b hang
    /* 0x180 Current EL with SP0 - SError */
    .balign 128; b hang
    /* 0x200 Current EL with SPx */
    .balign 128; b hang
    /* 0x280 Current EL with SPx */
    .balign 128; b hang
    /* 0x300 Current EL with SPx */
    .balign 128; b hang
    /* 0x380 Current EL with SPx */
    .balign 128; b hang
    /* 0x400 Lower EL AArch64 */
    .balign 128; b hang
    /* 0x480 Lower EL AArch64 */
    .balign 128; b hang
    /* 0x500 Lower EL AArch64 */
    .balign 128; b hang
    /* 0x580 Lower EL AArch64 */
    .balign 128; b hang
    /* 0x600 Lower EL AArch32 */
    .balign 128; b hang
    /* 0x680 Lower EL AArch32 */
    .balign 128; b hang
    /* 0x700 Lower EL AArch32 */
    .balign 128; b hang
    /* 0x780 Lower EL AArch32 */
    .balign 128; b hang

hang:
    wfe
    b hang

.global timer_irq_handler
timer_irq_handler:
    stp x0, x1, [sp, #-16]!
    /* call scheduler tick handler */
    bl sched_on_timer_tick
    /* reload architected timer (one-shot) */
    movz x0, #0x9680
    movk x0, #0x98, lsl #16
    msr cntv_tval_el0, x0
    /* EOI + deactivate */
    mov x0, #0x08010000
    mov w1, #0
    str w1, [x0, #0x40]
    str w1, [x0, #0x30]
    ldp x0, x1, [sp], #16
    eret

irq_handler:
    b timer_irq_handler
