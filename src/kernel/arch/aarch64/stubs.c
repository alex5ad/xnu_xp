#include "cpu.h"
#include <kernel/types.h>
#include <kernel/vmm.h>
#include <kernel/fs.h>
#include <kernel/proc.h>

/* ARM aarch64 stubs for arch-dependent symbols referenced by shared code.
 * Minimal implementations; full ARM support comes in later milestones.
 * x86_64 is completely unaffected. */

/* identity mapping: virtual == physical */
paddr_t vmm_virt_to_phys(void *virt){ return (paddr_t)virt; }

void vmm_map_page_in(uint64_t *pml4, vaddr_t va, paddr_t pa, uint64_t flags){
    (void)pml4;(void)va;(void)pa;(void)flags;
}
uint64_t *vmm_new_user_pml4(void){ return (uint64_t *)0; }
int vmm_map_user_page(uint64_t *pml4, vaddr_t va, uint64_t flags){
    (void)pml4;(void)va;(void)flags; return 0;
}
int vmm_copy_to_user(uint64_t *pml4, vaddr_t va, const void *src, size_t len){
    (void)pml4;(void)va;(void)src;(void)len; return 0;
}
int vmm_copy_from_user(uint64_t *pml4, vaddr_t va, void *dst, size_t len){
    (void)pml4;(void)va;(void)dst;(void)len; return 0;
}
int vmm_user_range_valid(uint64_t cr3_phys, vaddr_t va, uint64_t len, int write){
    (void)cr3_phys;(void)va;(void)len;(void)write; return 1;
}
paddr_t vmm_user_va_to_phys(uint64_t *pml4, vaddr_t va){
    (void)pml4;(void)va; return (paddr_t)va;
}

/* devfs/fatfs stubs referenced by vfs.c */
struct inode *devfs_console_inode(void){ return (struct inode *)0; }
void devfs_mount_init(void){}
int devfs_get_framebuffer(void){ return 0; }
void fatfs_mount_init(void){}

/* Simple bump allocator for ARM (task stacks, etc.) */
static uintptr_t arm_heap = 0x40200000; /* within QEMU virt RAM (0x40000000+256M) */
static uintptr_t arm_heap_end = 0x4FF00000;

void *kmalloc(unsigned long n){
    (void)n;
    uintptr_t p = arm_heap;
    arm_heap += (n + 15) & ~15;
    if (arm_heap > arm_heap_end) return (void *)0;
    return (void *)p;
}
void kfree(void *p){ (void)p; /* bump allocator: no free */ }
void *kzalloc(unsigned long n){
    void *p = kmalloc(n);
    if (p) {
        unsigned long *d = p;
        unsigned long words = (n + 7) / 8;
        for (unsigned long i = 0; i < words; i++) d[i] = 0;
    }
    return p;
}

/* pmm stubs */
unsigned long pmm_alloc_page(void){ return 0; }

/* serial stubs referenced by shared code */
int serial_write(const char *s, unsigned long n){ (void)s;(void)n; return 0; }
int serial_write_hex64(unsigned long v){ (void)v; return 0; }
int serial_rx_ready(void){ return 0; }
