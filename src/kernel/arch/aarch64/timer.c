#include "cpu.h"
void timer_start(void){
    __asm__ volatile("msr cntfrq_el0, %0"::"r"((unsigned long)25000000));
    __asm__ volatile("msr cntv_tval_el0, %0"::"r"((unsigned long)10000000));
    __asm__ volatile("msr cntv_ctl_el0, %0"::"r"((unsigned long)1));
}
void timer_ack(void){ __asm__ volatile("isb"); }
