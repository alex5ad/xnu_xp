/* Static musl test program: exercises write/printf through musl's libc. */
#include <stdio.h>

int main(void) {
    printf("musl static hello\n");
    return 0;
}
