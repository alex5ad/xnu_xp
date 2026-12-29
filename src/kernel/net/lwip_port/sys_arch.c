/**
 * @file
 * xnu_xp port: lwIP sys_arch implementation.
 *
 * Implements lwIP's OS abstraction layer (NO_SYS=0) on top of xnu_xp's
 * M1 scheduler primitives (sched_current, sched_yield, spinlocks) and
 * timer tick (g_timer_ticks, 100Hz).  Single-CPU (BSP-local) model.
 */

#include <kernel/types.h>
#include <kernel/proc.h>
#include <kernel/spinlock.h>
#include <kernel/heap.h>
#include <kernel/serial.h>

#include "lwip/opt.h"
#include "lwip/def.h"
#include "lwip/err.h"
#include "lwip/sys.h"
#include "arch/sys_arch.h"

/* g_timer_ticks is defined in the kernel syscall/arch code (100Hz tick). */
extern volatile uint64_t g_timer_ticks;

/* POSIX errno variable (lwIP set_errno() writes to it). */
int errno = 0;

/* Convert milliseconds to timer ticks (100 Hz => 10 ms per tick). */
#define MS_TO_TICKS(ms)  (((ms) + 9) / 10)

/* ------------------------------------------------------------------ */
/* Semaphore                                                          */
/* ------------------------------------------------------------------ */

struct sys_sem {
    spinlock_t lock;      /* protects count/waiter */
    uint32_t count;       /* semaphore count */
    struct task *waiter;  /* task blocked waiting, or NULL */
};

err_t sys_sem_new(sys_sem_t *sem, u8_t count) {
    struct sys_sem *s = (struct sys_sem *)kmalloc(sizeof(*s));
    if (!s) return ERR_MEM;
    spinlock_init(&s->lock);
    s->count = count;
    s->waiter = NULL;
    *sem = s;
    return ERR_OK;
}

void sys_sem_signal(sys_sem_t *sem) {
    struct sys_sem *s = *sem;
    uint64_t flags = spin_lock_irqsave(&s->lock);
    if (s->waiter) {
        struct task *w = s->waiter;
        s->waiter = NULL;
        w->state = TASK_RUNNABLE;
        spin_unlock_irqrestore(&s->lock, flags);
        return;
    }
    s->count++;
    spin_unlock_irqrestore(&s->lock, flags);
}

u32_t sys_arch_sem_wait(sys_sem_t *sem, u32_t timeout) {
    struct sys_sem *s = *sem;
    struct task *me = sched_current();
    if (!me) return SYS_ARCH_TIMEOUT;

    uint64_t flags = spin_lock_irqsave(&s->lock);
    if (s->count > 0) {
        s->count--;
        spin_unlock_irqrestore(&s->lock, flags);
        return 0; /* signaled */
    }
    s->waiter = me;
    if (timeout > 0) {
        me->wake_tick = g_timer_ticks + MS_TO_TICKS(timeout);
    } else {
        me->wake_tick = 0;
    }
    me->state = TASK_BLOCKED;
    spin_unlock_irqrestore(&s->lock, flags);

    sched_yield(); /* give up CPU; will be woken by sys_sem_signal or timer */

    /* Re-acquire to clear waiter and check outcome. */
    flags = spin_lock_irqsave(&s->lock);
    if (s->waiter == me) {
        /* Timed out (timer woke us, no signal). */
        s->waiter = NULL;
        spin_unlock_irqrestore(&s->lock, flags);
        return SYS_ARCH_TIMEOUT;
    }
    /* Signaled: count was incremented by sys_sem_signal, consume it. */
    s->count--;
    s->waiter = NULL;
    spin_unlock_irqrestore(&s->lock, flags);
    return 0;
}

void sys_sem_free(sys_sem_t *sem) {
    struct sys_sem *s = *sem;
    if (!s) return;
    kfree(s);
    *sem = NULL;
}

int sys_sem_valid(sys_sem_t *sem) {
    return *sem != NULL;
}

void sys_sem_set_invalid(sys_sem_t *sem) {
    *sem = NULL;
}

/* ------------------------------------------------------------------ */
/* Mailbox                                                            */
/* ------------------------------------------------------------------ */

#define XNU_LWIP_MBOX_SIZE 8

struct sys_mbox {
    spinlock_t lock;
    void *msgs[XNU_LWIP_MBOX_SIZE];
    int head;
    int tail;
    int count;
    struct task *waiter; /* task blocked in mbox_fetch */
};

err_t sys_mbox_new(sys_mbox_t *mbox, int size) {
    (void)size;
    struct sys_mbox *m = (struct sys_mbox *)kmalloc(sizeof(*m));
    if (!m) return ERR_MEM;
    spinlock_init(&m->lock);
    m->head = 0;
    m->tail = 0;
    m->count = 0;
    m->waiter = NULL;
    for (int i = 0; i < XNU_LWIP_MBOX_SIZE; i++) m->msgs[i] = NULL;
    *mbox = m;
    return ERR_OK;
}

void sys_mbox_post(sys_mbox_t *mbox, void *msg) {
    struct sys_mbox *m = *mbox;
    uint64_t flags = spin_lock_irqsave(&m->lock);

    /* Queue the message, then wake any waiter. */
    if (m->count >= XNU_LWIP_MBOX_SIZE) {
        m->head = (m->head + 1) % XNU_LWIP_MBOX_SIZE;
        m->count--;
    }
    m->msgs[m->tail] = msg;
    m->tail = (m->tail + 1) % XNU_LWIP_MBOX_SIZE;
    m->count++;

    if (m->waiter) {
        struct task *w = m->waiter;
        m->waiter = NULL;
        w->state = TASK_RUNNABLE;
    }
    spin_unlock_irqrestore(&m->lock, flags);

    /* Queue the message (drop oldest if full - lwIP mailboxes are small). */
    if (m->count >= XNU_LWIP_MBOX_SIZE) {
        /* Drop the oldest message to make room. */
        m->head = (m->head + 1) % XNU_LWIP_MBOX_SIZE;
        m->count--;
    }
    m->msgs[m->tail] = msg;
    m->tail = (m->tail + 1) % XNU_LWIP_MBOX_SIZE;
    m->count++;
    spin_unlock_irqrestore(&m->lock, flags);
}

err_t sys_mbox_trypost(sys_mbox_t *mbox, void *msg) {
    struct sys_mbox *m = *mbox;
    uint64_t flags = spin_lock_irqsave(&m->lock);
    if (m->count >= XNU_LWIP_MBOX_SIZE) {
        spin_unlock_irqrestore(&m->lock, flags);
        return ERR_MEM;
    }
    m->msgs[m->tail] = msg;
    m->tail = (m->tail + 1) % XNU_LWIP_MBOX_SIZE;
    m->count++;
    spin_unlock_irqrestore(&m->lock, flags);
    return ERR_OK;
}

err_t sys_mbox_trypost_fromisr(sys_mbox_t *mbox, void *msg) {
    return sys_mbox_trypost(mbox, msg);
}

u32_t sys_arch_mbox_fetch(sys_mbox_t *mbox, void **msg, u32_t timeout) {
    struct sys_mbox *m = *mbox;
    struct task *me = sched_current();
    if (!me) return SYS_ARCH_TIMEOUT;

    uint64_t flags = spin_lock_irqsave(&m->lock);
    if (m->count > 0) {
        *msg = m->msgs[m->head];
        m->head = (m->head + 1) % XNU_LWIP_MBOX_SIZE;
        m->count--;
        spin_unlock_irqrestore(&m->lock, flags);
        return 0;
    }
    m->waiter = me;
    if (timeout > 0) {
        me->wake_tick = g_timer_ticks + MS_TO_TICKS(timeout);
    } else {
        me->wake_tick = 0;
    }
    me->state = TASK_BLOCKED;
    spin_unlock_irqrestore(&m->lock, flags);

    sched_yield();

    flags = spin_lock_irqsave(&m->lock);
    if (m->waiter == me) {
        m->waiter = NULL;
        spin_unlock_irqrestore(&m->lock, flags);
        return SYS_ARCH_TIMEOUT;
    }
    /* A message was posted. */
    *msg = m->msgs[m->head];
    m->head = (m->head + 1) % XNU_LWIP_MBOX_SIZE;
    m->count--;
    spin_unlock_irqrestore(&m->lock, flags);
    return 0;
}

u32_t sys_arch_mbox_tryfetch(sys_mbox_t *mbox, void **msg) {
    struct sys_mbox *m = *mbox;
    uint64_t flags = spin_lock_irqsave(&m->lock);
    if (m->count == 0) {
        spin_unlock_irqrestore(&m->lock, flags);
        return SYS_MBOX_EMPTY;
    }
    *msg = m->msgs[m->head];
    m->head = (m->head + 1) % XNU_LWIP_MBOX_SIZE;
    m->count--;
    spin_unlock_irqrestore(&m->lock, flags);
    return 0;
}

void sys_mbox_free(sys_mbox_t *mbox) {
    struct sys_mbox *m = *mbox;
    if (!m) return;
    kfree(m);
    *mbox = NULL;
}

int sys_mbox_valid(sys_mbox_t *mbox) {
    return *mbox != NULL;
}

void sys_mbox_set_invalid(sys_mbox_t *mbox) {
    *mbox = NULL;
}

/* ------------------------------------------------------------------ */
/* Thread / time                                                      */
/* ------------------------------------------------------------------ */

void sys_init(void) {
    /* Nothing to initialize: scheduler already running. */
}

sys_thread_t sys_thread_new(const char *name, lwip_thread_fn thread,
                            void *arg, int stacksize, int prio) {
    (void)name;
    (void)stacksize;
    (void)prio;
    struct task *t = task_create_kernel(name, thread, arg);
    if (!t) return NULL;
    return t;
}

u32_t sys_now(void) {
    return (u32_t)(g_timer_ticks * 10);
}

/* Simple xorshift32 PRNG for lwIP's LWIP_RAND(). */
uint32_t xnu_lwip_rand(void) {
    static uint32_t xnu_lwip_rand_state = 0x12345678u;
    xnu_lwip_rand_state ^= xnu_lwip_rand_state << 13;
    xnu_lwip_rand_state ^= xnu_lwip_rand_state >> 17;
    xnu_lwip_rand_state ^= xnu_lwip_rand_state << 5;
    return xnu_lwip_rand_state;
}

/* ------------------------------------------------------------------ */
/* Interrupt protection (single-CPU: save/restore IF)                 */
/* ------------------------------------------------------------------ */

sys_prot_t sys_arch_protect(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory", "cc");
    return (sys_prot_t)(flags & 0xffffffffu);
}

void sys_arch_unprotect(sys_prot_t pval) {
    __asm__ volatile("push %0; popfq" :: "r"((uint64_t)(uint32_t)pval) :
                     "memory", "cc");
}
