#include <stddef.h>
#include <stdint.h>

size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

void *memcpy(void *d, const void *s, size_t n) {
    unsigned char *p = (unsigned char *)d;
    const unsigned char *q = (const unsigned char *)s;
    for (size_t i = 0; i < n; i++) p[i] = q[i];
    return d;
}

void *memset(void *d, int c, size_t n) {
    unsigned char *p = (unsigned char *)d;
    for (size_t i = 0; i < n; i++) p[i] = (unsigned char)c;
    return d;
}


int errno = 0;

char *getenv(const char *name) {
    (void)name;
    return (void*)0; /* minimal: no stored envp yet */
}
