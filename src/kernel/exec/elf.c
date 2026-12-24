#include <kernel/elf.h>
#include <kernel/pmm.h>
#include <kernel/vmm.h>
#include <kernel/serial.h>
#include <kernel/fs.h>

#define ET_EXEC 2
#define ET_DYN  3
#define EM_X86_64 62
#define PT_LOAD 1
#define PT_INTERP 3
#define PT_PHDR 6

#define PF_X 1u
#define PF_W 2u
#define PF_R 4u

/* Linux x86_64 auxv tags used by static ELF startup. */
#define AT_NULL 0
#define AT_PAGESZ 6

typedef struct __attribute__((packed)) {
    unsigned char e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} Elf64_Ehdr;

typedef struct __attribute__((packed)) {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} Elf64_Phdr;

extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memset(void *dst, int c, size_t n);
extern size_t strlen(const char *s);

static uint64_t flags_for(uint32_t pf) {
    uint64_t f = PTE_USER;
    if (pf & PF_W) f |= PTE_WRITE;
    if (!(pf & PF_X)) f |= PTE_NX;
    if ((pf & PF_W) && (pf & PF_X)) f |= PTE_NX; /* W^X */
    return f;
}

/* Linux puts argc, argv[], envp[] and auxv at the top of the user stack. */
static uint64_t setup_initial_stack(uint64_t *pml4, uint64_t stack_top,
                                    const char *program_name) {
    size_t name_len = strlen(program_name) + 1;
    uint64_t name_va = stack_top - 128;
    if (vmm_copy_to_user(pml4, name_va, program_name, name_len) != 0) return 0;

    uint64_t words[] = {
        1,                 /* argc */
        name_va,           /* argv[0] */
        0,                 /* argv terminator */
        0,                 /* envp terminator */
        AT_PAGESZ, PAGE_SIZE,
        AT_NULL, 0
    };
    uint64_t rsp = stack_top - sizeof(words);
    if (vmm_copy_to_user(pml4, rsp, words, sizeof(words)) != 0) return 0;
    return rsp;
}

int elf_load_user_into(uint64_t *pml4, const void *image, size_t size,
                       struct elf_image *out) {
    if (!pml4 || !image || !out || size < sizeof(Elf64_Ehdr)) return -1;
    memset(out, 0, sizeof(*out));

    const uint8_t *bytes = (const uint8_t *)image;
    const Elf64_Ehdr *eh = (const Elf64_Ehdr *)bytes;
    if (eh->e_ident[0] != 0x7f || eh->e_ident[1] != 'E' ||
        eh->e_ident[2] != 'L' || eh->e_ident[3] != 'F') return -1;
    if (eh->e_ident[4] != 2 || eh->e_ident[5] != 1) return -1; /* ELF64 LE */
    if (eh->e_machine != EM_X86_64) return -1;
    if (eh->e_type != ET_EXEC && eh->e_type != ET_DYN) return -1;
    if (eh->e_phentsize < sizeof(Elf64_Phdr)) return -1;

    uint64_t ph_end = eh->e_phoff + (uint64_t)eh->e_phnum * eh->e_phentsize;
    if (ph_end < eh->e_phoff || ph_end > size) return -1;

    uint64_t bias = (eh->e_type == ET_DYN) ? 0x0000000000400000ULL : 0;
    uint64_t image_end = 0;
    out->phent = eh->e_phentsize;
    out->phnum = eh->e_phnum;
    out->load_bias = bias;
    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        const Elf64_Phdr *ph = (const Elf64_Phdr *)(bytes + eh->e_phoff +
                                                   (size_t)i * eh->e_phentsize);
        if (ph->p_type == PT_PHDR) out->phdr_vaddr = ph->p_vaddr + bias;
        if (ph->p_type == PT_INTERP && ph->p_filesz > 0 &&
            ph->p_filesz < sizeof(out->interp) &&
            ph->p_offset + ph->p_filesz <= size) {
            const char *ip = (const char *)bytes + ph->p_offset;
            size_t k = 0;
            while (k < sizeof(out->interp) - 1 && ip[k]) { out->interp[k] = ip[k]; k++; }
            out->interp[k] = 0;
        }
    }
    if (!out->phdr_vaddr) {
        for (uint16_t i = 0; i < eh->e_phnum; i++) {
            const Elf64_Phdr *ph = (const Elf64_Phdr *)(bytes + eh->e_phoff +
                                                       (size_t)i * eh->e_phentsize);
            if (ph->p_type != PT_LOAD) continue;
            if (eh->e_phoff >= ph->p_offset &&
                eh->e_phoff < ph->p_offset + ph->p_filesz) {
                out->phdr_vaddr = ph->p_vaddr + bias + (eh->e_phoff - ph->p_offset);
                break;
            }
        }
    }

    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        const Elf64_Phdr *ph = (const Elf64_Phdr *)(bytes + eh->e_phoff +
                                                   (size_t)i * eh->e_phentsize);
        if (ph->p_type != PT_LOAD) continue;
        if (ph->p_memsz < ph->p_filesz) return -1;
        if (ph->p_filesz && ph->p_offset > size) return -1;
        if (ph->p_filesz > size - ph->p_offset) return -1;

        uint64_t seg_va = ph->p_vaddr + bias;
        uint64_t file_end = seg_va + ph->p_filesz;
        uint64_t mem_end = seg_va + ph->p_memsz;
        if (mem_end >= 0x0000800000000000ULL) return -1;
        if (mem_end > image_end) image_end = mem_end;

        uint64_t va_start = align_down(seg_va, PAGE_SIZE);
        uint64_t va_end = align_up(mem_end, PAGE_SIZE);
        uint64_t flags = flags_for(ph->p_flags);

        for (uint64_t va = va_start; va < va_end; va += PAGE_SIZE) {
            paddr_t pa = vmm_user_va_to_phys(pml4, va);
            int reused = (pa != 0);
            if (!reused) {
                pa = pmm_alloc_page();
                if (!pa) return -1;
            }
            pa &= PAGE_MASK;
            vmm_map_page_in(pml4, va, pa, flags);
            uint8_t *dst = (uint8_t *)(HHDM_BASE + pa);

            if (!reused) memset(dst, 0, PAGE_SIZE);

            uint64_t copy_start = seg_va > va ? seg_va : va;
            uint64_t copy_end = file_end < va + PAGE_SIZE ? file_end : va + PAGE_SIZE;
            if (copy_end > copy_start) {
                uint64_t off = ph->p_offset + (copy_start - seg_va);
                memcpy(dst + (copy_start - va), bytes + off,
                       (size_t)(copy_end - copy_start));
            }

            uint64_t zero_start = file_end > va ? file_end : va;
            uint64_t zero_end = mem_end < va + PAGE_SIZE ? mem_end : va + PAGE_SIZE;
            if (zero_end > zero_start) {
                memset(dst + (zero_start - va), 0, (size_t)(zero_end - zero_start));
            }
        }
    }

    uint64_t stack_top = 0x00007FFFFFF00000ULL;
    for (int i = 0; i < 2048; i++) { /* 8MB initial user stack */
        uint64_t va = stack_top - (uint64_t)(i + 1) * PAGE_SIZE;
        if (vmm_map_user_page(pml4, va, PTE_WRITE | PTE_NX) != 0) return -1;
    }

    uint64_t initial_rsp = setup_initial_stack(pml4, stack_top, "/init");
    if (!initial_rsp) return -1;

    out->entry = eh->e_entry + bias;
    out->user_stack_top = initial_rsp;
    out->brk_start = align_up(image_end, PAGE_SIZE);
    return 0;
}

static int vfs_read_exact(struct file *f, uint64_t off, void *buf, size_t len) {
    unsigned char *p = (unsigned char *)buf;
    while (len > 0) {
        f->pos = off;
        size_t got = 0;
        if (vfs_read(f, p, len, &got) != 0) return -1;
        if (!got) return -1;
        p += got; off += got; len -= got;
    }
    return 0;
}

static int elf_parse_vfs(struct file *file, size_t size, Elf64_Ehdr *eh,
                         Elf64_Phdr *phdrs) {
    if (vfs_read_exact(file, 0, eh, sizeof(*eh)) != 0) return -1;
    if (eh->e_ident[0] != 0x7f || eh->e_ident[1] != 'E' || eh->e_ident[2] != 'L' || eh->e_ident[3] != 'F') return -1;
    if (eh->e_ident[4] != 2 || eh->e_ident[5] != 1) return -1;
    if (eh->e_machine != EM_X86_64) return -1;
    if (eh->e_type != ET_EXEC && eh->e_type != ET_DYN) return -1;
    if (eh->e_phentsize < sizeof(Elf64_Phdr) || eh->e_phnum > 64) return -1;
    uint64_t ph_end = eh->e_phoff + (uint64_t)eh->e_phnum * eh->e_phentsize;
    if (ph_end < eh->e_phoff || ph_end > size) return -1;
    if (vfs_read_exact(file, eh->e_phoff, phdrs, (size_t)eh->e_phnum * sizeof(Elf64_Phdr)) != 0) return -1;
    return 0;
}

/* Fallback AT_PHDR: phdr table usually lives inside the first PT_LOAD. */
static uint64_t elf_phdr_fallback(const Elf64_Ehdr *eh, const Elf64_Phdr *phdrs,
                                  uint64_t bias) {
    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        const Elf64_Phdr *ph = &phdrs[i];
        if (ph->p_type == PT_PHDR) return ph->p_vaddr + bias;
    }
    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        const Elf64_Phdr *ph = &phdrs[i];
        if (ph->p_type != PT_LOAD) continue;
        if (eh->e_phoff >= ph->p_offset &&
            eh->e_phoff < ph->p_offset + ph->p_filesz)
            return ph->p_vaddr + bias + (eh->e_phoff - ph->p_offset);
    }
    return 0;
}

static int elf_load_segments_vfs(uint64_t *pml4, struct file *file, size_t size,
                                 const Elf64_Ehdr *eh, const Elf64_Phdr *phdrs,
                                 uint64_t bias, uint64_t *image_end_out) {
    uint64_t image_end = 0;
    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        const Elf64_Phdr *ph = &phdrs[i];
        if (ph->p_type != PT_LOAD) continue;
        if (ph->p_memsz < ph->p_filesz) return -1;
        if (ph->p_filesz > size - ph->p_offset) return -1;
        uint64_t seg_va = ph->p_vaddr + bias;
        uint64_t file_end = seg_va + ph->p_filesz;
        uint64_t mem_end = seg_va + ph->p_memsz;
        if (mem_end >= 0x0000800000000000ULL) return -1;
        if (mem_end > image_end) image_end = mem_end;
        uint64_t va_start = align_down(seg_va, PAGE_SIZE);
        uint64_t va_end = align_up(mem_end, PAGE_SIZE);
        uint64_t flags = flags_for(ph->p_flags);
        static uint8_t iobuf[65536];
        for (uint64_t va = va_start; va < va_end; ) {
            uint64_t chunk_va = va;
            uint64_t chunk_end = va + sizeof(iobuf);
            if (chunk_end > va_end) chunk_end = va_end;
            for (uint64_t mva = chunk_va; mva < chunk_end; mva += PAGE_SIZE) {
                paddr_t pa = vmm_user_va_to_phys(pml4, mva);
                int reused = (pa != 0);
                if (!reused) { pa = pmm_alloc_page(); if (!pa) return -1; }
                pa &= PAGE_MASK;
                vmm_map_page_in(pml4, mva, pa, flags);
                uint8_t *dst = (uint8_t *)(HHDM_BASE + pa);
                if (!reused) memset(dst, 0, PAGE_SIZE);
            }
            uint64_t copy_start = seg_va > chunk_va ? seg_va : chunk_va;
            uint64_t copy_end2 = file_end < chunk_end ? file_end : chunk_end;
            if (copy_end2 > copy_start) {
                uint64_t off = ph->p_offset + (copy_start - seg_va);
                size_t need = (size_t)(copy_end2 - copy_start);
                if (need > sizeof(iobuf)) need = sizeof(iobuf);
                if (vfs_read_exact(file, off, iobuf, need) != 0) return -1;
                size_t done = 0;
                while (done < need) {
                    uint64_t d_va = copy_start + done;
                    uint64_t page = d_va & ~0xFFFULL;
                    size_t page_off = (size_t)(d_va - page);
                    size_t can = PAGE_SIZE - page_off;
                    if (can > need - done) can = need - done;
                    paddr_t pa = vmm_user_va_to_phys(pml4, page);
                    uint8_t *dst = (uint8_t *)(HHDM_BASE + (pa & PAGE_MASK));
                    memcpy(dst + page_off, iobuf + done, can);
                    done += can;
                }
            }
            uint64_t zero_start = file_end > chunk_va ? file_end : chunk_va;
            uint64_t zero_end = mem_end < chunk_end ? mem_end : chunk_end;
            if (zero_end > zero_start) {
                uint64_t z = zero_start;
                while (z < zero_end) {
                    uint64_t page = z & ~0xFFFULL;
                    size_t page_off = (size_t)(z - page);
                    size_t can = PAGE_SIZE - page_off;
                    if (can > (size_t)(zero_end - z)) can = (size_t)(zero_end - z);
                    paddr_t pa = vmm_user_va_to_phys(pml4, page);
                    uint8_t *dst = (uint8_t *)(HHDM_BASE + (pa & PAGE_MASK));
                    memset(dst + page_off, 0, can);
                    z += can;
                }
            }
            va = chunk_end;
        }
    }
    if (image_end_out) *image_end_out = image_end;
    return 0;
}

int elf_load_user_from_vfs(uint64_t *pml4, struct file *file, size_t size,
                           struct elf_image *out) {
    if (!pml4 || !file || !out || size < sizeof(Elf64_Ehdr)) return -1;
    memset(out, 0, sizeof(*out));
    Elf64_Ehdr eh;
    Elf64_Phdr phdrs[64];
    if (elf_parse_vfs(file, size, &eh, phdrs) != 0) return -1;

    uint64_t bias = (eh.e_type == ET_DYN) ? 0x0000000000400000ULL : 0;
    out->phent = eh.e_phentsize;
    out->phnum = eh.e_phnum;
    out->phdr_vaddr = elf_phdr_fallback(&eh, phdrs, bias);
    for (uint16_t i = 0; i < eh.e_phnum; i++) {
        const Elf64_Phdr *ph = &phdrs[i];
        if (ph->p_type == PT_INTERP && ph->p_filesz > 0 && ph->p_filesz < sizeof(out->interp)) {
            char interp[128]; memset(interp,0,sizeof(interp));
            if (vfs_read_exact(file, ph->p_offset, interp, (size_t)ph->p_filesz) == 0) {
                for (size_t k=0;k<sizeof(out->interp)-1 && interp[k];k++) out->interp[k]=interp[k];
            }
        }
    }

    uint64_t image_end = 0;
    if (elf_load_segments_vfs(pml4, file, size, &eh, phdrs, bias, &image_end) != 0)
        return -1;
    out->load_bias = bias;

    uint64_t stack_top = 0x00007FFFFFF00000ULL;
    for (int i = 0; i < 2048; i++) { /* 8MB initial user stack */
        uint64_t va = stack_top - (uint64_t)(i + 1) * PAGE_SIZE;
        if (vmm_map_user_page(pml4, va, PTE_WRITE | PTE_NX) != 0) return -1;
    }
    uint64_t initial_rsp = setup_initial_stack(pml4, stack_top, "/init");
    if (!initial_rsp) return -1;
    out->entry = eh.e_entry + bias;
    out->user_stack_top = initial_rsp;
    out->brk_start = align_up(image_end, PAGE_SIZE);
    return 0;
}

int elf_load_interp_into(uint64_t *pml4, struct file *file, size_t size,
                         struct elf_image *out) {
    if (!pml4 || !file || !out || size < sizeof(Elf64_Ehdr)) return -1;
    memset(out, 0, sizeof(*out));
    Elf64_Ehdr eh;
    Elf64_Phdr phdrs[64];
    if (elf_parse_vfs(file, size, &eh, phdrs) != 0) return -1;
    if (eh.e_type != ET_DYN) return -1; /* ld.so is a shared object */
    uint64_t image_end = 0;
    if (elf_load_segments_vfs(pml4, file, size, &eh, phdrs, ELF_INTERP_BIAS,
                              &image_end) != 0)
        return -1;
    out->entry = eh.e_entry + ELF_INTERP_BIAS;
    out->load_bias = ELF_INTERP_BIAS;
    out->phdr_vaddr = elf_phdr_fallback(&eh, phdrs, ELF_INTERP_BIAS);
    out->phent = eh.e_phentsize;
    out->phnum = eh.e_phnum;
    out->brk_start = align_up(image_end, PAGE_SIZE);
    return 0;
}

int elf_load_user(const void *image, size_t size, struct elf_image *out) {
    uint64_t *pml4 = vmm_new_user_pml4();
    if (!pml4) return -1;
    if (elf_load_user_into(pml4, image, size, out) != 0) return -1;
    out->pml4_phys = vmm_virt_to_phys(pml4);

    serial_write("[elf] user image loaded entry=");
    serial_write_hex64(out->entry);
    serial_write(" pml4=");
    serial_write_hex64(out->pml4_phys);
    serial_write("\n");
    return 0;
}
