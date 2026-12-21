#include <kernel/acpi.h>
#include <kernel/lapic.h>
#include <kernel/serial.h>
#include <kernel/panic.h>

#define IA32_APIC_BASE_MSR 0x1B
#define LAPIC_ENABLE (1u << 8)
#define LAPIC_SPURIOUS 0xF0
#define LAPIC_EOI 0xB0
#define LAPIC_ID 0x20
#define LAPIC_ICR_LOW 0x300
#define LAPIC_ICR_HIGH 0x310
#define LAPIC_LVT_TIMER 0x320
#define LAPIC_TIMER_INITCNT 0x380
#define LAPIC_TIMER_CURCNT 0x390
#define LAPIC_TIMER_DIV 0x3E0

extern volatile uint64_t g_timer_ticks;
int g_timer_source_apic = 0;

static volatile uint32_t *lapic;
static uint64_t lapic_base;

static inline void mmio_write(uint32_t reg, uint32_t val) {
    lapic[reg / 4] = val;
    (void)lapic[reg / 4];
}
static inline uint32_t mmio_read(uint32_t reg) { return lapic[reg / 4]; }

static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}
static inline void wrmsr(uint32_t msr, uint64_t v) {
    uint32_t lo = (uint32_t)v, hi = (uint32_t)(v >> 32);
    __asm__ volatile("wrmsr" :: "a"(lo), "d"(hi), "c"(msr));
}

void lapic_init(void) {
    if (g_acpi.lapic_addr == 0) {
        serial_write("[lapic] no LAPIC address\n");
        return;
    }
    lapic_base = HHDM_BASE + g_acpi.lapic_addr;
    lapic = (volatile uint32_t *)lapic_base;

    uint64_t base = rdmsr(IA32_APIC_BASE_MSR);
    base |= LAPIC_ENABLE;
    wrmsr(IA32_APIC_BASE_MSR, base);

    mmio_write(LAPIC_SPURIOUS, 0x1FF); /* enable + spurious vector 0xFF */
    mmio_write(LAPIC_EOI, 0);
    serial_write("[lapic] enabled id=");
    serial_write_dec64(mmio_read(LAPIC_ID) >> 24);
    serial_write("\n");
}

void lapic_eoi(void) { if (lapic) mmio_write(LAPIC_EOI, 0); }

uint32_t lapic_id(void) {
    if (!lapic) return 0;
    return mmio_read(LAPIC_ID) >> 24;
}

void lapic_send_init(uint8_t apic_id) {
    mmio_write(LAPIC_ICR_HIGH, (uint32_t)apic_id << 24);
    mmio_write(LAPIC_ICR_LOW, 0x00004500); /* INIT, assert */
}

void lapic_send_sipi(uint8_t apic_id, uint8_t vector) {
    mmio_write(LAPIC_ICR_HIGH, (uint32_t)apic_id << 24);
    mmio_write(LAPIC_ICR_LOW, 0x00004600 | vector); /* SIPI */
}

/*
 * Calibrate the local APIC timer against the 100Hz PIT/IOAPIC tick, then
 * switch to a 10ms periodic LAPIC timer. Caller must have interrupts enabled
 * so g_timer_ticks advances during calibration.
 */
void lapic_timer_init(uint8_t vector) {
    if (!lapic) {
        serial_write("[lapic] timer skipped (no LAPIC)\n");
        return;
    }

    mmio_write(LAPIC_LVT_TIMER, 0x00010000); /* mask */
    mmio_write(LAPIC_TIMER_DIV, 0x3);         /* divide by 16 */
    mmio_write(LAPIC_TIMER_INITCNT, 0xFFFFFFFFu);

    uint64_t start = g_timer_ticks;
    while (g_timer_ticks - start < 1) __asm__ volatile("pause");

    uint32_t remaining = mmio_read(LAPIC_TIMER_CURCNT);
    uint32_t ticks_per_10ms = 0xFFFFFFFFu - remaining;
    if (ticks_per_10ms == 0) ticks_per_10ms = 1;

    mmio_write(LAPIC_LVT_TIMER, (uint32_t)vector | 0x00020000u); /* periodic */
    mmio_write(LAPIC_TIMER_INITCNT, ticks_per_10ms);
    g_timer_source_apic = 1;

    serial_write("[lapic] timer calibrated: ");
    serial_write_dec64(ticks_per_10ms);
    serial_write(" counts/10ms, vector=");
    serial_write_dec64(vector);
    serial_write("\n");
}
