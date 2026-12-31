#pragma once
#include <kernel/types.h>

/* Linux x86_64 syscall numbers (implemented subset). */
#define SYS_read           0
#define SYS_stat           4
#define SYS_lstat          6
#define SYS_poll           7
#define SYS_write          1
#define SYS_open           2
#define SYS_close          3
#define SYS_fstat          5
#define SYS_lseek          8
#define SYS_mmap           9
#define SYS_mprotect      10
#define SYS_munmap        11
#define SYS_brk           12
#define SYS_rt_sigaction  13
#define SYS_rt_sigprocmask 14
#define SYS_rt_sigreturn  15
#define SYS_ioctl         16
#define SYS_pread64       17
#define SYS_pwrite64      18
#define SYS_readv         19
#define SYS_writev        20
#define SYS_access        21
#define SYS_symlink       88
#define SYS_pipe          22
#define SYS_sched_yield   24
#define SYS_dup           32
#define SYS_dup2          33
#define SYS_madvise       28
#define SYS_nanosleep     35
#define SYS_getpid        39
#define SYS_uname         63
#define SYS_fcntl         72
#define SYS_getcwd        79
#define SYS_chdir         80
#define SYS_mkdir         83
#define SYS_rmdir         84
#define SYS_unlink        87
#define SYS_rename        82
#define SYS_readlink      89
#define SYS_umask         95
#define SYS_getrusage     98
#define SYS_sysinfo       99
#define SYS_getuid       102
#define SYS_getgid       104
#define SYS_geteuid      107
#define SYS_getegid      108
#define SYS_getppid      110
#define SYS_rt_sigpending 127
#define SYS_sigaltstack  131
#define SYS_statfs       137
#define SYS_fstatfs      138
#define SYS_arch_prctl   158
#define SYS_gettid       186
#define SYS_futex        202
#define SYS_sched_getaffinity 204
#define SYS_getdents64   217
#define SYS_set_tid_address 218
#define SYS_clock_gettime 228
#define SYS_clock_getres 229
#define SYS_exit_group   231
#define SYS_tgkill       234
#define SYS_openat       257
#define SYS_newfstatat   262
#define SYS_readlinkat   267
#define SYS_faccessat    269
#define SYS_set_robust_list 273
#define SYS_dup3         292
#define SYS_pipe2        293
#define SYS_prlimit64    302
#define SYS_getrandom    318
#define SYS_rseq         334
#define SYS_fsync         74
#define SYS_fdatasync     75
#define SYS_ftruncate     77
#define SYS_mkdirat       258
#define SYS_unlinkat      263
#define SYS_renameat      264
#define SYS_linkat        265
#define SYS_fchmodat      268
#define SYS_faccessat2    439
#define SYS_statx         332

#define SYS_prctl         157
#define SYS_signalfd      365
#define SYS_signalfd4     366
#define SYS_ppoll         271
#define SYS_timerfd_create 219
#define SYS_timerfd_settime 220
#define SYS_timerfd_gettime 221

#define SYS_fchmod        91
#define SYS_fchown        93
#define SYS_utimensat     280
#define SYS_fchownat      260
#define SYS_fchmodat      268
#define SYS_getxattr      191
#define SYS_lgetxattr     192
#define SYS_listxattr     194
#define SYS_llistxattr    195
#define SYS_socket        41
#define SYS_connect       42
#define SYS_accept        43
#define SYS_sendto        44
#define SYS_recvfrom      45
#define SYS_bind          49
#define SYS_listen        50
#define SYS_getsockname   51
#define SYS_getpeername   52
#define SYS_socketpair    53
#define SYS_setsockopt    54
#define SYS_getsockopt    55

#define AT_FDCWD         (-100)
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_EMPTY_PATH    0x1000
#define SYS_exit         60
#define SYS_execve       59
#define SYS_clone        56
#define SYS_fork         57
#define SYS_vfork        58
#define SYS_wait4        61
#define SYS_kill         62

/* arch_prctl codes */
#define ARCH_SET_FS 0x1002
#define ARCH_GET_FS 0x1003

/* mmap/mprotect flags */
#define PROT_READ  0x1
#define PROT_WRITE 0x2
#define PROT_EXEC  0x4
#define MAP_SHARED  0x01
#define MAP_PRIVATE 0x02
#define MAP_FIXED   0x10
#define MAP_ANONYMOUS 0x20

/* wait4 options */
#define WNOHANG 1

/* Phase 0: input event syscall (extension, not Linux) */
#define SYS_input_event 441

/* Phase 2: vblank wait (extension). n = number of timer ticks to wait. */
#define SYS_fb_vblank_wait 442
#define SYS_fb_vblank_count 443

/* Hybrid IPC substrate (extension; see kernel/ipc.h).  Phase 2 scaffold:
 * capability handles, message endpoints, and shared page grants. */
#define SYS_ipc_endpoint_create 444
#define SYS_ipc_handle_close    445
#define SYS_ipc_send            446
#define SYS_ipc_recv            447
#define SYS_ipc_grant_create    448
#define SYS_ipc_grant_map       449
#define SYS_ipc_grant_map_token 450
#define SYS_ipc_grant_revoke    451
#define SYS_ipc_grant_info      452

void syscall_init(void);
