#include <sys/syscall.h>

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (i > 1) (void)write(1, " ", 1);
        const char *s = argv[i];
        unsigned long n = 0;
        while (s[n]) n++;
        (void)write(1, s, n);
    }
    (void)write(1, "\n", 1);
    return 0;
}
