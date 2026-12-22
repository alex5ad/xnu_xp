#pragma once
#include <kernel/types.h>

struct elf_image {
    uint64_t entry;
    uint64_t user_stack_top;   /* initial user RSP with argc/argv/envp/auxv */
    uint64_t pml4_phys;
    uint64_t brk_start;        /* first page after the image */
};

int elf_load_user(const void *image, size_t size, struct elf_image *out);
int elf_load_user_into(uint64_t *pml4, const void *image, size_t size,
                       struct elf_image *out);
struct file;
int elf_load_user_from_vfs(uint64_t *pml4, struct file *file, size_t size,
                           struct elf_image *out);
