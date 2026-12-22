#include <sys/syscall.h>

extern size_t strlen(const char *s);

static void puts1(const char *s) {
    (void)write(1, s, strlen(s));
}

static void signal_handler(int sig) {
    (void)sig;
    puts1("[abi] signal handler ran\n");
}


static int memeq(const char *a, const char *b, unsigned long n) {
    for (unsigned long i = 0; i < n; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

static int contains(const char *buf, long n, const char *needle) {
    long nl = (long)strlen(needle);
    if (nl == 0 || n < nl) return 0;
    for (long i = 0; i + nl <= n; i++)
        if (memeq(buf + i, needle, (unsigned long)nl)) return 1;
    return 0;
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


    /* ---- M3 VFS/file tests ---- */
    {
        char buf[128];
        struct stat64 st;
        long n = -1;
        long fd = open("/etc/hello.txt", O_RDONLY, 0);
        if (fd < 0) {
            puts1("[m3] file open failed\n");
        } else {
            n = read((int)fd, buf, sizeof(buf));
            puts1(n == 21 && memeq(buf, "hello from initramfs\n", 21)
                      ? "[m3] file read ok\n" : "[m3] file read failed\n");
            long r = lseek((int)fd, 0, SEEK_SET);
            n = read((int)fd, buf, 1);
            puts1(r == 0 && n == 1 && buf[0] == 'h'
                      ? "[m3] file lseek ok\n" : "[m3] file lseek failed\n");
            r = fstat((int)fd, &st);
            puts1(r == 0 && st.st_size == 21
                      ? "[m3] file fstat ok\n" : "[m3] file fstat failed\n");
            close((int)fd);
            n = read((int)fd, buf, 1);
            puts1(n < 0 ? "[m3] file close ok\n" : "[m3] file close failed\n");
        }
        long a1 = access("/etc/hello.txt", F_OK);
        long a2 = access("/no-such-file", F_OK);
        puts1(a1 == 0 && a2 < 0 ? "[m3] access ok\n" : "[m3] access failed\n");

        long dfd = open("/dev/null", O_WRONLY, 0);
        long w = dfd >= 0 ? write((int)dfd, "x", 1) : -1;
        if (dfd >= 0) close((int)dfd);
        puts1(w == 1 ? "[m3] dev null ok\n" : "[m3] dev null failed\n");

        dfd = open("/dev/zero", O_RDONLY, 0);
        n = dfd >= 0 ? read((int)dfd, buf, 4) : -1;
        int zeros = n == 4 && buf[0] == 0 && buf[1] == 0 && buf[2] == 0 && buf[3] == 0;
        if (dfd >= 0) close((int)dfd);
        puts1(zeros ? "[m3] dev zero ok\n" : "[m3] dev zero failed\n");

        dfd = open("/dev/full", O_WRONLY, 0);
        w = dfd >= 0 ? write((int)dfd, "x", 1) : 0;
        if (dfd >= 0) close((int)dfd);
        puts1(w < 0 ? "[m3] dev full ok\n" : "[m3] dev full failed\n");

        dfd = open("/proc/version", O_RDONLY, 0);
        n = dfd >= 0 ? read((int)dfd, buf, sizeof(buf) - 1) : -1;
        int has = n > 0 && contains(buf, n, "xnu-xp");
        if (dfd >= 0) close((int)dfd);
        puts1(has ? "[m3] proc version ok\n" : "[m3] proc version failed\n");

        /* ramfs: create/write/read/dup-shared-offset/unlink under /tmp. */
        fd = open("/tmp/vmtest.txt", O_CREAT | O_RDWR, 0644);
        if (fd < 0) {
            puts1("[m3] ramfs create failed\n");
        } else {
            w = write((int)fd, "M3OK!", 5);
            lseek((int)fd, 0, SEEK_SET);
            n = read((int)fd, buf, sizeof(buf));
            int rd_ok = w == 5 && n == 5 && memeq(buf, "M3OK!", 5);
            long dupfd = syscall1(SYS_dup, fd);
            int sh_ok = 0;
            if (dupfd >= 0) {
                lseek((int)dupfd, 0, SEEK_SET);
                n = read((int)fd, buf, 1); /* shared offset: now at 0 via dup */
                sh_ok = n == 1 && buf[0] == 'M';
                close((int)dupfd);
            }
            long fr = fstat((int)fd, &st);
            puts1(rd_ok ? "[m3] ramfs write/read ok\n" : "[m3] ramfs write/read failed\n");
            puts1(sh_ok ? "[m3] ramfs dup shared ok\n" : "[m3] ramfs dup shared failed\n");
            puts1(fr == 0 && st.st_size == 5 ? "[m3] ramfs fstat ok\n" : "[m3] ramfs fstat failed\n");
            close((int)fd);
            long u = syscall1(SYS_unlink, (long)"/tmp/vmtest.txt");
            long fd2 = open("/tmp/vmtest.txt", O_RDONLY, 0);
            puts1(u == 0 && fd2 < 0 ? "[m3] ramfs unlink ok\n" : "[m3] ramfs unlink failed\n");
        }

        /* Directory listing of / must show mountpoints and initramfs dirs. */
        dfd = open("/", O_RDONLY | O_DIRECTORY, 0);
        n = dfd >= 0 ? syscall3(SYS_getdents64, dfd, (long)buf, sizeof(buf)) : -1;
        int dents_ok = n > 0 && contains(buf, n, "bin") && contains(buf, n, "tmp") &&
                       contains(buf, n, "init");
        if (dfd >= 0) close((int)dfd);
        puts1(dents_ok ? "[m3] getdents ok\n" : "[m3] getdents failed\n");

        /* cwd handling + relative open. */
        char cwd[64];
        long c1 = syscall2(SYS_getcwd, (long)cwd, (long)sizeof(cwd));
        long c2 = syscall1(SYS_chdir, (long)"/etc");
        long c3 = syscall2(SYS_getcwd, (long)cwd, (long)sizeof(cwd));
        long rfd = open("hello.txt", O_RDONLY, 0);
        if (rfd >= 0) close((int)rfd);
        long c4 = syscall1(SYS_chdir, (long)"/");
        int cwd_ok = c1 == 2 && c2 == 0 && c3 == 5 && memeq(cwd, "/etc", 4) &&
                     rfd >= 0 && c4 == 0;
        puts1(cwd_ok ? "[m3] cwd ok\n" : "[m3] cwd failed\n");

        /* Pipe round-trip (data present, so no blocking needed). */
        int pfd[2];
        long pr = pipe(pfd);
        long pw = pr == 0 ? write(pfd[1], "P!", 2) : -1;
        long pn = pr == 0 ? read(pfd[0], buf, 2) : -1;
        int pipe_ok = pr == 0 && pw == 2 && pn == 2 && memeq(buf, "P!", 2);
        if (pr == 0) { close(pfd[0]); close(pfd[1]); }
        puts1(pipe_ok ? "[m3] pipe ok\n" : "[m3] pipe failed\n");
    }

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


    /* Fork+exec the standalone /bin/hello program and reap it. */
    {
        long hpid = syscall1(SYS_clone, 17 /* SIGCHLD */);
        if (hpid == 0) {
            char *const hello_argv[] = {(char *)"/bin/hello", (char *)0};
            char *const hello_envp[] = {(char *)0};
            execve("/bin/hello", hello_argv, hello_envp);
            syscall1(SYS_exit, 99);
        }
        int hstatus = 0;
        long hreaped = syscall4(SYS_wait4, hpid, (long)&hstatus, 0, 0);
        int hello_ok = hpid > 0 && hreaped == hpid && ((hstatus >> 8) & 0xFF) == 0;
        puts1(hello_ok ? "[abi] hello exec ok\n" : "[abi] hello exec failed\n");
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
