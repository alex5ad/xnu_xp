/*
 * AP bootstrap trampoline, copied to physical 0x8000 and entered via SIPI
 * vector 0x08. Patch slots live at fixed offsets so the 16-bit code can use
 * plain absolute addressing; smp.c patches them before sending SIPI.
 */

.intel_syntax noprefix
.section .ap_trampoline,"ax",@progbits
.balign 4096

.global __ap_trampoline_start
__ap_trampoline_start:
.code16
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7000

    mov dx, 0x3F8
    mov al, 'A'
    out dx, al

    lgdt [0x8100]                   /* patched GDTR at 0x8000+0x100 */
    mov al, 'G'
    out dx, al

    mov eax, cr4
    or  eax, 0x20                   /* CR4.PAE */
    mov cr4, eax
    mov al, '4'
    out dx, al

    mov ecx, 0xC0000080             /* IA32_EFER */
    rdmsr
    or  eax, 0x100                  /* EFER.LME */
    wrmsr
    mov dx, 0x3F8                   /* RDMSR clobbered EDX */
    mov al, 'E'
    out dx, al

    mov eax, [0x8110]               /* patched kernel PML4 physical */
    mov cr3, eax
    mov al, '3'
    out dx, al

    mov eax, cr0
    or  eax, 0x80000001             /* PG | PE */
    mov cr0, eax
    mov al, 'P'
    out dx, al

    /* Far jmp with 32-bit operand size: selector 0x08 (64-bit kernel code). */
    .byte 0x66, 0xEA
    .long 0x8000 + (__ap_long_mode - __ap_trampoline_start)
    .word 0x0008

.code64
.global __ap_long_mode
__ap_long_mode:
    mov dx, 0x3F8
    mov al, 'L'
    out dx, al
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor rbp, rbp
    mov rsp, [rip + __ap_stack_slot]
    mov rax, [rip + __ap_entry_slot]
    jmp rax

/* Fixed patch slots. Keep these offsets in sync with the literals above. */
.org 0x100
.global __ap_gdtp_slot
__ap_gdtp_slot:
    .word 0
    .quad 0

.org 0x110
.global __ap_cr3_slot
__ap_cr3_slot:
    .quad 0

.org 0x118
.global __ap_stack_slot
__ap_stack_slot:
    .quad 0

.org 0x120
.global __ap_entry_slot
__ap_entry_slot:
    .quad 0

.balign 4096
.global __ap_trampoline_end
__ap_trampoline_end:

.section .note.GNU-stack,"",@progbits
