#include "cpu.h"
#define GICD 0x08000000ULL
#define GICC 0x08010000ULL
void gic_init(void){
    *(volatile unsigned*)(GICD+0x0) |= 1;           /* enable distributor */
    *(volatile unsigned*)(GICC+0x0) |= 1;           /* enable cpu interface */
    /* enable PPI 27 (virtual timer) */
    *(volatile unsigned*)(GICD+0x100+(27/32)*4) |= (1u<<(27%32));
    *(volatile unsigned*)(GICC+0x4) = 0xF0;         /* priority mask */
}
void gic_eoi(void){
    *(volatile unsigned*)(GICC+0x40) = 0;           /* EOI */
    *(volatile unsigned*)(GICC+0x30) = 0;           /* deactivate */
}
