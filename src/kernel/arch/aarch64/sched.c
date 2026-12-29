#include "cpu.h"
#include <kernel/types.h>
#include <kernel/proc.h>
#include <kernel/serial.h>
#include <kernel/spinlock.h>
#include <kernel/kms.h>

extern void *memset(void *dst, int c, size_t n);
extern void *kmalloc(unsigned long n);
extern void uart_puts(const char *s);

extern void arch_switch_to(uint64_t *old_sp_storage, uint64_t new_sp, uint64_t arg);
extern void arch_task_entry(void);
extern volatile uint64_t g_timer_ticks;

/* Per-task entry/arg stored separately to avoid modifying the shared
 * proc.h struct (used identically by x86_64). Indexed by task->id. */
static uint64_t task_entry[MAX_TASKS];
static uint64_t task_arg[MAX_TASKS];

struct task tasks[MAX_TASKS];

static struct task *current_task;
static struct task *idle_task;
static spinlock_t sched_lock = SPINLOCK_INIT;
static int next_id = 1;

static void idle_fn(void *arg) {
    (void)arg;
    for (;;) {
        arch_wfe();
        sched_yield();
    }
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

struct task *task_create_kernel(const char *name, void (*entry)(void *), void *arg) {
    struct task *t = NULL;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_UNUSED) { t = &tasks[i]; break; }
    }
    if (!t) return NULL;

    void *stack = kmalloc(KSTACK_SIZE);
    if (!stack) return NULL;

    /* struct task is zero-initialized in .bss; skip memset */
    t->id = next_id++;
    t->state = TASK_RUNNABLE;
    t->kernel_stack_base = (uint64_t *)stack;
    t->kernel_stack_top = (uint64_t)stack + KSTACK_SIZE;
    task_entry[t->id] = (uint64_t)entry;
    task_arg[t->id] = (uint64_t)arg;

    /* Stack layout:
       [sp+0]  = x29 = 0
       [sp+8]  = x30 = arch_task_entry
       [sp+16] = entry function pointer
    */
    uint64_t *sp = (uint64_t *)((uint64_t)stack + KSTACK_SIZE);
    sp -= 3;
    sp[0] = 0;
    sp[1] = (uint64_t)arch_task_entry;
    sp[2] = (uint64_t)entry;
    t->rsp = (uint64_t)sp;

    for (size_t i = 0; i < sizeof(t->name) - 1 && name[i]; i++)
        t->name[i] = name[i];

    uart_puts("sched: created task ");
    uart_puts(name);
    uart_puts("\n");

    return t;
}

static uint64_t kmain_sp_save;

void sched_init(void) {
    for (int i = 0; i < MAX_TASKS; i++) {
        tasks[i].state = TASK_UNUSED;
        tasks[i].id = i;
    }
    idle_task = task_create_kernel("idle", idle_fn, NULL);
    if (!idle_task) {
        uart_puts("sched: no idle task\n");
        for(;;) arch_wfe();
    }

    /* Do NOT adopt the boot stack. idle_task keeps its own stack set up
     * by task_create_kernel (arch_task_entry -> idle_fn). The one-time
     * switch from kmain happens in sched_start(). */
    idle_task->state = TASK_RUNNING;
    current_task = idle_task;

    uart_puts("sched: initialized (round-robin)\n");
}

void sched_add(struct task *t) { (void)t; }

void sched_start(void) {
    /* One-time switch from kmain to idle_task, never returning to kmain. */
    __asm__ volatile("mov %0, sp" : "=r"(kmain_sp_save));
    arch_switch_to(&kmain_sp_save, idle_task->rsp, 0);
    /* Unreachable unless a task switches back to kmain_sp_save. */
    for(;;) arch_wfe();
}

struct task *sched_current(void) { return current_task; }

static void switch_to(struct task *prev, struct task *next) {
    prev->state = TASK_RUNNABLE;
    next->state = TASK_RUNNING;
    next->on_cpu = smp_cpu_id();
    current_task = next;

    arch_switch_to(&prev->rsp, next->rsp, task_arg[next->id]);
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
    switch_to(prev, next);
    spin_unlock_irqrestore(&sched_lock, flags);
}

volatile uint64_t g_timer_ticks;
volatile int g_need_resched = 0;

void sched_on_timer_tick(void) {
    g_timer_ticks++;
    kms_vblank_tick();
    g_need_resched = 1;
    uint64_t flags = spin_lock_irqsave(&sched_lock);
    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *t = &tasks[i];
        if (t->state == TASK_BLOCKED && t->wake_tick != 0 && g_timer_ticks >= t->wake_tick) {
            t->state = TASK_RUNNABLE;
            t->wake_tick = 0;
        }
    }
    spin_unlock_irqrestore(&sched_lock, flags);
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

void sched_exit_current(void) {
    uint64_t flags = spin_lock_irqsave(&sched_lock);
    struct task *prev = current_task;
    if (!prev) { spin_unlock_irqrestore(&sched_lock, flags); return; }
    prev->state = TASK_ZOMBIE;
    struct task *next = pick_next();
    if (!next || next == prev) next = idle_task;
    switch_to(prev, next);
}

void sched_exit_current_with_code(int code) {
    (void)code;
    sched_exit_current();
}

void sched_block_current(int wait_pid) {
    (void)wait_pid;
    uint64_t flags = spin_lock_irqsave(&sched_lock);
    struct task *t = current_task;
    if (!t) { spin_unlock_irqrestore(&sched_lock, flags); return; }
    t->state = TASK_BLOCKED;
    struct task *next = pick_next();
    if (!next || next == t) next = idle_task;
    switch_to(t, next);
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

struct task *task_by_pid(int pid){
    (void)pid;
    return current_task;
}

int task_clone_user(struct user_context *f, struct task **child_out){
    (void)f;(void)child_out; return -1;
}
int task_clone_thread(struct user_context *f, uint64_t flags, uint64_t child_stack,
                      uint64_t ptid, uint64_t ctid, uint64_t tls){
    (void)f;(void)flags;(void)child_stack;(void)ptid;(void)ctid;(void)tls; return -1;
}
void task_reap(struct task *t){ (void)t; }
int task_add_vma(struct task *t, vaddr_t base, uint64_t len, uint64_t flags,
                 enum vma_kind kind){
    (void)t;(void)base;(void)len;(void)flags;(void)kind; return -1;
}
void task_free_vmas(struct task *t){ (void)t; }
