#include "cpu.h"
#include <stdint.h>

#define EPERM   1
#define ENOENT  2
#define EBADF   9
#define ECHILD  10
#define EAGAIN  11
#define ENOMEM  12
#define EFAULT  14
#define EINVAL  22
#define ENOSYS  38
#define EACCES  13
#define EEXIST  17
#define ESPIPE  29

/* Linux aarch64 syscall numbers */
#define SYS_read      63
#define SYS_write     64
#define SYS_open      56
#define SYS_close     57
#define SYS_stat      79
#define SYS_fstat     80
#define SYS_lstat     81
#define SYS_poll      169
#define SYS_lseek     62
#define SYS_mmap      222
#define SYS_mprotect  226
#define SYS_munmap    215
#define SYS_brk       224
#define SYS_rt_sigaction 83
#define SYS_rt_sigreturn 139
#define SYS_ioctl     72
#define SYS_readv     70
#define SYS_writev    71
#define SYS_access    73
#define SYS_pipe      59
#define SYS_select    170
#define SYS_sched_yield 124
#define SYS_mremap    225
#define SYS_msync     227
#define SYS_mincore   228
#define SYS_madvise   229
#define SYS_shmget    218
#define SYS_shmat     219
#define SYS_shmctl    220
#define SYS_dup       60
#define SYS_dup2      90
#define SYS_pause     180
#define SYS_nanosleep 101
#define SYS_getitimer 104
#define SYS_setitimer 103
#define SYS_getpid    172
#define SYS_sendfile  203
#define SYS_socket    188
#define SYS_connect   189
#define SYS_accept    190
#define SYS_sendto    197
#define SYS_recvfrom  198
#define SYS_sendmsg   199
#define SYS_recvmsg   200
#define SYS_shutdown  201
#define SYS_bind      191
#define SYS_listen    192
#define SYS_accept4   242
#define SYS_recvmsg   200
#define SYS_getppid   173
#define SYS_getuid    174
#define SYS_getgid    175
#define SYS_geteuid   176
#define SYS_getegid   177
#define SYS_setuid    178
#define SYS_setgid    179
#define SYS_getpgid   204
#define SYS_getppid   173
#define SYS_getsid    207
#define SYS_setsid    160
#define SYS_getgroups 181
#define SYS_setgroups 182
#define SYS_uname     167
#define SYS_fcntl     74
#define SYS_flock     183
#define SYS_fsync     113
#define SYS_fdatasync 114
#define SYS_truncate  91
#define SYS_ftruncate 92
#define SYS_getdents  171
#define SYS_getcwd    176
#define SYS_chdir     83
#define SYS_fchdir    84
#define SYS_rename    109
#define SYS_mkdir     108
#define SYS_rmdir     110
#define SYS_creat     57
#define SYS_link      106
#define SYS_unlink    107
#define SYS_symlink   105
#define SYS_readlink  102
#define SYS_chmod     111
#define SYS_fchmod    112
#define SYS_chown     114
#define SYS_fchown    115
#define SYS_lchown    116
#define SYS_umask     117
#define SYS_gettimeofday 106
#define SYS_getrlimit 165
#define SYS_getrusage 166
#define SYS_sysinfo   199
#define SYS_times     105
#define SYS_ptrace    100
#define SYS_getpid    172
#define SYS_kill      129
#define SYS_exit      93
#define SIG_DFL       0

extern void uart_puts(const char*);

static uint64_t next_fd = 3;
static uint64_t program_break = 0x10000000;

void signal_dispatch(uint64_t *regs){
    /* stub: no signal handling yet */
    (void)regs;
}

uint64_t syscall_dispatch(uint64_t *regs){
    /* regs layout:
       [0]=x29(fp) [1]=x30(lr) [2]=spsr [3]=elr
       [4]=x0 [5]=x1 [6]=x2 [7]=x3 [8]=x4 [9]=x5 [10]=x6 [11]=x7
       [12]=x8(sysnum) [13]=x9 ...
    */
    uint64_t sysnum = regs[12];
    uint64_t a0=regs[4], a1=regs[5], a2=regs[6], a3=regs[7];
    uint64_t a4=regs[8], a5=regs[9];
    (void)a3; (void)a4; (void)a5;

    switch(sysnum){
        case SYS_write:
            if(a0 == 1){
                /* stdout: print via uart */
                char *buf = (char *)(uintptr_t)a1;
                uint64_t len = a2;
                for(uint64_t i = 0; i < len; i++){
                    char c = buf[i];
                    volatile char *uart = (volatile char *)0x09000000ULL;
                    *uart = c;
                }
                return len;
            }
            return a1;
        case SYS_read:
            return (uint64_t)(-EBADF);
        case SYS_open:
            return next_fd++;
        case SYS_close:
            return 0;
        case SYS_fstat:
            /* zero the stat buffer */
            if(a1){
                char *buf = (char *)(uintptr_t)a1;
                for(int i = 0; i < 64; i++) buf[i] = 0;
            }
            return 0;
        case SYS_brk:
            if(a0 == 0){
                return program_break;
            }
            program_break = a0;
            return 0;
        case SYS_lseek:
            return (uint64_t)(-ESPIPE);
        case SYS_access:
            return 0;
        case SYS_exit:
            uart_puts("exit\n");
            for(;;){ __asm__ volatile("wfe"); }
        case SYS_getpid:
            return smp_cpu_id() * 1000 + 1;
        case SYS_sched_yield:
            return 0;
        default:
            return (uint64_t)(-ENOSYS);
    }
}
