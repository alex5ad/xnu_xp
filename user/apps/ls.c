#include <sys/syscall.h>

struct dirent64 {
    unsigned long d_ino;
    long d_off;
    unsigned short d_reclen;
    unsigned char d_type;
    char d_name[];
};

static void puts1(const char *s) {
    unsigned long n = 0; while (s[n]) n++;
    (void)write(1, s, n);
}

static void list_one(const char *path) {
    long fd = open(path, O_RDONLY | O_DIRECTORY, 0);
    if (fd < 0) {
        puts1("ls: cannot open ");
        puts1(path);
        puts1("\n");
        return;
    }
    char buf[1024];
    for (;;) {
        long n = syscall3(SYS_getdents64, fd, (long)buf, (long)sizeof(buf));
        if (n <= 0) break;
        long off = 0;
        while (off < n) {
            struct dirent64 *d = (struct dirent64 *)(buf + off);
            if (d->d_reclen == 0) break;
            puts1(d->d_name);
            if (d->d_type == DT_DIR) puts1("/");
            puts1("\n");
            off += d->d_reclen;
        }
    }
    close((int)fd);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        list_one(".");
        return 0;
    }
    for (int i = 1; i < argc; i++) list_one(argv[i]);
    return 0;
}
