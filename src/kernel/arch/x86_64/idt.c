#include "cpu.h"
#include <kernel/serial.h>
#include <kernel/panic.h>
#include <kernel/acpi.h>
#include <kernel/proc.h>
#include <kernel/kms.h>

extern void lapic_eoi(void);
extern int g_timer_source_apic;

struct idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  ist;
    uint8_t  type_attr;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t zero;
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static struct idt_entry idt[256];
static struct idt_ptr idtp;

extern void *isr_stub_table[];

static void idt_set_gate(int n, uint64_t handler, uint8_t ist, uint8_t type_attr) {
    idt[n].offset_low = handler & 0xFFFF;
    idt[n].selector = 0x08;
    idt[n].ist = ist & 7;
    idt[n].type_attr = type_attr;
    idt[n].offset_mid = (handler >> 16) & 0xFFFF;
    idt[n].offset_high = (uint32_t)(handler >> 32);
    idt[n].zero = 0;
}

static const char *exc_name(uint64_t v) {
    static const char *names[] = {
        "#DE Divide Error", "#DB Debug", "NMI", "#BP Breakpoint",
        "#OF Overflow", "#BR Bound Range", "#UD Invalid Opcode", "#NM Device Not Available",
        "#DF Double Fault", "Coprocessor Segment Overrun", "#TS Invalid TSS", "#NP Segment Not Present",
        "#SS Stack Fault", "#GP General Protection", "#PF Page Fault", "Reserved",
        "#MF x87 FP", "#AC Alignment Check", "#MC Machine Check", "#XM SIMD FP",
        "#VE Virtualization", "#CP Control Protection"
    };
    if (v < (sizeof(names)/sizeof(names[0]))) return names[v];
    return "Exception";
}

static void dump_registers(struct registers *r) {
    serial_write("  vector="); serial_write_dec64(r->vector);
    serial_write(" err="); serial_write_hex64(r->error_code); serial_write("\n");
    serial_write("  rip="); serial_write_hex64(r->rip);
    serial_write(" rsp="); serial_write_hex64(r->rsp);
    serial_write(" rflags="); serial_write_hex64(r->rflags); serial_write("\n");
    serial_write("  cr2="); serial_write_hex64(rdcr2());
    serial_write(" cr3="); serial_write_hex64(rdcr3()); serial_write("\n");
    serial_write("  rax="); serial_write_hex64(r->rax);
    serial_write(" rbx="); serial_write_hex64(r->rbx);
    serial_write(" rcx="); serial_write_hex64(r->rcx);
    serial_write(" rdx="); serial_write_hex64(r->rdx); serial_write("\n");
    serial_write("  rsi="); serial_write_hex64(r->rsi);
    serial_write(" rdi="); serial_write_hex64(r->rdi);
    serial_write(" rbp="); serial_write_hex64(r->rbp); serial_write("\n");
}

static inline void outb(uint16_t port, uint8_t val) { __asm__ volatile("outb %0,%1"::"a"(val),"Nd"(port)); }
static inline uint8_t inb(uint16_t port) { uint8_t v; __asm__ volatile("inb %1,%0":"=a"(v):"Nd"(port)); return v; }
static inline void io_wait(void) { outb(0x80, 0); }

static void pic_eoi(uint8_t irq) {
    if (irq >= 8) outb(0xA0, 0x20);
    outb(0x20, 0x20);
}

volatile uint64_t g_timer_ticks = 0;

static void pic_remap(void) {
    uint8_t a1 = inb(0x21);
    uint8_t a2 = inb(0xA1);
    outb(0x20, 0x11); io_wait(); outb(0xA0, 0x11); io_wait();
    outb(0x21, 0x20); io_wait(); outb(0xA1, 0x28); io_wait();
    outb(0x21, 0x04); io_wait(); outb(0xA1, 0x02); io_wait();
    outb(0x21, 0x01); io_wait(); outb(0xA1, 0x01); io_wait();
    outb(0x21, a1);   outb(0xA1, a2);
}

static void pit_init(uint32_t hz) {
    uint32_t div = 1193182 / hz;
    if (div == 0) div = 1;
    outb(0x43, 0x36);
    outb(0x40, (uint8_t)(div & 0xFF));
    outb(0x40, (uint8_t)((div >> 8) & 0xFF));
}

void pic_init(void) {
    pic_remap();
    /* mask all, then unmask IRQ0 (timer) and IRQ1 (keyboard, optional) */
    outb(0x21, 0xFE);
    outb(0xA1, 0xFF);
    pit_init(100);
    serial_write("[cpu] pic/pit initialized (100Hz)\n");
}

void isr_dispatch(struct registers *r) {
    if (r->vector == 3) {
        serial_write("[exc] #BP breakpoint at "); serial_write_hex64(r->rip); serial_write("\n");
        return;
    }
    if (r->vector == 14) {
        if (r->error_code & 4) {
            /* User-mode page fault: kill the process, don't panic kernel. */
            serial_write("\n[FAULT] user #PF rip=");
            serial_write_hex64(r->rip);
            serial_write(" cr2=");
            { uint64_t cr2; __asm__ volatile("mov %%cr2,%0":"=r"(cr2)); serial_write_hex64(cr2); }
            serial_write(" err="); serial_write_hex64(r->error_code);
            serial_write("\n");
            extern void sched_exit_current_with_code(int code);
            sched_exit_current_with_code(139);
            return;
        }
        serial_write("\n[FAULT] #PF Page Fault\n");
        dump_registers(r);
        panic("Unhandled page fault", r->error_code);
    }
    if (r->vector < 32) {
        serial_write("\n[FAULT] ");
        serial_write(exc_name(r->vector));
        serial_write("\n");
        dump_registers(r);
        panic("Unhandled CPU exception", r->vector);
    }

    if (r->vector >= 32 && r->vector < 48) {
        uint8_t irq = (uint8_t)(r->vector - 32);
        if (irq == 0) {
            g_timer_ticks++;
            kms_vblank_tick();
            sched_on_timer_tick();
        }
        if (g_timer_source_apic || g_acpi.ioapic_count > 0) lapic_eoi();
        else pic_eoi(irq);
        return;
    }

    serial_write("[irq] vector="); serial_write_dec64(r->vector); serial_write("\n");
}

void idt_init(void) {
    for (int i = 0; i < 256; i++) idt_set_gate(i, 0, 0, 0);
    for (int i = 0; i < 256; i++) {
        uint8_t ist = 0;
        if (i == 8) ist = 1;  /* #DF uses IST1 */
        if (i == 14) ist = 2; /* #PF uses IST2 */
        idt_set_gate(i, (uint64_t)isr_stub_table[i], ist, 0x8E);
    }
    idtp.limit = sizeof(idt) - 1;
    idtp.base = (uint64_t)&idt;
    __asm__ volatile("lidt %0" : : "m"(idtp));
    serial_write("[cpu] idt loaded\n");
}
