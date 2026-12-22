#include <sys/syscall.h>

extern size_t strlen(const char *s);

static void puts1(const char *s) {
    (void)write(1, s, strlen(s));
}

static void signal_handler(int sig) {
    (void)sig;
    puts1("[abi] signal handler ran\n");
}

int main(void) {
    puts1("[abi] static ELF entry\n");

    /* mmap: anonymous R|W mapping, touch it, mprotect, munmap. */
    long map = syscall6(SYS_mmap, 0, 4096, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, 0, 0);
    if (map < 0) {
        puts1("[abi] mmap failed\n");
    } else {
        char *mem = (char *)map;
        mem[0] = 0x5A;
        mem[1] = 0xA5;
        if ((unsigned char)mem[0] == 0x5A && (unsigned char)mem[1] == 0xA5)
            puts1("[abi] mmap write ok\n");
        else
            puts1("[abi] mmap verify failed\n");

        /* W^X: R|W|X must be rejected. */
        long r = syscall3(SYS_mprotect, map, 4096,
                          PROT_READ | PROT_WRITE | PROT_EXEC);
        if (r < 0)
            puts1("[abi] mprotect W^X rejected ok\n");
        else
            puts1("[abi] mprotect W^X failed\n");

        /* mprotect can drop W (leaving R), then add X (RX). */
        r = syscall3(SYS_mprotect, map, 4096, PROT_READ);
        if (r < 0)
            puts1("[abi] mprotect strip W failed\n");
        else {
            r = syscall3(SYS_mprotect, map, 4096, PROT_READ | PROT_EXEC);
            if (r < 0)
                puts1("[abi] mprotect add X failed\n");
            else
                puts1("[abi] mprotect prot ok\n");
        }

        syscall2(SYS_munmap, map, 4096);
        puts1("[abi] munmap ok\n");
    }

    /* brk: query the current break, then extend it. */
    long cur = syscall1(SYS_brk, 0);
    long nxt = syscall1(SYS_brk, (long)((char *)cur + 4096));
    if (nxt == (long)((char *)cur + 4096))
        puts1("[abi] brk extend ok\n");
    else
        puts1("[abi] brk extend failed\n");

    long pid = syscall1(SYS_clone, 17 /* SIGCHLD */);
    if (pid == 0) {
        puts1("[abi] fork child\n");
        syscall1(SYS_exit, 7);
    }
    int status = 0;
    long reaped = syscall4(SYS_wait4, pid, (long)&status, 0, 0);
    puts1(pid > 0 && reaped == pid ? "[abi] wait4 ok\n" : "[abi] wait4 failed\n");

    struct user_sigaction sa;
    sa.handler = signal_handler;
    sa.flags = SA_RESTORER;
    sa.restorer = sigrestorer;
    sa.mask = 0;
    if (syscall4(SYS_rt_sigaction, SIGUSR1, (long)&sa, 0, 8) == 0) {
        syscall2(SYS_kill, getpid(), SIGUSR1);
        puts1("[abi] after signal\n");
    } else {
        puts1("[abi] rt_sigaction failed\n");
    }

    puts1("[abi] done\n");
    /* Hand off to the static musl test binary (if present in the initramfs). */
    char *const musl_argv[] = {(char *)"/bin/musl_test", (char *)0};
    char *const musl_envp[] = {(char *)0};
    if (execve("/bin/musl_test", musl_argv, musl_envp) < 0)
        puts1("[abi] execve musl_test failed\n");
    syscall1(SYS_exit, 0);
    return 0;
}
