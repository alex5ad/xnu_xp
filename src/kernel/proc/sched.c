#include <kernel/proc.h>
#include <kernel/heap.h>
#include <kernel/serial.h>
#include <kernel/panic.h>
#include <kernel/spinlock.h>
#include <kernel/vmm.h>
#include "../arch/x86_64/cpu.h"

extern void context_switch(uint64_t *old_rsp, uint64_t new_rsp);
extern void user_task_trampoline(void);
extern volatile uint64_t g_timer_ticks;
extern uint64_t boot_stack_bottom[];
extern uint64_t boot_stack_top[];
extern uint64_t syscall_kernel_rsp;

static struct task tasks[MAX_TASKS];
static struct task *current_task;
static struct task *idle_task;
static spinlock_t sched_lock = SPINLOCK_INIT;
static int next_id = 1;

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
    for (size_t i = 0; i < KSTACK_SIZE; i += 8) ((uint64_t *)stack)[i / 8] = 0;

    t->id = next_id++;
    t->state = TASK_RUNNABLE;
    t->kernel_stack_base = (uint64_t *)stack;
    t->kernel_stack_top = (uint64_t)stack + KSTACK_SIZE;
    t->rsp = 0;
    t->cr3 = 0;
    t->user_rip = 0;
    t->user_rsp = 0;
    t->irq_flags = 0x202; /* IF set, IOPL=0 */
    t->wake_tick = 0;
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

struct task *task_create_user(const char *name, uint64_t entry, uint64_t user_stack, uint64_t cr3) {
    struct task *t = task_create_kernel(name, (void (*)(void *))0, NULL);
    if (!t) return NULL;

    t->cr3 = cr3;
    t->user_rip = entry;
    t->user_rsp = user_stack;

    /* context_switch pops r15,r14,r13,r12,rbx,rbp then rets into rip.
     * user_task_trampoline expects r12=entry, r13=user RSP, r14=user CR3. */
    uint64_t *sp = (uint64_t *)t->kernel_stack_top;
    *(--sp) = (uint64_t)user_task_trampoline;
    *(--sp) = 0;                    /* rbp */
    *(--sp) = 0;                    /* rbx */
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
    for (;;) __asm__ volatile("sti; hlt");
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

void sched_add(struct task *t) { (void)t; /* tasks are runnable at creation */ }
void sched_start(void) { }

struct task *sched_current(void) { return current_task; }

static void switch_to(struct task *prev, struct task *next, uint64_t flags) {
    if (prev->state == TASK_RUNNING) prev->state = TASK_RUNNABLE;
    prev->irq_flags = flags;
    next->state = TASK_RUNNING;
    next->on_cpu = 0; /* M1: scheduler is BSP-local */
    current_task = next;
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

void sched_exit_current(void) {
    uint64_t flags = spin_lock_irqsave(&sched_lock);
    struct task *prev = current_task;
    if (!prev) { spin_unlock_irqrestore(&sched_lock, flags); return; }
    prev->state = TASK_ZOMBIE;
    struct task *next = pick_next();
    if (!next || next == prev) next = idle_task;
    switch_to(prev, next, flags);
    /* never returns */
}

void sched_on_timer_tick(void) {
    uint64_t flags = spin_lock_irqsave(&sched_lock);
    uint64_t now = g_timer_ticks;
    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *t = &tasks[i];
        if (t->state == TASK_BLOCKED && now >= t->wake_tick) {
            t->state = TASK_RUNNABLE;
            t->wake_tick = 0;
        }
    }
    spin_unlock_irqrestore(&sched_lock, flags);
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
