#include <sys/syscall.h>

static void write_all(int fd, const char *buf, long n) {
    while (n > 0) {
        long w = write(fd, buf, (unsigned long)n);
        if (w <= 0) return;
        buf += w;
        n -= w;
    }
}

static int cat_fd(int fd) {
    char buf[512];
    for (;;) {
        long n = read(fd, buf, sizeof(buf));
        if (n == 0) return 0;
        if (n < 0) return 1;
        write_all(1, buf, n);
    }
}

int main(int argc, char **argv) {
    if (argc < 2) return cat_fd(0);
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        long fd = open(argv[i], O_RDONLY, 0);
        if (fd < 0) {
            const char *msg = "cat: cannot open ";
            write_all(2, msg, 17);
            const char *p = argv[i];
            unsigned long n = 0; while (p[n]) n++;
            write_all(2, p, (long)n);
            write_all(2, "\n", 1);
            rc = 1;
            continue;
        }
        if (cat_fd((int)fd) != 0) rc = 1;
        close((int)fd);
    }
    return rc;
}
