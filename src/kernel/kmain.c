#include <kernel/bootinfo.h>
#include <kernel/serial.h>
#include <kernel/panic.h>
#include <kernel/pmm.h>
#include <kernel/vmm.h>
#include <kernel/heap.h>
#include <kernel/acpi.h>
#include <kernel/lapic.h>
#include <kernel/ioapic.h>
#include <kernel/smp.h>
#include <kernel/proc.h>
#include <kernel/mutex.h>
#include <kernel/slab.h>
#include <kernel/elf.h>
#include <kernel/usermode.h>

void cpu_init(void);
void idt_init(void);
void pic_init(void);
void smp_init(uint64_t kernel_phys, uint64_t kernel_virt, uint64_t kernel_pml4_phys);
void syscall_init(void);
void cpu_set_rsp0(uint64_t rsp0);
extern volatile uint64_t g_timer_ticks;
extern uint64_t syscall_kernel_rsp;

static void validate_bootinfo(struct bootinfo *bi) {
    if (bi == NULL) panic("bootinfo is NULL", 0);
    if (bi->magic != BOOTINFO_MAGIC) panic("bootinfo bad magic", bi->magic);
    if (bi->hhdm_offset != HHDM_BASE) panic("unexpected HHDM offset", bi->hhdm_offset);
}

static volatile uint32_t task_a_runs;
static volatile uint32_t task_b_runs;

static void task_a(void *arg) {
    (void)arg;
    for (;;) {
        __atomic_fetch_add(&task_a_runs, 1, __ATOMIC_RELAXED);
        sched_sleep_ticks(2);
    }
}

static void task_b(void *arg) {
    (void)arg;
    for (;;) {
        __atomic_fetch_add(&task_b_runs, 1, __ATOMIC_RELAXED);
        sched_sleep_ticks(3);
    }
}

/* objcopy symbol names depend on the input path; accept both common forms. */
extern const uint8_t _binary_build_user_init_elf_start[] __attribute__((weak));
extern const uint8_t _binary_build_user_init_elf_end[] __attribute__((weak));
extern const uint8_t _binary____build_user_init_elf_start[] __attribute__((weak));
extern const uint8_t _binary____build_user_init_elf_end[] __attribute__((weak));

static void start_user_init(void) {
    const uint8_t *start = NULL;
    const uint8_t *end = NULL;

    if (_binary_build_user_init_elf_start && _binary_build_user_init_elf_end) {
        start = _binary_build_user_init_elf_start;
        end = _binary_build_user_init_elf_end;
    } else if (_binary____build_user_init_elf_start && _binary____build_user_init_elf_end) {
        start = _binary____build_user_init_elf_start;
        end = _binary____build_user_init_elf_end;
    }
    if (!start || !end || end <= start) return; /* no embedded init by default */

    struct elf_image img;
    if (elf_load_user(start, (size_t)(end - start), &img) != 0)
        panic("failed to load embedded /init", 0);

    void *kstack = kmalloc(KSTACK_SIZE);
    if (!kstack) panic("failed to allocate init kernel stack", 0);
    uint64_t kstack_top = (uint64_t)kstack + KSTACK_SIZE;
    syscall_kernel_rsp = kstack_top;
    cpu_set_rsp0(kstack_top);

    struct task *cur = sched_current();
    if (cur) cur->cr3 = img.pml4_phys;

    serial_write("[boot] entering usermode /init\n");
    __asm__ volatile("mov %0, %%cr3" :: "r"(img.pml4_phys) : "memory");
    enter_usermode(img.entry, img.user_stack_top);
}

void kmain(struct bootinfo *bi) {
    serial_init();
    serial_write("\n[boot] kernel entered\n");

    validate_bootinfo(bi);
    serial_write("[boot] bootinfo ok\n");
    klogf_u64("[boot] kernel_phys=", bi->kernel_phys_base);
    klogf_u64("[boot] kernel_virt=", bi->kernel_virt_base);
    klogf_u64("[boot] kernel_size=", bi->kernel_size);
    klogf_u64("[boot] mmap_entries=", bi->mmap_entries);
    klogf_u64("[boot] rsdp=", bi->rsdp);

    cpu_init();
    idt_init();
    pmm_init(bi);
    vmm_init(bi);
    heap_init();

    /* ACPI / interrupt controllers */
    if (acpi_init(bi) == 0) {
        lapic_init();
        ioapic_init();
        if (g_acpi.ioapic_count > 0) {
            ioapic_unmask_irq(0, 32, (uint8_t)lapic_id());
            __asm__ volatile("mov $0xFF, %al; outb %al, $0x21; outb %al, $0xA1");
            serial_write("[irq] PIC masked; PIT IRQ0 via IOAPIC\n");
        } else {
            pic_init();
        }
    } else {
        pic_init();
    }

    syscall_init();     /* M2: Linux syscall entry (SCE/LSTAR) */
    sched_init();

    /* Controlled breakpoint: the #BP handler returns. */
    serial_write("[test] triggering int3 breakpoint...\n");
    __asm__ volatile("int3");
    serial_write("[test] int3 returned (ok)\n");

    /* W^X layout and HHDM probe. */
    extern char __text_start[], __rodata_start[];
    serial_write("[test] text_va="); serial_write_hex64((uint64_t)__text_start);
    serial_write(" ro_va="); serial_write_hex64((uint64_t)__rodata_start); serial_write("\n");
    volatile uint64_t *probe = (volatile uint64_t *)(HHDM_BASE + 0x1000);
    serial_write("[test] probe read ok: "); serial_write_hex64(*probe); serial_write("\n");

    /* Heap smoke. */
    void *a = kmalloc(64), *b = kmalloc(4096), *c = kzalloc(128);
    serial_write("[test] heap a="); serial_write_hex64((uint64_t)a);
    serial_write(" b="); serial_write_hex64((uint64_t)b);
    serial_write(" c="); serial_write_hex64((uint64_t)c); serial_write("\n");
    if (!a || !b || !c) panic("heap smoke failed", 0);
    kfree(b); kfree(a); kfree(c);
    heap_dump();

    /* Slab cache smoke. */
    struct kmem_cache *cache = kmem_cache_create("m1-test", 48);
    if (!cache) panic("slab cache create failed", 0);
    void *o1 = kmem_cache_alloc(cache), *o2 = kmem_cache_alloc(cache);
    if (!o1 || !o2) panic("slab cache alloc failed", 0);
    kmem_cache_free(cache, o1);
    void *o3 = kmem_cache_alloc(cache);
    if (o3 != o1) panic("slab free-list mismatch", 0);
    kmem_cache_free(cache, o2);
    kmem_cache_free(cache, o3);
    serial_write("[test] slab cache ok (reuse verified)\n");

    /* Enable interrupts, calibrate/switch to the LAPIC timer, bring APs up. */
    __asm__ volatile("sti");
    lapic_timer_init(32);
    if (g_acpi.ioapic_count > 0) {
        ioapic_mask_irq(0); /* PIT no longer the tick source */
    } else {
        __asm__ volatile("mov $0xFF, %al; outb %al, $0x21");
    }
    uint64_t pml4_phys = (uint64_t)vmm_kernel_pml4() - HHDM_BASE;
    smp_init(bi->kernel_phys_base, bi->kernel_virt_base, pml4_phys);

    /* Cooperative scheduler smoke: IRQ wakes sleepers; switches happen at yield points. */
    if (!task_create_kernel("task-a", task_a, NULL) ||
        !task_create_kernel("task-b", task_b, NULL))
        panic("task creation failed", 0);

    __asm__ volatile("sti");
    uint64_t start = g_timer_ticks;
    while (g_timer_ticks - start < 50) {
        sched_yield();
        __asm__ volatile("sti; hlt");
    }
    __asm__ volatile("cli");

    serial_write("[test] scheduler task-a runs=");
    serial_write_dec64(task_a_runs);
    serial_write(" task-b runs=");
    serial_write_dec64(task_b_runs);
    serial_write(" ticks=");
    serial_write_dec64(g_timer_ticks - start);
    serial_write("\n");
    if (task_a_runs == 0 || task_b_runs == 0) panic("scheduler smoke failed", 0);

    /* Blocking primitive smoke; no contention, so this only checks the path. */
    static mutex_t test_mutex = MUTEX_INIT;
    static rwlock_t test_rwlock = RWLOCK_INIT;
    mutex_init(&test_mutex); mutex_lock(&test_mutex); mutex_unlock(&test_mutex);
    rwlock_init(&test_rwlock);
    rwlock_rdlock(&test_rwlock); rwlock_rdunlock(&test_rwlock);
    rwlock_wrlock(&test_rwlock); rwlock_wrunlock(&test_rwlock);
    serial_write("[test] mutex/rwlock paths ok\n");

    start_user_init(); /* no-op unless an embedded /init ELF was linked in */

    serial_write("[boot] M1 core kernel alive. Halting.\n");
    for (;;) { __asm__ volatile("cli; hlt"); }
}
