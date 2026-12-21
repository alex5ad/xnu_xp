#include <kernel/acpi.h>
#include <kernel/ioapic.h>
#include <kernel/serial.h>
#include <stdint.h>

#define IOREGSEL 0x00
#define IOWIN    0x10
#define IOAPIC_REDTBL 0x10

static volatile uint32_t *ioapic_base_ptr;

static void ioapic_write(uint8_t reg, uint32_t val) {
    volatile uint32_t *regs = ioapic_base_ptr;
    regs[IOREGSEL/4] = reg;
    regs[IOWIN/4] = val;
}
static uint32_t ioapic_read(uint8_t reg) {
    volatile uint32_t *regs = ioapic_base_ptr;
    regs[IOREGSEL/4] = reg;
    return regs[IOWIN/4];
}

void ioapic_init(void) {
    if (g_acpi.ioapic_count == 0) { serial_write("[ioapic] none\n"); return; }
    ioapic_base_ptr = (volatile uint32_t *)(HHDM_BASE + g_acpi.ioapics[0].addr);
    uint32_t ver = ioapic_read(1);
    uint32_t max_redir = ((ver >> 16) & 0xFF);
    g_acpi.ioapics[0].gsi_count = max_redir + 1;
    serial_write("[ioapic] id="); serial_write_dec64(g_acpi.ioapics[0].id);
    serial_write(" gsi_count="); serial_write_dec64(g_acpi.ioapics[0].gsi_count); serial_write("\n");

    /* mask all */
    for (uint32_t i = 0; i < g_acpi.ioapics[0].gsi_count; i++) {
        ioapic_write(IOAPIC_REDTBL + i*2, 0x00010000 | (0x20 + i)); /* masked */
        ioapic_write(IOAPIC_REDTBL + i*2 + 1, 0);
    }
}

static uint32_t irq_to_gsi(uint8_t irq, uint16_t *flags_out) {
    uint32_t gsi = irq;
    uint16_t flags = 0;
    for (uint32_t i=0;i<g_acpi.iso_count;i++) {
        if (g_acpi.isos[i].present && g_acpi.isos[i].source == irq) {
            gsi = g_acpi.isos[i].gsi;
            flags = g_acpi.isos[i].flags;
            break;
        }
    }
    if (flags_out) *flags_out = flags;
    return gsi;
}

void ioapic_unmask_irq(uint8_t irq, uint8_t vector, uint8_t lapic_id) {
    uint16_t flags = 0;
    uint32_t gsi = irq_to_gsi(irq, &flags);
    uint32_t low = vector;
    uint8_t pol = flags & 3;
    uint8_t trig = (flags >> 2) & 3;
    if (pol == 3) low |= (1u << 13);  /* active low */
    if (trig == 3) low |= (1u << 15); /* level triggered */
    ioapic_write(IOAPIC_REDTBL + gsi*2, low);
    ioapic_write(IOAPIC_REDTBL + gsi*2 + 1, (uint32_t)lapic_id << 24);
    serial_write("[ioapic] unmasked irq "); serial_write_dec64(irq);
    serial_write(" -> gsi "); serial_write_dec64(gsi);
    serial_write(" vec "); serial_write_dec64(vector); serial_write("\n");
}

void ioapic_mask_irq(uint8_t irq) {
    uint32_t gsi = irq_to_gsi(irq, NULL);
    uint32_t low = ioapic_read(IOAPIC_REDTBL + gsi*2);
    ioapic_write(IOAPIC_REDTBL + gsi*2, low | 0x00010000u);
}
