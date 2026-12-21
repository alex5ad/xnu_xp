#pragma once
#include <kernel/types.h>
#include <kernel/bootinfo.h>
void pmm_init(struct bootinfo *bi);
void pmm_set_hhdm_limit(uint64_t limit_bytes);
paddr_t pmm_alloc_page(void);
paddr_t pmm_alloc_contiguous(size_t pages);
void pmm_free_page(paddr_t pa);
uint64_t pmm_total_pages(void);
uint64_t pmm_free_pages(void);
