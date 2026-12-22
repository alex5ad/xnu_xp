#include <sys/syscall.h>
extern unsigned long strlen(const char *s);
static void out(const char *s){ (void)write(1,s,strlen(s)); }
int main(int argc, char **argv, char **envp) {
    /* Scaffold: use packaged native C++ compiler if present; fallback message. */
    char *paths[] = {(char*)"/bin/g++", (char*)"/bin/clang++", (char*)"/usr/bin/g++", (char*)"/usr/bin/clang++", 0};
    for (int i = 0; paths[i]; i++) { argv[0]=paths[i]; execve(paths[i], argv, envp); }
    (void)argc;
    out("c++: no native C++ compiler packaged in this image\n");
    out("hint: build/run a static g++/clang++ under Linux-compat and package it as /bin/g++\n");
    return 127;
}
