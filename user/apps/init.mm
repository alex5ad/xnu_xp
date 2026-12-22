extern "C" {
    long write(int fd, const void *buf, unsigned long len);
    void exit(int status);
    int getpid(void);
    unsigned long strlen(const char *s);
    long execve(const char *path, char *const argv[], char *const envp[]);
    long syscall1(long n, long a1);
    long syscall2(long n, long a1, long a2);
    long syscall3(long n, long a1, long a2, long a3);
    long syscall4(long n, long a1, long a2, long a3, long a4);
}

#define SYS_clone 56
#define SYS_wait4 61
#define SYS_open 2
#define SYS_close 3
#define SYS_nanosleep 35
#define SYS_kill 62
#define SIGCHLD 17
#define WNOHANG 1
#define O_RDONLY 0

struct timespec { long tv_sec; long tv_nsec; };

static void puts1(const char *s) { (void)write(1, s, strlen(s)); }

static void put_hex(unsigned long v) {
    char buf[19];
    buf[0] = '0'; buf[1] = 'x';
    for (int i = 0; i < 16; i++) {
        int shift = (15 - i) * 4;
        unsigned long nib = (v >> shift) & 0xFULL;
        buf[2 + i] = (char)(nib < 10 ? ('0' + nib) : ('a' + (nib - 10)));
    }
    buf[18] = 0;
    puts1(buf);
}

static long do_fork(void) { return syscall1(SYS_clone, SIGCHLD); }
static long do_wait4(long pid, int *status, int options, void *rusage) {
    return syscall4(SYS_wait4, pid, (long)status, options, (long)rusage);
}

enum SvcRestart { RESTART_NEVER = 0, RESTART_ALWAYS = 1, RESTART_ON_FAIL = 2 };
enum SvcState   { SVC_STOPPED = 0, SVC_RUNNING = 1, SVC_DONE = 2, SVC_FAILED = 3 };

struct Service {
    const char *name;
    const char *path;
    char *const *argv;
    char *const *envp;
    SvcRestart restart;
    SvcState state;
    long pid;
    int restarts;
    int max_restarts; /* 0 = unlimited */
};

class ServiceManager {
public:
    Service *svcs[8];
    int count;
    char *const *default_env;

    ServiceManager() : count(0), default_env(0) {
        for (int i = 0; i < 8; i++) svcs[i] = 0;
    }

    void add(Service *s) {
        if (count < 8) svcs[count++] = s;
    }

    int start(Service *s) {
        long pid = do_fork();
        if (pid < 0) {
            puts1("[init] fork failed for "); puts1(s->name); puts1("\n");
            s->state = SVC_FAILED;
            return -1;
        }
        if (pid == 0) {
            (void)execve(s->path, s->argv, s->envp ? s->envp : default_env);
            puts1("[init] exec failed: "); puts1(s->path); puts1("\n");
            exit(127);
        }
        s->pid = pid;
        s->state = SVC_RUNNING;
        puts1("[init] started "); puts1(s->name);
        puts1(" pid="); put_hex((unsigned long)pid); puts1("\n");
        return 0;
    }

    Service *find_by_pid(long pid) {
        for (int i = 0; i < count; i++)
            if (svcs[i] && svcs[i]->pid == pid && svcs[i]->state == SVC_RUNNING)
                return svcs[i];
        return 0;
    }

    void on_exit(Service *s, int status) {
        s->pid = -1;
        int ok = (status == 0);
        puts1("[init] service "); puts1(s->name);
        puts1(ok ? " exited ok" : " exited status=");
        if (!ok) put_hex((unsigned long)(unsigned int)status);
        puts1("\n");

        if (s->restart == RESTART_ALWAYS) {
            if (s->max_restarts == 0 || s->restarts < s->max_restarts) {
                s->restarts++;
                start(s);
                return;
            }
        } else if (s->restart == RESTART_ON_FAIL && !ok) {
            if (s->max_restarts == 0 || s->restarts < s->max_restarts) {
                s->restarts++;
                start(s);
                return;
            }
        }
        s->state = ok ? SVC_DONE : SVC_FAILED;
    }

    void reap_once(int options) {
        int st = 0;
        long pid = do_wait4(-1, &st, options, 0);
        if (pid <= 0) return;
        Service *s = find_by_pid(pid);
        if (s) {
            on_exit(s, st);
        } else {
            /* Unknown/adopted child (e.g. orphaned). Just reaped. */
            puts1("[init] reaped stray pid="); put_hex((unsigned long)pid); puts1("\n");
        }
    }

    void reap_all_blocking_oneshot(Service *oneshot) {
        while (oneshot->state == SVC_RUNNING) {
            reap_once(0);
        }
    }

    void supervise_loop(void) {
        for (;;) {
            reap_once(0); /* block until a child changes state */
            /* if no services remain running, keep reaping strays */
            int any = 0;
            for (int i = 0; i < count; i++) if (svcs[i]->state == SVC_RUNNING) any = 1;
            if (!any) {
                /* nothing supervised left; sleep briefly and reap strays */
                struct timespec ts; ts.tv_sec = 1; ts.tv_nsec = 0;
                syscall2(SYS_nanosleep, (long)&ts, 0);
                reap_once(WNOHANG);
            }
        }
    }
};

static int file_exists(const char *path) {
    long fd = syscall3(SYS_open, (long)path, O_RDONLY, 0);
    if (fd >= 0) { syscall1(SYS_close, fd); return 1; }
    return 0;
}

extern "C" int main(int argc, char **argv) {
    (void)argc; (void)argv;
    puts1("[init] xnu_xp ObjC++ init/service-manager pid=");
    put_hex((unsigned long)(unsigned int)getpid());
    puts1("\n");

    static char *default_env[] = { (char *)"PATH=/bin", (char *)"HOME=/", (char *)"TERM=ansi", 0 };

    ServiceManager sm;
    sm.default_env = default_env;

    /* Built-in services. */
    static char abi_path[] = "/bin/abi_test";
    static char *abi_argv[] = { abi_path, 0 };
    Service selftest = { "selftest", abi_path, abi_argv, 0, RESTART_NEVER, SVC_STOPPED, -1, 0, 0 };

    static char sh_path[] = "/bin/sh";
    static char *sh_argv[] = { sh_path, 0 };
    Service shell = { "shell", sh_path, sh_argv, 0, RESTART_ALWAYS, SVC_STOPPED, -1, 0, 0 };

    int interactive = file_exists("/etc/interactive");
    if (!interactive) {
        sm.add(&selftest);
        puts1("[init] starting selftest service\n");
        sm.start(&selftest);
        sm.reap_all_blocking_oneshot(&selftest);
    } else {
        puts1("[init] interactive mode (skipping selftest)\n");
    }

    sm.add(&shell);
    puts1("[init] starting shell service\n");
    sm.start(&shell);

    sm.supervise_loop();
    return 0;
}
