#pragma once
#include <kernel/types.h>

#define BOOTINFO_MAGIC 0x4F53424F4F54494FULL /* OSBOOTIF */

enum efi_memory_type_hint {
    EFI_RESERVED = 0,
    EFI_LOADER_CODE = 1,
    EFI_LOADER_DATA = 2,
    EFI_BOOT_SERVICES_CODE = 3,
    EFI_BOOT_SERVICES_DATA = 4,
    EFI_RUNTIME_SERVICES_CODE = 5,
    EFI_RUNTIME_SERVICES_DATA = 6,
    EFI_CONVENTIONAL_MEMORY = 7,
    EFI_UNUSABLE_MEMORY = 8,
    EFI_ACPI_RECLAIM_MEMORY = 9,
    EFI_ACPI_MEMORY_NVS = 10,
    EFI_MEMORY_MAPPED_IO = 11,
    EFI_MEMORY_MAPPED_IO_PORT_SPACE = 12,
    EFI_PAL_CODE = 13,
    EFI_PERSISTENT_MEMORY = 14,
};

struct boot_mmap_entry {
    uint32_t type;
    uint32_t pad;
    uint64_t phys_start;
    uint64_t virt_start;
    uint64_t page_count;
    uint64_t attribute;
};

struct bootinfo {
    uint64_t magic;
    uint64_t hhdm_offset;
    uint64_t kernel_phys_base;
    uint64_t kernel_virt_base;
    uint64_t kernel_size;
    uint64_t mmap_entries;
    uint64_t mmap_entry_size;
    uint64_t mmap_desc_version;
    struct boot_mmap_entry *mmap;
    uint64_t rsdp;
    struct {
        uint64_t base;
        uint64_t size;
        uint32_t width;
        uint32_t height;
        uint32_t stride; /* pixels */
        uint32_t bpp;
    } framebuffer;
};
