#include "cpu.h"
#include <kernel/serial.h>
#include <kernel/panic.h>

struct gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  gran;
    uint8_t  base_high;
} __attribute__((packed));

struct gdt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

struct tss {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iopb_offset;
} __attribute__((packed));

static struct gdt_entry gdt[7];
static struct gdt_ptr gdtp;
static struct tss tss;
static uint8_t df_stack[4096] __attribute__((aligned(16)));
static uint8_t pf_stack[4096] __attribute__((aligned(16)));

static void gdt_set(int i, uint32_t base, uint32_t limit, uint8_t access, uint8_t gran) {
    gdt[i].base_low = base & 0xFFFF;
    gdt[i].base_mid = (base >> 16) & 0xFF;
    gdt[i].base_high = (base >> 24) & 0xFF;
    gdt[i].limit_low = limit & 0xFFFF;
    gdt[i].gran = (uint8_t)((limit >> 16) & 0x0F) | (gran & 0xF0);
    gdt[i].access = access;
}

static void gdt_set_tss(int i, uint64_t base, uint32_t limit) {
    struct {
        uint16_t limit_low;
        uint16_t base_low;
        uint8_t  base_mid;
        uint8_t  access;
        uint8_t  gran;
        uint8_t  base_high;
        uint32_t base_upper;
        uint32_t reserved;
    } __attribute__((packed)) *e = (void *)&gdt[i];
    e->limit_low = limit & 0xFFFF;
    e->base_low = base & 0xFFFF;
    e->base_mid = (base >> 16) & 0xFF;
    e->access = 0x89; /* present, type=available 64-bit TSS */
    e->gran = (uint8_t)((limit >> 16) & 0x0F);
    e->base_high = (base >> 24) & 0xFF;
    e->base_upper = (uint32_t)(base >> 32);
    e->reserved = 0;
}

extern void gdt_flush(uint64_t);

void cpu_set_rsp0(uint64_t rsp0) { tss.rsp0 = rsp0; }

void *cpu_gdtp_virt(void) { return &gdtp; }

void cpu_init(void) {
    /* null, kernel code, kernel data, user data, user code, tss(low), tss(high) */
    gdt_set(0, 0, 0, 0, 0);
    gdt_set(1, 0, 0xFFFFF, 0x9A, 0xA0); /* 64-bit code */
    gdt_set(2, 0, 0xFFFFF, 0x92, 0xC0); /* data */
    gdt_set(3, 0, 0xFFFFF, 0xF2, 0xC0); /* user data */
    gdt_set(4, 0, 0xFFFFF, 0xFA, 0xA0); /* user code */

    for (size_t i = 0; i < sizeof(tss); i++) ((uint8_t *)&tss)[i] = 0;
    tss.iopb_offset = sizeof(tss);
    tss.ist1 = (uint64_t)df_stack + sizeof(df_stack);
    tss.ist2 = (uint64_t)pf_stack + sizeof(pf_stack);
    gdt_set_tss(5, (uint64_t)&tss, sizeof(tss) - 1);

    gdtp.limit = sizeof(gdt) - 1;
    gdtp.base = (uint64_t)&gdt;
    gdt_flush((uint64_t)&gdtp);
    __asm__ volatile ("ltr %w0" : : "r"((uint16_t)0x28));

    cpu_enable_sse();
    serial_write("[cpu] gdt/tss/sse initialized\n");
}

void cpu_enable_sse(void) {
    uint64_t cr0;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1ULL << 2); /* clear EM */
    cr0 |= (1ULL << 1);  /* set MP */
    __asm__ volatile("mov %0, %%cr0" :: "r"(cr0));
    uint64_t cr4;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ULL << 9);  /* OSFXSR */
    cr4 |= (1ULL << 10); /* OSXMMEXCPT */
    __asm__ volatile("mov %0, %%cr4" :: "r"(cr4));
}
