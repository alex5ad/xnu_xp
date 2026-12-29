#pragma once
#include <stdint.h>
void gic_init(void);
void gic_eoi(void);
void irq_init_vectors(void);
void timer_start(void);
void timer_ack(void);
void smp_boot_secondaries(void);
int smp_cpu_count(void);
void arch_switch_to(uint64_t *old_sp_storage, uint64_t new_sp, uint64_t arg);
void arch_task_entry(void);

#define MAX_CPUS 8
extern volatile int secondary_ready[MAX_CPUS];

static inline int smp_cpu_id(void){
    unsigned long mpidr;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    return mpidr & 0xFF;
}

static inline void arch_disable_irq(void){ __asm__ volatile("msr daifset, #2"); }
static inline void arch_enable_irq(void){ __asm__ volatile("msr daifclr, #2"); }
static inline void arch_wfe(void){ __asm__ volatile("wfe":::"memory"); }
