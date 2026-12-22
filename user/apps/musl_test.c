/* Static musl test program: calls write() through musl's libc. */
#include <unistd.h>

int main(void) {
    const char msg[] = "musl static hello\n";
    write(1, msg, sizeof(msg) - 1);
    return 0;
}
