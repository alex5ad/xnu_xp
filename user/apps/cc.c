#include <sys/syscall.h>
extern unsigned long strlen(const char *s);
extern void *memcpy(void *d, const void *s, unsigned long n);

static void out(const char *s){ (void)write(1,s,strlen(s)); }

/* Minimal cc wrapper: defaults to tcc + musl sysroot paths. */
int main(int argc, char **argv, char **envp) {
    char *nargv[64];
    int n = 0;
    nargv[n++] = (char*)"/bin/tcc";
    nargv[n++] = (char*)"-B/lib/tcc";
    nargv[n++] = (char*)"-I/usr/include";
    nargv[n++] = (char*)"-L/usr/lib";
    nargv[n++] = (char*)"-L/usr/lib64";
    for (int i = 1; i < argc && n < 62; i++) nargv[n++] = argv[i];
    nargv[n] = 0;
    execve("/bin/tcc", nargv, envp);
    out("cc: failed to exec /bin/tcc\n");
    return 127;
}
