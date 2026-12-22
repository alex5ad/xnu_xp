extern "C" {
    long write(int fd, const void *buf, unsigned long len);
    void exit(int status);
    int getpid(void);
    unsigned long strlen(const char *s);
    long execve(const char *path, char *const argv[], char *const envp[]);
}

static void puts1(const char *s) {
    (void)write(1, s, strlen(s));
}

class Greeter {
public:
    void say() const {
        puts1("[init] hello from ObjC++ userspace\n");
    }
};

extern "C" int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    Greeter g;
    g.say();

    (void)getpid();
    puts1("[init] pid=1\n");

    char init_path[] = "/bin/abi_test";
    char *init_argv[] = {init_path, 0};
    (void)execve(init_path, init_argv, 0);
    puts1("[init] execve failed\n");
    exit(1);
    return 1;
}
