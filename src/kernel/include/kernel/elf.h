#pragma once
#include <kernel/types.h>

struct elf_image {
    uint64_t entry;
    uint64_t user_stack_top;
    uint64_t pml4_phys;
};

int elf_load_user(const void *image, size_t size, struct elf_image *out);
