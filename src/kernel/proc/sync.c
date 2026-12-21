#include <kernel/mutex.h>
#include <kernel/proc.h>

static inline uint32_t self_id(void) {
    struct task *t = sched_current();
    return t ? (uint32_t)t->id : 1;
}

void mutex_init(mutex_t *m) { m->owner = 0; }

int mutex_try_lock(mutex_t *m) {
    uint32_t expected = 0;
    return __atomic_compare_exchange_n(&m->owner, &expected, self_id(), 0,
                                       __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

void mutex_lock(mutex_t *m) {
    while (!mutex_try_lock(m)) sched_yield();
}

void mutex_unlock(mutex_t *m) {
    __atomic_store_n(&m->owner, 0u, __ATOMIC_RELEASE);
}

void rwlock_init(rwlock_t *rw) { rw->writer = 0; rw->readers = 0; }

void rwlock_rdlock(rwlock_t *rw) {
    for (;;) {
        if (__atomic_load_n(&rw->writer, __ATOMIC_ACQUIRE) == 0) {
            __atomic_fetch_add(&rw->readers, 1, __ATOMIC_ACQ_REL);
            if (__atomic_load_n(&rw->writer, __ATOMIC_ACQUIRE) == 0) return;
            __atomic_fetch_sub(&rw->readers, 1, __ATOMIC_ACQ_REL);
        }
        sched_yield();
    }
}

void rwlock_rdunlock(rwlock_t *rw) {
    __atomic_fetch_sub(&rw->readers, 1, __ATOMIC_RELEASE);
}

void rwlock_wrlock(rwlock_t *rw) {
    uint32_t me = self_id();
    for (;;) {
        uint32_t expected = 0;
        if (__atomic_load_n(&rw->readers, __ATOMIC_ACQUIRE) == 0 &&
            __atomic_compare_exchange_n(&rw->writer, &expected, me, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return;
        sched_yield();
    }
}

void rwlock_wrunlock(rwlock_t *rw) {
    __atomic_store_n(&rw->writer, 0u, __ATOMIC_RELEASE);
}
