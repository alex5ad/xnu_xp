#pragma once
#include <kernel/types.h>

typedef struct {
    volatile uint32_t locked;
} spinlock_t;

#define SPINLOCK_INIT {0}

static inline void spinlock_init(spinlock_t *l) { l->locked = 0; }

static inline void spin_lock(spinlock_t *l) {
    while (__atomic_test_and_set(&l->locked, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&l->locked, __ATOMIC_RELAXED)) {
#ifdef __aarch64__
            __asm__ volatile("yield" ::: "memory");
#else
            __asm__ volatile("pause");
#endif
        }
    }
}

static inline void spin_unlock(spinlock_t *l) {
    __atomic_clear(&l->locked, __ATOMIC_RELEASE);
}

static inline uint64_t spin_lock_irqsave(spinlock_t *l) {
    uint64_t flags;
#ifdef __aarch64__
    __asm__ volatile("mrs %0, daif" : "=r"(flags));
    __asm__ volatile("msr daifset, #7");
#else
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory");
#endif
    spin_lock(l);
    return flags;
}

static inline void spin_unlock_irqrestore(spinlock_t *l, uint64_t flags) {
    spin_unlock(l);
#ifdef __aarch64__
    __asm__ volatile("msr daif, %0" :: "r"(flags));
#else
    __asm__ volatile("push %0; popfq" :: "r"(flags) : "memory", "cc");
#endif
}
