.intel_syntax noprefix
.section .text
.global jump_to_kernel

# void jump_to_kernel(uint64_t entry, struct bootinfo *bi)
# Called with the UEFI (Microsoft x64) ABI: RCX=entry, RDX=bi.
# The kernel uses the SysV ABI and expects RDI=bootinfo on entry.
jump_to_kernel:
    mov rdi, rdx
    jmp rcx
