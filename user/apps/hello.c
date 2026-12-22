#include <sys/syscall.h>

extern size_t strlen(const char *s);

static void puts1(const char *s) {
    (void)write(1, s, strlen(s));
}

/* Bare-bones userspace: print, open/read a file from the initramfs, exit. */
int main(void) {
    puts1("[hello] bare-bones userspace\n");

    long fd = open("/etc/hello.txt", O_RDONLY, 0);
    if (fd < 0) {
        puts1("[hello] open failed\n");
        return 1;
    }
    char buf[64];
    long n = read((int)fd, buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = 0;
        puts1("[hello] file: ");
        puts1(buf);
    } else {
        puts1("[hello] read failed\n");
    }
    close((int)fd);
    return 0;
}
