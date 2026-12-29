#include "cpu.h"

#define PSCI_0_2_FN_CPU_OFF      0x84000002
#define PSCI_0_2_FN_CPU_ON       0x84000003
#define PSCI_0_2_FN_AFFINITY_INFO 0x84000005
#define PSCI_0_2_FN_MIGRATE      0x84000007
#define PSCI_0_2_FN_CPU_SUSPEND  0x84000009
#define PSCI_0_2_FN_SYSTEM_OFF   0x84000008
#define PSCI_0_2_FN_SYSTEM_RESET 0x84000009

volatile int secondary_ready[8];

__attribute__((noinline))
unsigned long psci_call(unsigned long fn, unsigned long arg0,
                        unsigned long arg1, unsigned long arg2){
    unsigned long ret;
    __asm__ volatile("smc #0"
        : "=r"(ret)
        : "r"(fn), "r"(arg0), "r"(arg1), "r"(arg2)
        : "memory");
    return ret;
}

void secondary_entry(void){
    unsigned long mpidr;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    int cpu = mpidr & 0xFF;
    secondary_ready[cpu] = 1;
    gic_init();
    irq_init_vectors();
    timer_start();
    __asm__ volatile("msr daifclr, #2");
    while(1){ __asm__ volatile("wfe"); }
}

void smp_boot_secondaries(void){
    unsigned long mpidr;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    int boot_cpu = mpidr & 0xFF;
    for(int cpu = 0; cpu < 4; cpu++){
        if(cpu == boot_cpu) continue;
        psci_call(PSCI_0_2_FN_CPU_ON, cpu << 8, (unsigned long)secondary_entry, 0);
    }
}

int smp_cpu_count(void){
    int n = 1;
    for(int i = 0; i < 4; i++){
        if(secondary_ready[i]) n++;
    }
    return n;
}
