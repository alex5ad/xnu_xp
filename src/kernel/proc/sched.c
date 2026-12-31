#include <kernel/proc.h>
#include <kernel/heap.h>
#include <kernel/serial.h>
#include <kernel/panic.h>
#include <kernel/spinlock.h>
#include <kernel/vmm.h>
#include <kernel/fs.h>
#include <kernel/smp.h>
#include <kernel/lapic.h>
#include "../arch/x86_64/cpu.h"

extern void context_switch(uint64_t *old_rsp, uint64_t new_rsp);
extern void user_task_trampoline(void);
extern volatile uint64_t g_timer_ticks;
extern uint64_t boot_stack_bottom[];
extern uint64_t boot_stack_top[];
extern uint64_t syscall_kernel_rsp;
extern void *memset(void *dst, int c, size_t n);

static struct task tasks[MAX_TASKS];
static struct task *per_cpu_current[MAX_CPUS];
static struct task *idle_task;
static spinlock_t sched_lock = SPINLOCK_INIT;
static int next_id = 2; /* 1 reserved for init */

static inline int smp_cpu_index(void) {
    uint32_t apic = lapic_id();
    for (int i = 0; i < MAX_CPUS; i++) {
        if (g_cpus[i].apic_id == apic && g_cpus[i].online) return i;
    }
    return 0;
}

#define current_task (per_cpu_current[smp_cpu_index()])

static inline void wrmsr_fs_base(uint64_t v) {
    uint32_t lo = (uint32_t)v, hi = (uint32_t)(v >> 32);
    __asm__ volatile("wrmsr" :: "a"(lo), "d"(hi), "c"(0xC0000100u));
}

static inline void restore_flags(uint64_t flags) {
    __asm__ volatile("push %0; popfq" :: "r"(flags) : "memory", "cc");
}

static struct task *pick_next(void) {
    int start = 0;
    if (current_task) start = current_task->id % MAX_TASKS;
    for (int i = 1; i <= MAX_TASKS; i++) {
        int idx = (start + i) % MAX_TASKS;
        if (tasks[idx].state == TASK_RUNNABLE) return &tasks[idx];
    }
    return idle_task;
}

/* wait4(pid) should switch directly to a runnable child instead of a
 * leftover demo task; otherwise the waiter can appear hung. */
static struct task *pick_runnable_pid(int pid) {
    if (pid <= 0) return NULL;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_RUNNABLE && tasks[i].id == pid) return &tasks[i];
    }
    return NULL;
}

static void kernel_task_entry(void) {
    void (*entry)(void *);
    void *arg;
    __asm__ volatile("mov %%r12, %0" : "=r"(entry));
    __asm__ volatile("mov %%r13, %0" : "=r"(arg));
    entry(arg);
    sched_exit_current();
}

struct task *task_create_kernel(const char *name, void (*entry)(void *), void *arg) {
    struct task *t = NULL;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_UNUSED) { t = &tasks[i]; break; }
    }
    if (!t) return NULL;

    uint8_t *stack = (uint8_t *)kmalloc(KSTACK_SIZE);
    if (!stack) return NULL;
    memset(stack, 0, KSTACK_SIZE);

    memset(t, 0, sizeof(*t));
    t->id = next_id++;
    t->state = TASK_RUNNABLE;
    t->kernel_stack_base = (uint64_t *)stack;
    t->kernel_stack_top = (uint64_t)stack + KSTACK_SIZE;
    t->irq_flags = 0x202; /* IF set, IOPL=0 */
    t->on_cpu = -1;
    for (size_t i = 0; i < sizeof(t->name) - 1 && name[i]; i++)
        t->name[i] = name[i];

    /* context_switch pops r15,r14,r13,r12,rbx,rbp then rets into rip. */
    uint64_t *sp = (uint64_t *)(stack + KSTACK_SIZE);
    *(--sp) = (uint64_t)kernel_task_entry;
    *(--sp) = 0;                    /* rbp */
    *(--sp) = 0;                    /* rbx */
    *(--sp) = (uint64_t)entry;      /* r12 */
    *(--sp) = (uint64_t)arg;        /* r13 */
    *(--sp) = 0;                    /* r14 */
    *(--sp) = 0;                    /* r15 */
    t->rsp = (uint64_t)sp;
    return t;
}

struct task *task_create_user(const char *name, uint64_t entry, uint64_t user_stack,
                              uint64_t cr3) {
    struct task *t = task_create_kernel(name, (void (*)(void *))0, NULL);
    if (!t) return NULL;

    vfs_task_init(t); /* M3: stdin/stdout/stderr console fds, cwd=/ */
    t->cr3 = cr3;
    t->user_rip = entry;
    t->user_rsp = user_stack;
    t->user_rax = 0;
    t->user_stack_top = user_stack;

    /* context_switch pops r15,r14,r13,r12,rbx,rbp then rets into rip.
     * user_task_trampoline expects r12=entry, r13=user RSP, r14=user CR3,
     * rbx=initial user RAX. */
    uint64_t *sp = (uint64_t *)t->kernel_stack_top;
    *(--sp) = (uint64_t)user_task_trampoline;
    *(--sp) = 0;                    /* rbp */
    *(--sp) = 0;                    /* rbx: user RAX */
    *(--sp) = entry;                /* r12 */
    *(--sp) = user_stack;           /* r13 */
    *(--sp) = cr3;                  /* r14 */
    *(--sp) = 0;                    /* r15 */
    t->rsp = (uint64_t)sp;
    t->state = TASK_RUNNABLE;
    return t;
}

static void idle_fn(void *arg) {
    (void)arg;
    for (;;) {
        __asm__ volatile("sti; hlt");
        sched_yield();
    }
}

void sched_init(void) {
    for (int i = 0; i < MAX_TASKS; i++) {
        tasks[i].state = TASK_UNUSED;
        tasks[i].id = i;
    }
    idle_task = task_create_kernel("idle", idle_fn, NULL);
    if (!idle_task) panic("sched: no idle task", 0);

    /* The bootstrap context runs on the static boot stack. Adopt it as the
     * idle task stack so the first switch can save a valid RSP. */
    uint64_t rsp;
    __asm__ volatile("mov %%rsp, %0" : "=r"(rsp));
    idle_task->kernel_stack_base = (uint64_t *)boot_stack_bottom;
    idle_task->kernel_stack_top = (uint64_t)boot_stack_top;
    idle_task->rsp = rsp;
    idle_task->irq_flags = 0x202;
    idle_task->state = TASK_RUNNING;
    current_task = idle_task;
    cpu_set_rsp0((uint64_t)boot_stack_top);
    serial_write("[sched] initialized (round-robin, 100Hz preempt)\n");
}

/* AP entry: initialize per-CPU scheduler state using the AP's own stack,
 * then enter the scheduler loop. */
void sched_init_ap(uint64_t stack_top) {
    struct task *t = task_create_kernel("idle", idle_fn, NULL);
    if (!t) {
        for (;;) __asm__ volatile("cli; hlt");
    }
    t->kernel_stack_base = (uint64_t *)(stack_top - KSTACK_SIZE);
    t->kernel_stack_top = stack_top;
    t->rsp = stack_top;
    t->irq_flags = 0x202;
    t->state = TASK_RUNNING;
    current_task = t;
    cpu_set_rsp0(stack_top);
    serial_write("[sched] AP initialized\n");
}

void sched_add(struct task *t) { (void)t; /* tasks are runnable at creation */ }
void sched_start(void) { }

struct task *sched_current(void) { return current_task; }

static void switch_to(struct task *prev, struct task *next, uint64_t flags) {
    if (prev->state == TASK_RUNNING) prev->state = TASK_RUNNABLE;
    prev->irq_flags = flags;
    next->state = TASK_RUNNING;
    next->slice_start = g_timer_ticks;
    g_need_resched = 0;
    next->on_cpu = 0; /* M1/M2: scheduler is BSP-local */
    current_task = next;
    wrmsr_fs_base(next->fs_base); /* per-task TLS base (musl) */
    cpu_set_rsp0(next->kernel_stack_top);
    syscall_kernel_rsp = next->kernel_stack_top;

    uint64_t kernel_cr3 = (uint64_t)vmm_kernel_pml4() - HHDM_BASE;
    uint64_t prev_cr3 = prev->cr3 ? prev->cr3 : kernel_cr3;
    uint64_t next_cr3 = next->cr3 ? next->cr3 : kernel_cr3;
    if (prev_cr3 != next_cr3) wrcr3(next_cr3);

    /* Unlock without restoring the previous task's flags here: the next task
     * restores its own flags after context_switch returns in its context. */
    spin_unlock(&sched_lock);
    context_switch(&prev->rsp, next->rsp);
    restore_flags(current_task->irq_flags);
}

void sched_yield(void) {
    uint64_t flags = spin_lock_irqsave(&sched_lock);
    struct task *prev = current_task;
    if (!prev) { spin_unlock_irqrestore(&sched_lock, flags); return; }
    struct task *next = pick_next();
    if (!next || next == prev) {
        spin_unlock_irqrestore(&sched_lock, flags);
        return;
    }
    switch_to(prev, next, flags);
}

void sched_wake_task(struct task *t) {
    if (!t || t == idle_task) return;
    uint64_t flags = spin_lock_irqsave(&sched_lock);
    if (t->state == TASK_BLOCKED) {
        t->state = TASK_RUNNABLE;
        t->wake_tick = 0;
    }
    spin_unlock_irqrestore(&sched_lock, flags);
}

void sched_block_current(int wait_pid) {
    uint64_t flags = spin_lock_irqsave(&sched_lock);
    struct task *t = current_task;
    if (!t) { spin_unlock_irqrestore(&sched_lock, flags); return; }
    t->wait_pid = wait_pid;
    t->wake_tick = 0;
    t->state = TASK_BLOCKED;
    struct task *next = pick_runnable_pid(wait_pid);
    if (!next) next = pick_next();
    if (!next || next == t) next = idle_task;
    switch_to(t, next, flags);
}

static void exit_current(int code) {
    struct task *prev = current_task;
    /* Release IPC handles/page-grant mappings before taking sched_lock:
     * cleanup may wake IPC peers (which needs sched_lock) and unmap
     * grant pages.  It is a no-op for tasks that never used IPC. */
    if (prev) ipc_task_exit(prev);
    uint64_t flags = spin_lock_irqsave(&sched_lock);
    prev = current_task;
    if (!prev) { spin_unlock_irqrestore(&sched_lock, flags); return; }
    fdtab_close_all(prev); /* M3: closing wakes pipes, releases files */
    prev->exit_code = code;
    prev->state = TASK_ZOMBIE;

    struct task *parent = prev->parent;
    if (parent && parent->state == TASK_BLOCKED &&
        (parent->wait_pid == 0 || parent->wait_pid == -1 || parent->wait_pid == prev->id)) {
        parent->state = TASK_RUNNABLE;
        parent->wake_tick = 0;
    }
    if (parent) parent->sig.pending |= sigbit(SIGCHLD);

    struct task *next = pick_next();
    if (!next || next == prev) next = idle_task;
    switch_to(prev, next, flags);
    /* never returns */
}

void sched_exit_current(void) { exit_current(0); }
void sched_exit_current_with_code(int code) { exit_current(code); }

volatile int g_need_resched = 0;

void sched_on_timer_tick(void) {
    g_need_resched = 1;
    uint64_t flags = spin_lock_irqsave(&sched_lock);
    uint64_t now = g_timer_ticks;
    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *t = &tasks[i];
        if (t->state == TASK_BLOCKED && t->wake_tick != 0 && now >= t->wake_tick) {
            t->state = TASK_RUNNABLE;
            t->wake_tick = 0;
        }
    }
    spin_unlock_irqrestore(&sched_lock, flags);
    timerfd_tick_check();
    /* No context_switch() from IRQ context: the ISR frame is not switch-owned yet. */
}

void sched_tick(void) { sched_on_timer_tick(); }

void sched_sleep_ticks(uint64_t ticks) {
    uint64_t flags = spin_lock_irqsave(&sched_lock);
    struct task *t = current_task;
    if (!t) { spin_unlock_irqrestore(&sched_lock, flags); return; }
    t->wake_tick = g_timer_ticks + ticks;
    t->state = TASK_BLOCKED;
    spin_unlock_irqrestore(&sched_lock, flags);
    sched_yield();
}
