#pragma once
#include <kernel/types.h>

/* Mach-O 64 image info (clean-room subset: static x86_64 executables). */
struct file;

struct macho_image {
    uint64_t entry;            /* entry point (LC_MAIN.entryoff + __TEXT vmaddr) */
    uint64_t user_stack_top;  /* initial user RSP with argc/argv/envp/auxv */
    uint64_t brk_start;       /* first page after the image */
    uint64_t phdr_vaddr;      /* 0 for Mach-O */
    uint64_t phnum;
    char interp[128];         /* empty for Mach-O */
};

int macho_load_user(const void *image, size_t size, struct macho_image *out);
int macho_load_user_into(uint64_t *pml4, const void *image, size_t size,
                         struct macho_image *out);
int macho_load_user_from_image(uint64_t *pml4, const void *image, size_t size,
                               struct macho_image *out);
int macho_load_user_from_vfs(uint64_t *pml4, struct file *file, size_t size,
                             struct macho_image *out);
