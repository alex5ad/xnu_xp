#include <kernel/pmm.h>
#include <kernel/serial.h>
#include <kernel/panic.h>

static uint8_t *bitmap;
static uint64_t bitmap_size;
static uint64_t total_pages;
static uint64_t free_pages_count;
static uint64_t highest_page;
static uint64_t hhdm;
static uint64_t last_alloc;
static uint64_t hhdm_limit_pages;

extern uint64_t g_vmm_hhdm_limit;

static inline void bm_set(uint64_t i)   { bitmap[i / 8] |= (uint8_t)(1u << (i % 8)); }
static inline void bm_clear(uint64_t i) { bitmap[i / 8] &= (uint8_t)~(1u << (i % 8)); }
static inline int  bm_test(uint64_t i)  { return (bitmap[i / 8] >> (i % 8)) & 1u; }

static int usable_type(uint32_t t) {
    return t == EFI_CONVENTIONAL_MEMORY || t == EFI_BOOT_SERVICES_CODE || t == EFI_BOOT_SERVICES_DATA;
}

#define BOOTSTRAP_HHDM_LIMIT_BYTES (16ULL * 1024ULL * 1024ULL * 1024ULL)

void pmm_set_hhdm_limit(uint64_t limit_bytes) {
    hhdm_limit_pages = limit_bytes / PAGE_SIZE;
    if (hhdm_limit_pages == 0 || hhdm_limit_pages > highest_page)
        hhdm_limit_pages = highest_page;
}

void pmm_init(struct bootinfo *bi) {
    hhdm = bi->hhdm_offset;
    uint64_t max_addr = 0;
    for (uint64_t i = 0; i < bi->mmap_entries; i++) {
        struct boot_mmap_entry *e = (struct boot_mmap_entry *)((uint8_t *)bi->mmap + i * bi->mmap_entry_size);
        uint64_t end = e->phys_start + e->page_count * PAGE_SIZE;
        if (end > max_addr) max_addr = end;
    }
    highest_page = align_up(max_addr, PAGE_SIZE) / PAGE_SIZE;
    total_pages = highest_page;
    bitmap_size = (total_pages + 7) / 8;

    /* find place for bitmap in first usable region that fits */
    paddr_t bitmap_phys = 0;
    for (uint64_t i = 0; i < bi->mmap_entries; i++) {
        struct boot_mmap_entry *e = (struct boot_mmap_entry *)((uint8_t *)bi->mmap + i * bi->mmap_entry_size);
        if (!usable_type(e->type)) continue;
        uint64_t start = align_up(e->phys_start, PAGE_SIZE);
        uint64_t end = e->phys_start + e->page_count * PAGE_SIZE;
        /* keep bitmap above 1MB and outside kernel image */
        uint64_t kstart = bi->kernel_phys_base;
        uint64_t kend = align_up(bi->kernel_phys_base + bi->kernel_size, PAGE_SIZE);
        if (start < 0x100000) start = 0x100000;
        if (start >= end) continue;
        /* avoid kernel */
        if (start < kend && end > kstart) {
            if (kend + bitmap_size <= end) { bitmap_phys = kend; break; }
            continue;
        }
        if (start + bitmap_size <= end) { bitmap_phys = start; break; }
    }
    if (bitmap_phys == 0) panic("PMM: no space for bitmap", 0);

    bitmap = (uint8_t *)(hhdm + bitmap_phys);
    /* mark all reserved initially */
    for (uint64_t i = 0; i < bitmap_size; i++) bitmap[i] = 0xFF;
    free_pages_count = 0;

    /* free usable regions */
    for (uint64_t i = 0; i < bi->mmap_entries; i++) {
        struct boot_mmap_entry *e = (struct boot_mmap_entry *)((uint8_t *)bi->mmap + i * bi->mmap_entry_size);
        if (!usable_type(e->type)) continue;
        for (uint64_t p = 0; p < e->page_count; p++) {
            paddr_t pa = e->phys_start + p * PAGE_SIZE;
            uint64_t idx = pa / PAGE_SIZE;
            if (idx >= highest_page) continue;
            if (pa < 0x100000) continue; /* preserve low memory */
            if (pa >= bitmap_phys && pa < align_up(bitmap_phys + bitmap_size, PAGE_SIZE)) continue;
            if (pa >= bi->kernel_phys_base && pa < align_up(bi->kernel_phys_base + bi->kernel_size, PAGE_SIZE)) continue;
            if (bm_test(idx)) { bm_clear(idx); free_pages_count++; }
        }
    }

    uint64_t limit_bytes = g_vmm_hhdm_limit;
    if (limit_bytes == 0) limit_bytes = BOOTSTRAP_HHDM_LIMIT_BYTES;
    if (limit_bytes > BOOTSTRAP_HHDM_LIMIT_BYTES) limit_bytes = BOOTSTRAP_HHDM_LIMIT_BYTES;
    pmm_set_hhdm_limit(limit_bytes);
    serial_write("[pmm] total pages="); serial_write_dec64(total_pages);
    serial_write(" free="); serial_write_dec64(free_pages_count);
    serial_write(" bitmap_phys="); serial_write_hex64(bitmap_phys);
    serial_write(" hhdm_limit="); serial_write_hex64(hhdm_limit_pages * PAGE_SIZE); serial_write("\n");
}

paddr_t pmm_alloc_page(void) {
    /* next-fit O(1) average, constrained to HHDM-mapped range for direct access */
    uint64_t limit = highest_page;
    if (hhdm_limit_pages && hhdm_limit_pages < limit) limit = hhdm_limit_pages;
    for (uint64_t pass = 0; pass < 2; pass++) {
        uint64_t start = (pass == 0) ? last_alloc : 0;
        uint64_t end   = (pass == 0) ? limit : last_alloc;
        if (start >= end) continue;
        for (uint64_t i = start; i < end; i++) {
            if (!bm_test(i)) {
                bm_set(i);
                if (free_pages_count) free_pages_count--;
                last_alloc = i + 1;
                paddr_t pa = i * PAGE_SIZE;
                /* zero page via HHDM */
                uint8_t *p = (uint8_t *)(hhdm + pa);
                for (uint64_t j = 0; j < PAGE_SIZE; j++) p[j] = 0;
                return pa;
            }
        }
    }
    panic("PMM: out of memory (within HHDM-mapped range)", limit);
    __builtin_unreachable();
}

paddr_t pmm_alloc_contiguous(size_t pages) {
    if (pages == 0) return 0;

    uint64_t limit = highest_page;
    if (hhdm_limit_pages && hhdm_limit_pages < limit) limit = hhdm_limit_pages;
    if (pages > limit) panic("PMM: contiguous request too large", pages);

    for (uint64_t pass = 0; pass < 2; pass++) {
        uint64_t start = (pass == 0) ? last_alloc : 0;
        uint64_t end   = (pass == 0) ? limit : last_alloc;
        if (start >= end || pages > end - start) continue;

        for (uint64_t i = start; i <= end - pages; i++) {
            int ok = 1;
            for (uint64_t j = 0; j < pages; j++) {
                if (bm_test(i + j)) { ok = 0; break; }
            }
            if (!ok) continue;

            for (uint64_t j = 0; j < pages; j++) bm_set(i + j);
            if (free_pages_count >= pages) free_pages_count -= pages;
            else free_pages_count = 0;
            last_alloc = i + pages;

            paddr_t pa = i * PAGE_SIZE;
            uint8_t *p = (uint8_t *)(hhdm + pa);
            for (uint64_t j = 0; j < pages * PAGE_SIZE; j++) p[j] = 0;
            return pa;
        }
    }
    panic("PMM: out of contiguous memory (within HHDM range)", pages);
    __builtin_unreachable();
}

void pmm_free_page(paddr_t pa) {
    uint64_t i = pa / PAGE_SIZE;
    if (i >= highest_page) return;
    if (!bm_test(i)) return;
    bm_clear(i);
    free_pages_count++;
}

uint64_t pmm_total_pages(void) { return total_pages; }
uint64_t pmm_free_pages(void) { return free_pages_count; }
