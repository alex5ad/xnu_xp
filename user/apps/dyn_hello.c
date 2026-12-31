/*
 * dyn_hello.c - dynamically linked musl smoke test.
 *
 * Built WITHOUT -static, so the ELF carries a PT_INTERP pointing at
 * /lib/ld-musl-x86_64.so.1.  The kernel's ELF loader maps the interpreter
 * at ELF_INTERP_BIAS and transfers to it; ld.so then loads this binary and
 * resolves printf from libc.  Kept in the repo (previously a /tmp scratch
 * file) so `make image-user` is reproducible.
 */
#include <stdio.h>

int main(void) {
    printf("dynamic musl hello from ld.so\n");
    return 0;
}
