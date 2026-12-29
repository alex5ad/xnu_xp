#include "cpu.h"
#include <kernel/proc.h>

void uart_puts(const char*);
void mmu_init(void);
void gic_init(void);
void irq_init_vectors(void);
void timer_start(void);
void smp_boot_secondaries(void);
int smp_cpu_count(void);
void sched_init(void);
void sched_start(void);
struct task *task_create_kernel(const char *name, void (*entry)(void *), void *arg);

static void test_task(void *arg){
    (void)arg;
    uart_puts("xnu_xp aarch64: test task running\n");
    for(;;){
        sched_yield();
    }
}

void kmain(void){
    uart_puts("xnu_xp aarch64: boot ok\n");
    mmu_init();
    gic_init();
    irq_init_vectors();
    timer_start();
    smp_boot_secondaries();
    __asm__ volatile("msr daifclr, #2");
    sched_init();
    task_create_kernel("test", test_task, (void *)0);
    uart_puts("xnu_xp aarch64: scheduler started\n");
    sched_start();
    /* Unreachable */
    for(;;) arch_wfe();
}
