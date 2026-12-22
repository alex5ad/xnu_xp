#include <sys/syscall.h>

static void puts1(const char *s) {
    unsigned long n = 0; while (s[n]) n++;
    (void)write(1, s, n);
}

int main(int argc, char **argv, char **envp) {
    (void)argc; (void)argv;
    if (envp) {
        for (char **e = envp; *e; e++) {
            puts1(*e);
            puts1("\n");
        }
    }
    return 0;
}
