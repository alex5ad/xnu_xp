#pragma once
#include <kernel/types.h>
#include <kernel/acpi.h>

struct cpu {
    uint32_t index;
    uint32_t apic_id;
    volatile uint32_t online;
    uint64_t idle_rsp0;
};

extern struct cpu g_cpus[MAX_CPUS];

uint32_t smp_online_count(void);
void smp_mark_online(uint32_t apic_id, uint32_t fallback_index);
void smp_init(uint64_t kernel_phys, uint64_t kernel_virt, uint64_t kernel_pml4_phys);
