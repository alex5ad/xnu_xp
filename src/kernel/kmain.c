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
#include <kernel/initramfs.h>
#include <kernel/fs.h>
#include <kernel/kms.h>
#include <kernel/ipc.h>

void cpu_init(void);
int net_init(void);
void idt_init(void);
void pic_init(void);
void smp_init(uint64_t kernel_phys, uint64_t kernel_virt, uint64_t kernel_pml4_phys);
void syscall_init(void);
void cpu_set_rsp0(uint64_t rsp0);
extern volatile uint64_t g_timer_ticks;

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

static void start_user_init(void) {
    const uint8_t *image = NULL;
    size_t size = 0;
    if (!initramfs_lookup("/init", &image, &size)) return; /* M1-only kernel */

    struct elf_image img;
    if (elf_load_user(image, size, &img) != 0)
        panic("failed to load embedded /init", 0);

    struct task *init = task_create_user("init", img.entry, img.user_stack_top,
                                         img.pml4_phys);
    if (!init) panic("failed to create /init task", 0);
    init->id = 1; /* conventional init PID */
    init->brk_start = img.brk_start;
    init->brk = img.brk_start;
    init->brk_limit = img.brk_start + 4ULL * 1024 * 1024;
    init->user_stack_top = img.user_stack_top;

    serial_write("[boot] queued /init pid=");
    serial_write_dec64(init->id);
    serial_write("\n");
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
    ipc_init(); /* hybrid phase 2: endpoints, handles, page grants */
    vfs_init(); /* M3: mount initramfs/, devfs/dev, procfs/proc, ramfs/tmp */

    /* Framebuffer (GOP) */
    if (bi->framebuffer.base && bi->framebuffer.size) {
        extern void devfs_set_framebuffer(uint64_t base, uint64_t size, uint32_t width, uint32_t height, uint32_t stride, uint32_t bpp);
        extern void fbcon_init(uint64_t base_phys, uint64_t size, uint32_t width, uint32_t height, uint32_t stride, uint32_t bpp);
        extern void fbcon_draw_logo(void);
        devfs_set_framebuffer(bi->framebuffer.base, bi->framebuffer.size,
                              bi->framebuffer.width, bi->framebuffer.height,
                              bi->framebuffer.stride, bi->framebuffer.bpp);
        fbcon_init(bi->framebuffer.base, bi->framebuffer.size,
                   bi->framebuffer.width, bi->framebuffer.height,
                   bi->framebuffer.stride, bi->framebuffer.bpp);
        fbcon_draw_logo();
        kms_init();
        serial_write("[fb] GOP framebuffer registered\n");
        klogf_u64("[fb] base=", bi->framebuffer.base);
        klogf_u64("[fb] size=", bi->framebuffer.size);
        klogf_u64("[fb] width=", bi->framebuffer.width);
        klogf_u64("[fb] height=", bi->framebuffer.height);
    } else {
        serial_write("[fb] no framebuffer from bootloader\n");
    }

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

    /* Network stack (M4): virtio-net + lwIP TCP/IP. */
    net_init();

    start_user_init(); /* no-op unless an embedded /init image was linked in */
    sched_yield();     /* run the queued /init task before the idle halt */

    serial_write("[boot] M1 core kernel alive. Halting.\n");
    for (;;) {
        __asm__ volatile("sti; hlt");
        sched_yield();
    }
}
