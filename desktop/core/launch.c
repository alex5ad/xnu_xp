// launch command: launch applications without specifying paths
// Freestanding kernel component

#include <kernel/types.h>

/* Simple PATH-based launch (stub) */
int launch_main(int argc, char **argv) {
    (void)argc; (void)argv;
    return 0;
}

/* sys_launch: syscall entry point */
uint64_t sys_launch(struct task *t, struct user_context *f) {
    (void)t; (void)f;
    return 0;
}

