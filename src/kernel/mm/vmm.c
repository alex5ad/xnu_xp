#include <kernel/vmm.h>
#include <kernel/pmm.h>
#include <kernel/serial.h>
#include <kernel/panic.h>

static uint64_t *kernel_pml4;
static uint64_t hhdm;
uint64_t g_vmm_hhdm_limit = 0;

static inline uint64_t pml4_i(vaddr_t va) { return (va >> 39) & 0x1FF; }
static inline uint64_t pdpt_i(vaddr_t va) { return (va >> 30) & 0x1FF; }
static inline uint64_t pd_i(vaddr_t va)   { return (va >> 21) & 0x1FF; }
static inline uint64_t pt_i(vaddr_t va)   { return (va >> 12) & 0x1FF; }

static uint64_t *table_virt(paddr_t pa) {
    return (uint64_t *)(hhdm + pa);
}

static uint64_t *ensure_table(uint64_t *table, uint16_t idx, uint64_t flags) {
    uint64_t need = PTE_PRESENT | PTE_WRITE;
    if (flags & PTE_USER) need |= PTE_USER;
    uint64_t entry = table[idx];
    if (entry & PTE_PRESENT) {
        if ((need & ~entry) != 0) table[idx] = entry | need;
        return table_virt(entry & 0x000FFFFFFFFFF000ULL);
    }
    paddr_t next = pmm_alloc_page();
    table[idx] = next | need;
    return table_virt(next);
}

void vmm_map_page(uint64_t *pml4, vaddr_t va, paddr_t pa, uint64_t flags) {
    uint64_t *pdpt = ensure_table(pml4, (uint16_t)pml4_i(va), flags);
    uint64_t *pd   = ensure_table(pdpt, (uint16_t)pdpt_i(va), flags);
    uint64_t *pt   = ensure_table(pd,   (uint16_t)pd_i(va), flags);
    pt[pt_i(va)] = (pa & 0x000FFFFFFFFFF000ULL) | flags | PTE_PRESENT;
    __asm__ volatile("invlpg (%0)" :: "r"(va) : "memory");
}


void vmm_init(struct bootinfo *bi) {
    hhdm = bi->hhdm_offset;
    kernel_pml4 = (uint64_t *)(hhdm + pmm_alloc_page());
    /* pmm_alloc_page already zeroed */

    /* Map HHDM for all physical memory (using 2MB pages where aligned) */
    /* For M0 simplicity use 4K pages over detected range; limit to 4GiB for safety */
    uint64_t max_phys = 0;
    for (uint64_t i = 0; i < bi->mmap_entries; i++) {
        struct boot_mmap_entry *e = (struct boot_mmap_entry *)((uint8_t *)bi->mmap + i * bi->mmap_entry_size);
        uint64_t end = e->phys_start + e->page_count * PAGE_SIZE;
        if (end > max_phys) max_phys = end;
    }
    /* Bootstrap HHDM cap: 16GiB for now. Full high-memory support needs on-demand
     * HHDM growth / direct-map management (M2+). */
    uint64_t hhdm_limit = max_phys;
    if (hhdm_limit > 0x400000000ULL) hhdm_limit = 0x400000000ULL; /* 16GiB cap for bootstrap */
    hhdm_limit = align_up(hhdm_limit, 2ULL * 1024 * 1024);
    g_vmm_hhdm_limit = hhdm_limit;
    extern void pmm_set_hhdm_limit(uint64_t limit_bytes);
    pmm_set_hhdm_limit(g_vmm_hhdm_limit);
    max_phys = hhdm_limit;
    serial_write("[vmm] mapping HHDM up to "); serial_write_hex64(max_phys); serial_write("\n");

    /* Map HHDM. Legacy APIC/IOAPIC windows are mapped 4K at a time as UC
     * (PCD+PWT); everything else uses 2MB pages. */
    for (uint64_t pa = 0; pa < max_phys; pa += 2ULL * 1024 * 1024) {
        vaddr_t va = hhdm + pa;
        uint64_t *pdpt = ensure_table(kernel_pml4, (uint16_t)pml4_i(va), PTE_WRITE);
        uint64_t *pd   = ensure_table(pdpt, (uint16_t)pdpt_i(va), PTE_WRITE);
        int mmio_window = (pa <= 0xFEC00000ULL && pa + 2ULL * 1024 * 1024 > 0xFEC00000ULL) ||
                          (pa <= 0xFEE00000ULL && pa + 2ULL * 1024 * 1024 > 0xFEE00000ULL);
        if (mmio_window) {
            for (uint64_t off = 0; off < 2ULL * 1024 * 1024; off += PAGE_SIZE)
                vmm_map_page(kernel_pml4, hhdm + pa + off, pa + off,
                             PTE_WRITE | PTE_PCD | PTE_PWT | PTE_NX);
        } else {
            pd[pd_i(va)] = (pa & 0x000FFFFFFFE00000ULL) | PTE_PRESENT | PTE_WRITE | PTE_PS | PTE_GLOBAL;
        }
    }

    /* Identity-map the first 2MB for the AP real-mode trampoline. This lives
     * in the final kernel PML4, so the boot-loader identity map is no longer
     * needed after the CR3 switch. */
    {
        uint64_t *pdpt = ensure_table(kernel_pml4, (uint16_t)pml4_i(0), PTE_WRITE);
        uint64_t *pd   = ensure_table(pdpt, (uint16_t)pdpt_i(0), PTE_WRITE);
        pd[pd_i(0)] = PTE_PRESENT | PTE_WRITE | PTE_PS | PTE_GLOBAL;
    }
    serial_write("[vmm] identity low 2MB mapped for AP trampoline\n");

    /* Map kernel at higher half (4K pages) with W^X based on linker symbols */
    extern char __text_start[], __text_end[];
    extern char __rodata_start[], __rodata_end[];
    extern char __data_start[], __data_end[];
    extern char __bss_start[], __bss_end[];
    uint64_t kphys = bi->kernel_phys_base;
    uint64_t kvirt = bi->kernel_virt_base;
    uint64_t text_s = align_down((uint64_t)__text_start, PAGE_SIZE);
    uint64_t text_e = align_up((uint64_t)__text_end, PAGE_SIZE);
    uint64_t ro_s   = align_down((uint64_t)__rodata_start, PAGE_SIZE);
    uint64_t ro_e   = align_up((uint64_t)__rodata_end, PAGE_SIZE);
    uint64_t data_s = align_down((uint64_t)__data_start, PAGE_SIZE);
    uint64_t data_e = align_up((uint64_t)__data_end, PAGE_SIZE);
    uint64_t bss_s  = align_down((uint64_t)__bss_start, PAGE_SIZE);
    uint64_t bss_e  = align_up((uint64_t)__bss_end, PAGE_SIZE);

    for (uint64_t va = text_s; va < text_e; va += PAGE_SIZE)
        vmm_map_page(kernel_pml4, va, kphys + (va - kvirt), PTE_GLOBAL /* RX: no WRITE, no NX */);
    for (uint64_t va = ro_s; va < ro_e; va += PAGE_SIZE)
        vmm_map_page(kernel_pml4, va, kphys + (va - kvirt), PTE_GLOBAL | PTE_NX /* R */);
    for (uint64_t va = data_s; va < data_e; va += PAGE_SIZE)
        vmm_map_page(kernel_pml4, va, kphys + (va - kvirt), PTE_GLOBAL | PTE_WRITE | PTE_NX /* RW */);
    for (uint64_t va = bss_s; va < bss_e; va += PAGE_SIZE)
        vmm_map_page(kernel_pml4, va, kphys + (va - kvirt), PTE_GLOBAL | PTE_WRITE | PTE_NX /* RW */);
    serial_write("[vmm] kernel mapped W^X (text RX, ro R, data/bss RW/NX)\n");

    /* Identity-map first 2MB as a safety trampoline (for boot stack pointers already used? no, stack is in kernel bss) */
    /* Map framebuffer if present */
    if (bi->framebuffer.base && bi->framebuffer.size) {
        uint64_t fb = bi->framebuffer.base;
        uint64_t fb_size = align_up(bi->framebuffer.size, PAGE_SIZE);
        for (uint64_t off = 0; off < fb_size; off += PAGE_SIZE) {
            vmm_map_page(kernel_pml4, hhdm + fb + off, fb + off, PTE_WRITE | PTE_NX);
        }
    }

    /* Enable NXE so PTE_NX is honored */
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000080u));
    uint64_t efer = ((uint64_t)hi << 32) | lo;
    if (!(efer & (1ULL << 11))) {
        efer |= (1ULL << 11);
        lo = (uint32_t)efer;
        hi = (uint32_t)(efer >> 32);
        __asm__ volatile("wrmsr" :: "a"(lo), "d"(hi), "c"(0xC0000080u));
        serial_write("[vmm] EFER.NXE enabled\n");
    } else {
        serial_write("[vmm] EFER.NXE already set\n");
    }

    __asm__ volatile("mov %0, %%cr3" :: "r"((uint64_t)kernel_pml4 - hhdm) : "memory");
    serial_write("[vmm] new PML4 loaded\n");


}

uint64_t *vmm_kernel_pml4(void) { return kernel_pml4; }

uint64_t *vmm_new_user_pml4(void) {
    uint64_t *pml4 = (uint64_t *)(hhdm + pmm_alloc_page());
    /* Share kernel higher-half mappings; user half starts empty. */
    for (int i = 256; i < 512; i++) pml4[i] = kernel_pml4[i];
    return pml4;
}

void vmm_map_page_in(uint64_t *pml4, vaddr_t va, paddr_t pa, uint64_t flags) {
    vmm_map_page(pml4, va, pa, flags);
}

paddr_t vmm_virt_to_phys(void *virt) {
    return (paddr_t)((uint64_t)virt - hhdm);
}

void *vmm_phys_to_virt(paddr_t pa) {
    return (void *)(hhdm + pa);
}

int vmm_user_range_valid(uint64_t cr3_phys, uint64_t va, uint64_t len, int write) {
    if (len == 0) return 1;
    if (va > UINT64_MAX - len) return 0;
    if (va >= 0x0000800000000000ULL) return 0; /* low-half user addresses only */

    uint64_t end = va + len;
    uint64_t *pml4 = table_virt(cr3_phys & 0x000FFFFFFFFFF000ULL);

    for (uint64_t addr = va; addr < end; ) {
        uint64_t next_page = (addr & PAGE_MASK) + PAGE_SIZE;

        uint64_t e = pml4[pml4_i(addr)];
        if (!(e & PTE_PRESENT) || !(e & PTE_USER)) return 0;
        uint64_t *pdpt = table_virt(e & 0x000FFFFFFFFFF000ULL);

        e = pdpt[pdpt_i(addr)];
        if (!(e & PTE_PRESENT) || !(e & PTE_USER)) return 0;
        uint64_t *pd = table_virt(e & 0x000FFFFFFFFFF000ULL);

        e = pd[pd_i(addr)];
        if (!(e & PTE_PRESENT) || !(e & PTE_USER) || (e & PTE_PS)) return 0;
        uint64_t *pt = table_virt(e & 0x000FFFFFFFFFF000ULL);

        e = pt[pt_i(addr)];
        if (!(e & PTE_PRESENT) || !(e & PTE_USER)) return 0;
        if (write && !(e & PTE_WRITE)) return 0;

        addr = next_page;
    }
    return 1;
}

#define PTE_ADDR_MASK 0x000FFFFFFFFFF000ULL
#define PTE_FLAG_MASK (~PTE_ADDR_MASK)

/* Return the final 4K PTE for a low-half user address, or NULL if unmapped. */
static uint64_t *user_pt_entry(uint64_t *pml4, vaddr_t va) {
    if (!pml4 || va >= 0x0000800000000000ULL) return NULL;
    uint64_t e = pml4[pml4_i(va)];
    if (!(e & PTE_PRESENT) || !(e & PTE_USER) || (e & PTE_PS)) return NULL;
    uint64_t *pdpt = table_virt(e & PTE_ADDR_MASK);
    e = pdpt[pdpt_i(va)];
    if (!(e & PTE_PRESENT) || !(e & PTE_USER) || (e & PTE_PS)) return NULL;
    uint64_t *pd = table_virt(e & PTE_ADDR_MASK);
    e = pd[pd_i(va)];
    if (!(e & PTE_PRESENT) || !(e & PTE_USER) || (e & PTE_PS)) return NULL;
    uint64_t *pt = table_virt(e & PTE_ADDR_MASK);
    return &pt[pt_i(va)];
}

/* Deep-copy one level of a user page table. level 4=PML4 ... 1=PT. */
static int clone_table_level(uint64_t *src, uint64_t *dst, int level) {
    uint64_t keep = PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_PWT | PTE_PCD | PTE_NX;
    for (int i = 0; i < 512; i++) {
        uint64_t e = src[i];
        if (!(e & PTE_PRESENT)) continue;
        if (level == 1) {
            paddr_t old_pa = e & PTE_ADDR_MASK;
            if (e & PTE_EXTERNAL) {
                /* Shared/external frame (shm/IPC grant): fork shares it. */
                dst[i] = e;
                continue;
            }
            paddr_t new_pa = pmm_alloc_page();
            if (!new_pa) return -1;
            uint8_t *s = (uint8_t *)(hhdm + old_pa);
            uint8_t *d = (uint8_t *)(hhdm + new_pa);
            for (uint64_t j = 0; j < PAGE_SIZE; j++) d[j] = s[j];
            dst[i] = new_pa | (e & PTE_FLAG_MASK);
            continue;
        }
        if (e & PTE_PS) return -1; /* no huge-page user mappings in this subset */
        paddr_t child = pmm_alloc_page();
        if (!child) return -1;
        dst[i] = child | (e & keep);
        if (clone_table_level(table_virt(e & PTE_ADDR_MASK),
                              table_virt(child), level - 1) != 0) return -1;
    }
    return 0;
}

uint64_t *vmm_clone_user_pml4(uint64_t *src_pml4) {
    if (!src_pml4) return NULL;
    paddr_t pml4_pa = pmm_alloc_page();
    if (!pml4_pa) return NULL;
    uint64_t *dst = table_virt(pml4_pa);

    /* Entries 256..511 are shared kernel mappings; do not clone/free them. */
    for (int i = 0; i < 256; i++) {
        uint64_t e = src_pml4[i];
        if (!(e & PTE_PRESENT)) continue;
        if (e & PTE_PS) return NULL;
        paddr_t child = pmm_alloc_page();
        if (!child) return NULL;
        dst[i] = child | (e & (PTE_PRESENT | PTE_WRITE | PTE_USER | PTE_PWT | PTE_PCD | PTE_NX));
        if (clone_table_level(table_virt(e & PTE_ADDR_MASK),
                              table_virt(child), 3) != 0) return NULL;
    }
    for (int i = 256; i < 512; i++) dst[i] = src_pml4[i];
    return dst;
}

static void destroy_table_level(uint64_t *table, int level) {
    for (int i = 0; i < 512; i++) {
        uint64_t e = table[i];
        if (!(e & PTE_PRESENT)) continue;
        if (level == 1) {
            /* Externally-owned frames (shm/IPC grants) survive address-space
             * teardown; their owner frees them explicitly. */
            if (!(e & PTE_EXTERNAL)) pmm_free_page(e & PTE_ADDR_MASK);
            continue;
        }
        if (e & PTE_PS) continue; /* never free a huge backing page here */
        destroy_table_level(table_virt(e & PTE_ADDR_MASK), level - 1);
        pmm_free_page(e & PTE_ADDR_MASK);
    }
}

void vmm_destroy_user_pml4(uint64_t *pml4) {
    if (!pml4) return;
    for (int i = 0; i < 256; i++) {
        uint64_t e = pml4[i];
        if (!(e & PTE_PRESENT) || (e & PTE_PS)) continue;
        destroy_table_level(table_virt(e & PTE_ADDR_MASK), 3);
        pmm_free_page(e & PTE_ADDR_MASK);
    }
    pmm_free_page(vmm_virt_to_phys(pml4));
}

int vmm_map_user_page(uint64_t *pml4, vaddr_t va, uint64_t flags) {
    paddr_t pa = pmm_alloc_page();
    if (!pa) return -1;
    vmm_map_page(pml4, va, pa, flags | PTE_USER | PTE_PRESENT);
    return 0;
}

int vmm_map_external_user_page(uint64_t *pml4, vaddr_t va, paddr_t pa,
                               uint64_t flags) {
    if (!pa) return -1;
    vmm_map_page(pml4, va, pa,
                 flags | PTE_USER | PTE_PRESENT | PTE_EXTERNAL);
    return 0;
}

int vmm_unmap_user_page(uint64_t *pml4, vaddr_t va) {
    uint64_t *pte = user_pt_entry(pml4, va);
    if (!pte) return -1;
    if (!(*pte & PTE_EXTERNAL)) pmm_free_page(*pte & PTE_ADDR_MASK);
    *pte = 0;
    __asm__ volatile("invlpg (%0)" :: "r"(va) : "memory");
    return 0;
}

int vmm_protect_user_range(uint64_t *pml4, vaddr_t va, uint64_t len, uint64_t flags) {
    if (!len || va > UINT64_MAX - len) return -1;
    uint64_t end = va + len;
    for (uint64_t addr = va & PAGE_MASK; addr < end; addr += PAGE_SIZE) {
        uint64_t *pte = user_pt_entry(pml4, addr);
        if (!pte) return -1;
        /* Preserve software ownership bits (9..11, incl. PTE_EXTERNAL). */
        uint64_t sw = *pte & (7ULL << 9);
        *pte = (*pte & PTE_ADDR_MASK) | sw | flags | PTE_PRESENT | PTE_USER;
        __asm__ volatile("invlpg (%0)" :: "r"(addr) : "memory");
    }
    return 0;
}

paddr_t vmm_user_va_to_phys(uint64_t *pml4, vaddr_t va) {
    uint64_t *pte = user_pt_entry(pml4, va);
    if (!pte) return 0;
    return (*pte & PTE_ADDR_MASK) | (va & ~PAGE_MASK);
}

int vmm_copy_to_user(uint64_t *pml4, vaddr_t va, const void *src, size_t len) {
    const uint8_t *s = (const uint8_t *)src;
    while (len) {
        paddr_t pa = vmm_user_va_to_phys(pml4, va);
        if (!pa) return -1;
        size_t chunk = PAGE_SIZE - (size_t)(va & ~PAGE_MASK);
        if (chunk > len) chunk = len;
        uint8_t *d = (uint8_t *)(hhdm + pa);
        for (size_t i = 0; i < chunk; i++) d[i] = s[i];
        va += chunk; s += chunk; len -= chunk;
    }
    return 0;
}

int vmm_copy_from_user(uint64_t *pml4, vaddr_t va, void *dst, size_t len) {
    uint8_t *d = (uint8_t *)dst;
    while (len) {
        paddr_t pa = vmm_user_va_to_phys(pml4, va);
        if (!pa) return -1;
        size_t chunk = PAGE_SIZE - (size_t)(va & ~PAGE_MASK);
        if (chunk > len) chunk = len;
        uint8_t *s = (uint8_t *)(hhdm + pa);
        for (size_t i = 0; i < chunk; i++) d[i] = s[i];
        va += chunk; d += chunk; len -= chunk;
    }
    return 0;
}
