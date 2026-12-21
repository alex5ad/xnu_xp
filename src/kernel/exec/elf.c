#include <kernel/elf.h>
#include <kernel/pmm.h>
#include <kernel/vmm.h>
#include <kernel/serial.h>

#define ET_EXEC 2
#define ET_DYN  3
#define EM_X86_64 62
#define PT_LOAD 1

#define PF_X 1u
#define PF_W 2u
#define PF_R 4u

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

static uint64_t flags_for(uint32_t pf) {
    uint64_t f = PTE_USER;
    if (pf & PF_W) f |= PTE_WRITE;
    if (!(pf & PF_X)) f |= PTE_NX;
    if ((pf & PF_W) && (pf & PF_X)) f |= PTE_NX; /* W^X */
    return f;
}

int elf_load_user(const void *image, size_t size, struct elf_image *out) {
    if (!image || !out || size < sizeof(Elf64_Ehdr)) return -1;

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

    uint64_t *pml4 = vmm_new_user_pml4();
    if (!pml4) return -1;

    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        const Elf64_Phdr *ph = (const Elf64_Phdr *)(bytes + eh->e_phoff +
                                                   (size_t)i * eh->e_phentsize);
        if (ph->p_type != PT_LOAD) continue;
        if (ph->p_memsz < ph->p_filesz) return -1;
        if (ph->p_filesz && ph->p_offset > size) return -1;
        if (ph->p_filesz > size - ph->p_offset) return -1;

        uint64_t file_end = ph->p_vaddr + ph->p_filesz;
        uint64_t va_start = align_down(ph->p_vaddr, PAGE_SIZE);
        uint64_t va_end = align_up(ph->p_vaddr + ph->p_memsz, PAGE_SIZE);

        for (uint64_t va = va_start; va < va_end; va += PAGE_SIZE) {
            paddr_t pa = pmm_alloc_page();
            if (!pa) return -1;
            uint8_t *dst = (uint8_t *)(HHDM_BASE + pa);
            memset(dst, 0, PAGE_SIZE);

            uint64_t copy_start = ph->p_vaddr > va ? ph->p_vaddr : va;
            uint64_t copy_end = file_end < va + PAGE_SIZE ? file_end : va + PAGE_SIZE;
            if (copy_end > copy_start) {
                uint64_t off = ph->p_offset + (copy_start - ph->p_vaddr);
                memcpy(dst + (copy_start - va), bytes + off, (size_t)(copy_end - copy_start));
            }

            vmm_map_page_in(pml4, va, pa, flags_for(ph->p_flags));
        }
    }

    /* Fixed 16 KiB user stack at the top of the low half. */
    uint64_t stack_top = 0x00007FFFFFF00000ULL;
    for (int i = 0; i < 4; i++) {
        paddr_t pa = pmm_alloc_page();
        if (!pa) return -1;
        uint64_t va = stack_top - (uint64_t)(i + 1) * PAGE_SIZE;
        vmm_map_page_in(pml4, va, pa, PTE_USER | PTE_WRITE | PTE_NX);
    }

    out->entry = eh->e_entry;
    out->user_stack_top = stack_top - 16; /* argc=0, argv=NULL, both in-page */
    out->pml4_phys = vmm_virt_to_phys(pml4);

    serial_write("[elf] user image loaded entry=");
    serial_write_hex64(out->entry);
    serial_write(" pml4=");
    serial_write_hex64(out->pml4_phys);
    serial_write("\n");
    return 0;
}
