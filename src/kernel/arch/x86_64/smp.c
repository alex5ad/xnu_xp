#include <kernel/acpi.h>
#include <kernel/smp.h>
#include <kernel/lapic.h>
#include <kernel/serial.h>
#include <kernel/panic.h>
#include <kernel/heap.h>
#include <kernel/proc.h>

extern volatile uint64_t g_timer_ticks;
extern void *memcpy(void *dst, const void *src, size_t n);
extern void *cpu_gdtp_virt(void);

extern uint8_t __ap_trampoline_start[];
extern uint8_t __ap_trampoline_end[];
extern uint8_t __ap_gdtp_slot[];
extern uint8_t __ap_cr3_slot[];
extern uint8_t __ap_stack_slot[];
extern uint8_t __ap_entry_slot[];

#define AP_TRAMPOLINE_PHYS 0x8000ULL
#define AP_GDT_PHYS 0x9000ULL
#define AP_TRAMPOLINE_VECTOR 0x08
#define AP_BOOT_STACK_TOP 0x7000ULL

struct cpu g_cpus[MAX_CPUS];
static volatile uint32_t ap_online_count;
static volatile uint32_t ap_next_index = 1;

static uint64_t trampoline_size(void) {
    return (uint64_t)__ap_trampoline_end - (uint64_t)__ap_trampoline_start;
}

static void delay_ticks(uint64_t ticks) {
    uint64_t start = g_timer_ticks;
    while (g_timer_ticks - start < ticks) __asm__ volatile("pause");
}

/* Entered from the trampoline in 64-bit mode with the kernel PML4 active. */
void ap_entry_c(void) {
    uint32_t idx = __atomic_fetch_add(&ap_next_index, 1, __ATOMIC_SEQ_CST);
    if (idx >= MAX_CPUS) idx = MAX_CPUS - 1;
    uint32_t id = lapic_id();

    g_cpus[idx].index = idx;
    g_cpus[idx].apic_id = id;
    g_cpus[idx].online = 1;
    __atomic_fetch_add(&ap_online_count, 1, __ATOMIC_SEQ_CST);

    serial_write("[smp] AP online slot=");
    serial_write_dec64(idx);
    serial_write(" apic=");
    serial_write_dec64(id);
    serial_write("\n");

    /* M1: APs are online and parked. Per-AP scheduler/local-timer participation
     * is staged for the SMP scheduling follow-up. */
    for (;;) __asm__ volatile("cli; hlt");
}

uint32_t smp_online_count(void) { return ap_online_count; }

void smp_mark_online(uint32_t apic_id, uint32_t fallback_index) {
    uint32_t idx = fallback_index;
    for (uint32_t i = 0; i < MAX_CPUS; i++) {
        if (g_cpus[i].apic_id == apic_id && g_cpus[i].online) { idx = i; break; }
    }
    g_cpus[idx].apic_id = apic_id;
    g_cpus[idx].online = 1;
}

static void patch_trampoline(uint8_t *dst, uint64_t pml4_phys) {
    struct gdtr_patch { uint16_t limit; uint64_t base; } __attribute__((packed));
    /* GDTR base must be a linear address. The kernel PML4 maps the higher
     * half, so use the virtual address; the AP accesses the GDT only after
     * paging is enabled. */
    struct gdtr_patch *gp = (struct gdtr_patch *)cpu_gdtp_virt();

    /* The AP loads GDTR with 16-bit operand size while still in real mode, so
     * it can only encode a 24-bit base. Copy the GDT below 1 MiB where the AP
     * trampoline's identity mapping makes linear == physical. */
    uint8_t *ap_gdt = (uint8_t *)(HHDM_BASE + AP_GDT_PHYS);
    memcpy(ap_gdt, (const void *)gp->base, (size_t)gp->limit + 1);

    uint64_t off = (uint64_t)__ap_gdtp_slot - (uint64_t)__ap_trampoline_start;
    *(uint16_t *)(dst + off) = gp->limit;
    *(uint64_t *)(dst + off + 2) = AP_GDT_PHYS;

    off = (uint64_t)__ap_cr3_slot - (uint64_t)__ap_trampoline_start;
    *(uint64_t *)(dst + off) = pml4_phys;

    off = (uint64_t)__ap_entry_slot - (uint64_t)__ap_trampoline_start;
    *(uint64_t *)(dst + off) = (uint64_t)ap_entry_c;
}

void smp_init(uint64_t kphys, uint64_t kvirt, uint64_t pml4_phys) {
    uint32_t bsp = lapic_id();
    for (uint32_t i = 0; i < MAX_CPUS; i++) {
        g_cpus[i].index = i;
        g_cpus[i].apic_id = 0;
        g_cpus[i].online = 0;
        g_cpus[i].idle_rsp0 = 0;
    }
    g_cpus[0].apic_id = bsp;
    g_cpus[0].online = 1;
    for (uint32_t i = 0; i < g_acpi.cpu_count; i++) {
        if (g_acpi.cpus[i].apic_id == bsp) {
            g_acpi.cpus[i].bsp = 1;
            g_acpi.cpus[i].online = 1;
            g_acpi.bsp_index = i;
        }
    }

    serial_write("[smp] bsp apic=");
    serial_write_dec64(bsp);
    serial_write(" cpus=");
    serial_write_dec64(g_acpi.cpu_count);
    serial_write("\n");

    if (g_acpi.cpu_count <= 1) {
        serial_write("[smp] single CPU\n");
        return;
    }

    uint64_t size = trampoline_size();
    if (size == 0 || size > PAGE_SIZE) panic("smp: bad trampoline size", size);

    uint64_t src = HHDM_BASE + kphys + ((uint64_t)__ap_trampoline_start - kvirt);
    uint8_t *dst = (uint8_t *)(HHDM_BASE + AP_TRAMPOLINE_PHYS);
    memcpy(dst, (const void *)src, (size_t)size);
    patch_trampoline(dst, pml4_phys);
    serial_write("[smp] trampoline copied to ");
    serial_write_hex64(AP_TRAMPOLINE_PHYS);
    serial_write("\n");

    uint32_t expected = 0;
    for (uint32_t i = 0; i < g_acpi.cpu_count; i++) {
        if (!g_acpi.cpus[i].present || g_acpi.cpus[i].apic_id == bsp) continue;
        uint8_t apic = g_acpi.cpus[i].apic_id;
        uint8_t *stack = (uint8_t *)kmalloc(KSTACK_SIZE);
        if (!stack) panic("smp: AP stack allocation failed", apic);
        for (size_t j = 0; j < KSTACK_SIZE; j += 8) ((uint64_t *)(stack))[j / 8] = 0;

        uint64_t off = (uint64_t)__ap_stack_slot - (uint64_t)__ap_trampoline_start;
        *(uint64_t *)(dst + off) = (uint64_t)stack + KSTACK_SIZE;

        expected++;
        uint32_t count_before = ap_online_count;
        serial_write("[smp] start apic="); serial_write_dec64(apic);
        serial_write(" tick="); serial_write_dec64(g_timer_ticks); serial_write("\n");
        lapic_send_init(apic);
        delay_ticks(10);
        serial_write("[smp] init done tick="); serial_write_dec64(g_timer_ticks); serial_write("\n");
        lapic_send_sipi(apic, AP_TRAMPOLINE_VECTOR);
        delay_ticks(1);
        lapic_send_sipi(apic, AP_TRAMPOLINE_VECTOR);
        serial_write("[smp] sipi sent tick="); serial_write_dec64(g_timer_ticks); serial_write("\n");

        uint64_t deadline = g_timer_ticks + 100;
        while (ap_online_count == count_before && g_timer_ticks < deadline)
            __asm__ volatile("pause");

        if (ap_online_count == count_before)
            serial_write("[smp] AP did not come online (timeout)\n");
    }

    serial_write("[smp] online=");
    serial_write_dec64(ap_online_count + 1);
    serial_write("/");
    serial_write_dec64(expected + 1);
    serial_write("\n");
}
