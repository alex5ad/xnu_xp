#include <sys/syscall.h>

extern unsigned long strlen(const char *s);
extern void *memcpy(void *d, const void *s, unsigned long n);
extern void *memset(void *d, int c, unsigned long n);

static void out(const char *s) { (void)write(1, s, strlen(s)); }
static void outn(const char *s, unsigned long n) { (void)write(1, s, n); }

static char g_env[8][128];
static int g_envc = 0;

static int eq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* Read one line from fd 0 (echoing characters), newline not included.
 * Returns length, or -1 on EOF before any character. */
static long read_line(char *buf, unsigned long cap) {
    unsigned long n = 0;
    for (;;) {
        char c = 0;
        long r = read(0, &c, 1);
        if (r <= 0) return n ? (long)n : -1;
        if (c == '\r' || c == '\n') {
            out("\n");
            break;
        }
        if (c == 0x7F || c == 0x08) { /* DEL / BS */
            if (n) { n--; out("\b \b"); }
            continue;
        }
        outn(&c, 1); /* echo */
        if (n + 1 < cap) buf[n++] = c;
    }
    buf[n] = 0;
    return (long)n;
}

static void print_num(long v) {
    char tmp[24];
    int n = 0;
    unsigned long u;
    if (v < 0) { out("-"); u = (unsigned long)(-(v + 1)) + 1; }
    else u = (unsigned long)v;
    if (u == 0) tmp[n++] = '0';
    while (u) { tmp[n++] = (char)('0' + (u % 10)); u /= 10; }
    while (n > 0) outn(&tmp[--n], 1);
}

static int builtin_cat(int argc, char **argv) {
    if (argc < 2) { out("cat: usage: cat FILE\n"); return 1; }
    long fd = open(argv[1], O_RDONLY, 0);
    if (fd < 0) { out("cat: cannot open "); out(argv[1]); out("\n"); return 1; }
    char buf[128];
    for (;;) {
        long n = read((int)fd, buf, sizeof(buf));
        if (n <= 0) break;
        outn(buf, (unsigned long)n);
    }
    close((int)fd);
    return 0;
}

static int builtin_ls(int argc, char **argv) {
    const char *path = argc >= 2 ? argv[1] : ".";
    long fd = open(path, O_RDONLY | O_DIRECTORY, 0);
    if (fd < 0) { out("ls: cannot open "); out(path); out("\n"); return 1; }
    char buf[512];
    for (;;) {
        long n = syscall3(SYS_getdents64, fd, (long)buf, (long)sizeof(buf));
        if (n <= 0) break;
        long off = 0;
        while (off < n) {
            unsigned short reclen = *(unsigned short *)(buf + off + 16);
            if (reclen == 0) break;
            const char *name = buf + off + 19;
            if (!eq(name, ".") && !eq(name, "..")) {
                out(name);
                out("  ");
            }
            off += reclen;
        }
    }
    out("\n");
    close((int)fd);
    return 0;
}

static int run_external(int argc, char **argv) {
    char path[128];
    const char *prog = argv[0];
    int has_slash = 0;
    for (const char *p = prog; *p; p++) if (*p == '/') has_slash = 1;
    const char *full = prog;
    if (!has_slash) {
        /* Try /bin/<cmd>. */
        unsigned long i = 0;
        const char *pre = "/bin/";
        while (pre[i]) { path[i] = pre[i]; i++; }
        unsigned long j = 0;
        while (prog[j] && i + 1 < sizeof(path)) path[i++] = prog[j++];
        path[i] = 0;
        full = path;
    }
    long pid = syscall1(SYS_clone, 17 /* SIGCHLD */);
    if (pid == 0) {
        char *envp[9];
        int ei = 0;
        for (int i = 0; i < g_envc && ei < 8; i++) envp[ei++] = g_env[i];
        envp[ei] = (char *)0;
        execve(full, argv, envp);
        syscall1(SYS_exit, 127);
    }
    if (pid < 0) { out("sh: fork failed\n"); return 1; }
    int status = 0;
    long reaped = syscall4(SYS_wait4, pid, (long)&status, 0, 0);
    if (reaped != pid) { out("sh: wait failed\n"); return 1; }
    int code = (status >> 8) & 0xFF;
    if (code != 0) {
        out("sh: ");
        out(argv[0]);
        out(": exit ");
        print_num(code);
        out("\n");
        return 1;
    }
    (void)argc;
    return 0;
}

static int run_cmd(int argc, char **argv) {
    if (argc == 0) return 0;
    if (eq(argv[0], "exit") || eq(argv[0], "quit")) { syscall1(SYS_exit,0); return 0; }
    if (eq(argv[0], "help")) {
        out("commands: help echo pwd cd ls cat uname exit\n");
        out("external: /path/to/program or /bin/NAME ; and > redir supported\n");
        return 0;
    }
    if (eq(argv[0], "export")) {
        for (int i = 1; i < argc && g_envc < 8; i++) {
            int j = 0; while (argv[i][j] && j < 127) { g_env[g_envc][j] = argv[i][j]; j++; }
            g_env[g_envc][j] = 0;
            /* update existing */
            int found = -1;
            for (int k = 0; k < g_envc; k++) {
                int m = 0; while (g_env[k][m] && g_env[k][m] != '=' && argv[i][m] && argv[i][m] != '=' && g_env[k][m] == argv[i][m]) m++;
                if (g_env[k][m] == '=' && argv[i][m] == '=') { found = k; break; }
            }
            if (found >= 0) {
                for (int m = 0; m <= j; m++) g_env[found][m] = g_env[g_envc][m];
            } else {
                g_envc++;
            }
        }
        return 0;
    }
    if (eq(argv[0], "echo")) {
        for (int i = 1; i < argc; i++) { if (i > 1) out(" "); out(argv[i]); }
        out("\n"); return 0;
    }
    if (eq(argv[0], "pwd")) {
        char cwd[128]; long n = syscall2(SYS_getcwd, (long)cwd, (long)sizeof(cwd));
        if (n > 0) { cwd[n - 1] = 0; out(cwd); } out("\n"); return 0;
    }
    if (eq(argv[0], "cd")) {
        const char *dest = argc >= 2 ? argv[1] : "/";
        if (syscall1(SYS_chdir, (long)dest) != 0) { out("cd: cannot cd to "); out(dest); out("\n"); return 1; }
        return 0;
    }
    if (eq(argv[0], "cat")) return builtin_cat(argc, argv);
    if (eq(argv[0], "ls")) return builtin_ls(argc, argv);
    if (eq(argv[0], "uname")) {
        char uts[390]; if (syscall1(63, (long)uts) == 0) { out(uts); out(" "); out(uts+130); out(" "); out(uts+260); out("\n"); }
        return 0;
    }
    return run_external(argc, argv);
}

static int run_segment(char *seg) {
    char *argv[16]; int argc = 0;
    char *redir = 0; int append = 0;
    char *p = seg;
    while (*p && argc < 15) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (*p == '>') {
            append = (*(p+1) == '>'); p += append ? 2 : 1;
            while (*p == ' ' || *p == '\t') p++;
            redir = p;
            while (*p && *p != ' ' && *p != '\t' && *p != ';') p++;
            if (*p) *p++ = 0;
            continue;
        }
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '>' ) p++;
        if (*p == '>') { /* handled next loop */ }
        else if (*p) *p++ = 0;
    }
    argv[argc] = 0;
    if (argc == 0) return 0;

    int saved = -1;
    if (redir) {
        int flags = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
        long fd = open(redir, flags, 0644);
        if (fd < 0) { out("sh: cannot open "); out(redir); out("\n"); return 1; }
        saved = (int)syscall1(SYS_dup, 1);
        syscall2(SYS_dup2, fd, 1);
        close((int)fd);
    }
    int rc = run_cmd(argc, argv);
    if (redir && saved >= 0) { syscall2(SYS_dup2, saved, 1); close(saved); }
    return rc;
}

int main(void) {
    out("[sh] xnu-xp shell (type 'help')\n");
    static char line[1024];
    for (;;) {
        char cwd[128];
        long cn = syscall2(SYS_getcwd, (long)cwd, (long)sizeof(cwd));
        if (cn > 0) { cwd[cn - 1] = 0; out("xnu-sh:"); out(cwd); out("$ "); }
        else out("xnu-sh$ ");
        long len = read_line(line, sizeof(line));
        if (len < 0) return 0; /* EOF */
        /* split by ; */
        char *p = line;
        while (*p) {
            char *seg = p;
            while (*p && *p != ';') p++;
            if (*p == ';') *p++ = 0;
            /* trim leading spaces */
            while (*seg == ' ' || *seg == '\t') seg++;
            if (*seg) run_segment(seg);
        }
    }
}
