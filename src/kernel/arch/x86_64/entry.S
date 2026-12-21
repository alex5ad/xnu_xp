.intel_syntax noprefix
.section .text
.global _start
.extern kmain

_start:
    cli
    lea rsp, [rip + boot_stack_top]
    xor rbp, rbp
    /* RDI = bootinfo pointer (from UEFI loader) */
    call kmain
.hang:
    cli
    hlt
    jmp .hang

.global gdt_flush
gdt_flush:
    lgdt [rdi]
    push 0x08
    lea rax, [rip + .reload_cs]
    push rax
    retfq
.reload_cs:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov ax, 0
    mov fs, ax
    mov gs, ax
    ret

.section .bss
.align 16
.global boot_stack_bottom
boot_stack_bottom:
    .skip 16384
.global boot_stack_top
boot_stack_top:

.section .note.GNU-stack,"",@progbits
