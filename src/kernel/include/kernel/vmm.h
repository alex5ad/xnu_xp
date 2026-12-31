#pragma once
#include <kernel/types.h>
#include <kernel/bootinfo.h>
#define PTE_PRESENT (1ULL<<0)
#define PTE_WRITE   (1ULL<<1)
#define PTE_USER    (1ULL<<2)
#define PTE_PWT     (1ULL<<3)
#define PTE_PCD     (1ULL<<4)
#define PTE_PS      (1ULL<<7)
#define PTE_GLOBAL  (1ULL<<8)
/* Software bit 9: this user PTE maps a physical page owned outside the
 * page table (shmfs object page or IPC page grant). Unmap/destroy must
 * clear the PTE without freeing the physical frame. */
#define PTE_EXTERNAL (1ULL<<9)
#define PTE_NX      (1ULL<<63)
void vmm_init(struct bootinfo *bi);
void vmm_map_page(uint64_t *pml4, vaddr_t va, paddr_t pa, uint64_t flags);
void vmm_map_page_in(uint64_t *pml4, vaddr_t va, paddr_t pa, uint64_t flags);
uint64_t *vmm_kernel_pml4(void);
uint64_t *vmm_new_user_pml4(void);
paddr_t vmm_virt_to_phys(void *virt);
void *vmm_phys_to_virt(paddr_t pa); /* HHDM direct-map alias of a physical address */
int vmm_user_range_valid(uint64_t cr3_phys, uint64_t va, uint64_t len, int write);

/* M2 user address-space operations. All addresses are low-half user VAs. */
uint64_t *vmm_clone_user_pml4(uint64_t *src_pml4);
void vmm_destroy_user_pml4(uint64_t *pml4);
int vmm_map_user_page(uint64_t *pml4, vaddr_t va, uint64_t flags);
/* Map an externally-owned physical frame into a user address space.
 * The frame is never freed by unmap/destroy (PTE_EXTERNAL). */
int vmm_map_external_user_page(uint64_t *pml4, vaddr_t va, paddr_t pa,
                               uint64_t flags);
int vmm_unmap_user_page(uint64_t *pml4, vaddr_t va);
int vmm_protect_user_range(uint64_t *pml4, vaddr_t va, uint64_t len, uint64_t flags);
int vmm_copy_to_user(uint64_t *pml4, vaddr_t va, const void *src, size_t len);
int vmm_copy_from_user(uint64_t *pml4, vaddr_t va, void *dst, size_t len);
paddr_t vmm_user_va_to_phys(uint64_t *pml4, vaddr_t va);
