#pragma once
#include <kernel/types.h>

/* Linux x86_64 syscall numbers (subset). */
#define SYS_read        0
#define SYS_write       1
#define SYS_mmap        9
#define SYS_munmap      11
#define SYS_brk         12
#define SYS_getpid      39
#define SYS_gettid      186
#define SYS_exit        60
#define SYS_arch_prctl  158
#define SYS_exit_group  231

#define ARCH_SET_FS     0x1002
#define ARCH_GET_FS     0x1003

void syscall_init(void);
