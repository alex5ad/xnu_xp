#pragma once
#include <kernel/types.h>

#define MAX_TASKS 64
#define KSTACK_SIZE 16384

enum task_state {
    TASK_UNUSED = 0,
    TASK_RUNNABLE = 1,
    TASK_RUNNING = 2,
    TASK_BLOCKED = 3,
    TASK_ZOMBIE = 4
};

struct task {
    int id;
    enum task_state state;
    uint64_t *kernel_stack_base;
    uint64_t kernel_stack_top;
    uint64_t rsp;
    uint64_t cr3;
    uint64_t user_rip;
    uint64_t user_rsp;
    uint64_t irq_flags;
    uint64_t wake_tick;
    int on_cpu;
    char name[32];
};

void sched_init(void);
struct task *task_create_kernel(const char *name, void (*entry)(void *), void *arg);
struct task *task_create_user(const char *name, uint64_t entry, uint64_t user_stack, uint64_t cr3);
void sched_add(struct task *t);
void sched_start(void);
void sched_yield(void);
void sched_on_timer_tick(void); /* IRQ-safe: wake sleepers only */
void sched_tick(void);
struct task *sched_current(void);
void sched_sleep_ticks(uint64_t ticks);
void sched_exit_current(void);
