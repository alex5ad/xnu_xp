/**
 * @file
 * xnu_xp port: lwIP sys_arch types.
 *
 * lwIP with NO_SYS=0 requires arch/sys_arch.h to define the OS-dependent
 * types (sys_sem_t, sys_mutex_t, sys_mbox_t, sys_thread_t) and declare
 * the sys_* functions implemented in sys_arch.c.
 */

#ifndef XNU_XP_LWIP_SYS_ARCH_H
#define XNU_XP_LWIP_SYS_ARCH_H

#include <kernel/types.h>
#include <kernel/proc.h>

/* lwIP expects pointer-like types for semaphores/mutexes/mailboxes. */
typedef struct sys_sem *sys_sem_t;
typedef struct sys_sem *sys_mutex_t;
typedef struct sys_mbox *sys_mbox_t;
typedef struct task *sys_thread_t;

/* Interrupt-protection cookie (single-CPU: saved IF flags). */
typedef uint32_t sys_prot_t;

#define SYS_MBOX_NULL   ((sys_mbox_t)0)
#define SYS_SEM_NULL    ((sys_sem_t)0)
#define SYS_MBOX_SYS    ((sys_mbox_t)1) /* tcpip_thread mbox */

#endif /* XNU_XP_LWIP_SYS_ARCH_H */
