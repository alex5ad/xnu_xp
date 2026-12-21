#pragma once
#include <kernel/types.h>
#include <kernel/spinlock.h>

/*
 * M1 synchronization primitives.
 * These are blocking-on-yield (not fair queue locks); they are safe for
 * kernel tasks and for interrupt context that does not sleep.
 */
typedef struct {
    volatile uint32_t owner;   /* task id, 0 = unlocked */
} mutex_t;

typedef struct {
    volatile uint32_t writer;  /* 0 or task id */
    volatile uint32_t readers;
} rwlock_t;

#define MUTEX_INIT   {0}
#define RWLOCK_INIT  {0, 0}

void mutex_init(mutex_t *m);
void mutex_lock(mutex_t *m);
void mutex_unlock(mutex_t *m);
int  mutex_try_lock(mutex_t *m);

void rwlock_init(rwlock_t *rw);
void rwlock_rdlock(rwlock_t *rw);
void rwlock_rdunlock(rwlock_t *rw);
void rwlock_wrlock(rwlock_t *rw);
void rwlock_wrunlock(rwlock_t *rw);
