extern "C" {
    long write(int fd, const void *buf, unsigned long len);
    void exit(int status);
    int getpid(void);
    unsigned long strlen(const char *s);
    long execve(const char *path, char *const argv[], char *const envp[]);
    long syscall1(long n, long a1);
    long syscall3(long n, long a1, long a2, long a3);
    long syscall4(long n, long a1, long a2, long a3, long a4);
}

#define SYS_clone 56
#define SYS_wait4 61
#define SYS_open 2
#define SYS_close 3
#define SIGCHLD 17
#define O_RDONLY 0

static void puts1(const char *s) {
    (void)write(1, s, strlen(s));
}

static void put_hex(unsigned long v) {
    char buf[2 + 16 + 1];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 16; i++) {
        int shift = (15 - i) * 4;
        unsigned long nib = (v >> shift) & 0xFULL;
        buf[2 + i] = (char)(nib < 10 ? ('0' + nib) : ('a' + (nib - 10)));
    }
    buf[18] = 0;
    puts1(buf);
}

static long do_fork(void) {
    return syscall1(SYS_clone, SIGCHLD);
}

static long do_wait4(long pid, int *status, int options, void *rusage) {
    return syscall4(SYS_wait4, pid, (long)status, options, (long)rusage);
}

class InitSupervisor {
public:
    int spawn_wait(const char *path, char *const argv[], char *const envp[]) {
        long pid = do_fork();
        if (pid < 0) {
            puts1("[init] fork failed\n");
            return -1;
        }
        if (pid == 0) {
            (void)execve(path, argv, envp);
            puts1("[init] exec failed: ");
            puts1(path);
            puts1("\n");
            exit(127);
        }
        int st = 0;
        long r = do_wait4(pid, &st, 0, 0);
        if (r < 0) {
            puts1("[init] wait4 failed\n");
            return -1;
        }
        return st;
    }

    int run(void) {
        puts1("[init] xnu_xp ObjC++ init pid=");
        put_hex((unsigned long)(unsigned int)getpid());
        puts1("\n");

        char *envp[] = {0};
        /* Optional interactive mode: place /etc/interactive in initramfs to skip selftest. */
        long ifd = syscall3(SYS_open, (long)"/etc/interactive", O_RDONLY, 0);
        int interactive = (ifd >= 0);
        if (ifd >= 0) syscall1(SYS_close, ifd);

        if (!interactive) {
            /* Selftest / ABI validation phase (keeps CI boot flow deterministic). */
            char abi_path[] = "/bin/abi_test";
            char *abi_argv[] = {abi_path, 0};
            puts1("[init] starting /bin/abi_test\n");
            int st = spawn_wait(abi_path, abi_argv, envp);
            puts1("[init] abi_test exited status=");
            put_hex((unsigned long)(unsigned int)st);
            puts1("\n");
        } else {
            puts1("[init] interactive mode (skipping selftest)\n");
        }

        /* Interactive/service phase: keep a shell on the console. */
        char sh_path[] = "/bin/sh";
        char *sh_argv[] = {sh_path, 0};
        for (;;) {
            puts1("[init] launching /bin/sh\n");
            int shst = spawn_wait(sh_path, sh_argv, envp);
            puts1("[init] /bin/sh exited status=");
            put_hex((unsigned long)(unsigned int)shst);
            puts1("; respawning\n");
        }
    }
};

extern "C" int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    InitSupervisor sup;
    return sup.run();
}
