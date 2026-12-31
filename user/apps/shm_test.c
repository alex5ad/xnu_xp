/*
 * shm_test.c - POSIX shared-memory (/dev/shm, shmfs) validation.
 *
 * Covers:
 *   1. create + ftruncate + MAP_SHARED mmap,
 *   2. same-process aliasing of two mappings of one object,
 *   3. cross-process sharing through fork() (external PTE frames are
 *      shared by the cloned address space),
 *   4. munmap/close/reopen persistence,
 *   5. unlink cleanup.
 *
 * Build with the musl cross toolchain (see Makefile SHM_TEST).
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/wait.h>

#define SHM_NAME "/dev/shm/xnu_shm_test"
#define SHM_SIZE 4096
#define MAGIC    "xnu-shm-ok"

static int failures;

#define CHECK(cond, msg) do {                                  \
        if (cond) { printf("  ok: %s\n", msg); }               \
        else { printf("  FAIL: %s (errno=%d)\n", msg, errno);  \
               failures++; }                                   \
        fflush(stdout);                                        \
    } while (0)

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("== shmfs /dev/shm test ==\n");

    int fd = open(SHM_NAME, O_CREAT | O_RDWR | O_TRUNC, 0600);
    CHECK(fd >= 0, "open(O_CREAT|O_RDWR|O_TRUNC)");
    if (fd < 0) { printf("SHM TEST ABORT\n"); return 1; }

    CHECK(ftruncate(fd, SHM_SIZE) == 0, "ftruncate to 4096");

    char *p = mmap(NULL, SHM_SIZE, PROT_READ | PROT_WRITE,
                   MAP_SHARED, fd, 0);
    CHECK(p != MAP_FAILED, "first MAP_SHARED mmap");
    if (p == MAP_FAILED) { close(fd); return 1; }

    char *q = mmap(NULL, SHM_SIZE, PROT_READ | PROT_WRITE,
                   MAP_SHARED, fd, 0);
    CHECK(q != MAP_FAILED, "second MAP_SHARED alias mmap");

    strcpy(p, MAGIC);
    if (q != MAP_FAILED)
        CHECK(strcmp(q, MAGIC) == 0, "same-process mappings alias");

    /* Cross-process: fork clones the address space; external (shm) frames
     * must be shared rather than copied. */
    pid_t pid = fork();
    if (pid == 0) {
        /* Child: inherited mapping. */
        strcpy(p + 128, "child-was-here");
        /* Child: fresh open + mmap of the same object. */
        int cfd = open(SHM_NAME, O_RDWR);
        if (cfd >= 0) {
            char *c = mmap(NULL, SHM_SIZE, PROT_READ | PROT_WRITE,
                           MAP_SHARED, cfd, 0);
            if (c != MAP_FAILED) {
                strcpy(c + 256, "child-fresh-map");
                munmap(c, SHM_SIZE);
            }
            close(cfd);
        }
        _exit(0);
    }
    CHECK(pid > 0, "fork() shared-memory child");

    int status = 0;
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
          "child exited with code 0");
    CHECK(strcmp(p + 128, "child-was-here") == 0,
          "fork-shared write visible to parent");
    CHECK(strcmp(p + 256, "child-fresh-map") == 0,
          "child's fresh mmap write visible to parent");

    if (q != MAP_FAILED) munmap(q, SHM_SIZE);
    munmap(p, SHM_SIZE);
    close(fd);

    /* Reopen read-only and verify persistence after full unmap/close. */
    fd = open(SHM_NAME, O_RDONLY);
    CHECK(fd >= 0, "reopen object O_RDONLY");
    if (fd >= 0) {
        char *r = mmap(NULL, SHM_SIZE, PROT_READ, MAP_SHARED, fd, 0);
        CHECK(r != MAP_FAILED, "read-only shared mmap");
        if (r != MAP_FAILED) {
            CHECK(strcmp(r, MAGIC) == 0, "magic persisted across unmap");
            CHECK(strcmp(r + 128, "child-was-here") == 0,
                  "child data persisted across unmap");
            munmap(r, SHM_SIZE);
        }
        close(fd);
    }

    CHECK(unlink(SHM_NAME) == 0, "unlink shm object");

    if (failures) {
        printf("SHM TEST FAILED: %d check(s)\n", failures);
        return 1;
    }
    printf("SHM TEST PASSED\n");
    return 0;
}
