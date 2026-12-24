#pragma once
#include <kernel/types.h>

/* Load bias for the PT_INTERP dynamic loader image. Kept clear of the
 * main image (0x400000), the user stack (0x7FFFFF...) and the mmap pool
 * (0x7000...). */
#define ELF_INTERP_BIAS 0x0000600000000000ULL

struct elf_image {
    uint64_t entry;
    uint64_t user_stack_top;   /* initial user RSP with argc/argv/envp/auxv */
    uint64_t pml4_phys;
    uint64_t brk_start;        /* first page after the image */
    char interp[128];          /* PT_INTERP path (empty if none) */
    uint64_t phdr_vaddr;       /* program header table vaddr in user space */
    uint64_t phent;
    uint64_t phnum;
    uint64_t load_bias;        /* relocation bias applied to this image */
};

int elf_load_user(const void *image, size_t size, struct elf_image *out);
int elf_load_user_into(uint64_t *pml4, const void *image, size_t size,
                       struct elf_image *out);
struct file;
int elf_load_user_from_vfs(uint64_t *pml4, struct file *file, size_t size,
                           struct elf_image *out);
/* Load a PT_INTERP loader image at ELF_INTERP_BIAS (no stack setup). */
int elf_load_interp_into(uint64_t *pml4, struct file *file, size_t size,
                         struct elf_image *out);
