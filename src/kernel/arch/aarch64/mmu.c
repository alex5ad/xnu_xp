#include "cpu.h"
static unsigned long L1[512] __attribute__((aligned(4096)));
static unsigned long L2a[512] __attribute__((aligned(4096)));
static unsigned long L2b[512] __attribute__((aligned(4096)));
void mmu_init(void){ extern void uart_puts(const char*); uart_puts("mmu: start\n");
    for(int i=0;i<512;i++) L2a[i]=(unsigned long)(i*0x200000ULL)|0x700|1;
    for(int i=0;i<512;i++) L2b[i]=(unsigned long)(0x40000000ULL+i*0x200000ULL)|0x700|1;
    L1[0]=(unsigned long)L2a | 3;
    L1[1]=(unsigned long)L2b | 3;
    /* MAIR */
    __asm__ volatile("msr mair_el1, %0"::"r"(0xFFULL));
    __asm__ volatile("msr tcr_el1, %0"::"r"(0x3019ULL)); /* 4KB, 25-bit? */
    __asm__ volatile("msr ttbr0_el1, %0"::"r"(L1));
    unsigned long sctlr;
    __asm__ volatile("mrs %0, sctlr_el1":"=r"(sctlr));
    sctlr |= (1<<0)|(1<<2)|(1<<12);
    __asm__ volatile("msr sctlr_el1, %0"::"r"(sctlr));
    __asm__ volatile("isb"); uart_puts("mmu: enabled\n");
}
