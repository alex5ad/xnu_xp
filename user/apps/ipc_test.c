/*
 * ipc_test.c - hybrid-kernel IPC substrate validation (phase 2).
 *
 * Uses the xnu_xp extension syscalls 444-452 directly (see
 * src/kernel/include/kernel/ipc.h for the kernel ABI):
 *
 *   1. endpoint create + non-blocking empty recv (EAGAIN);
 *   2. self send/recv with sender attribution;
 *   3. page-grant create/info/owner-map;
 *   4. fork(): child inherits the endpoint handles (capability clone),
 *      receives a grant token in an IPC message, rejects a bogus token,
 *      maps the grant by token and writes to it;
 *   5. parent observes the child's grant write, revokes the grant, and
 *      the child's second token-map fails with EPERM;
 *   6. handle/grant close + double-close rejection.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/wait.h>

#define XNU_SYS_ipc_endpoint_create 444
#define XNU_SYS_ipc_handle_close    445
#define XNU_SYS_ipc_send            446
#define XNU_SYS_ipc_recv            447
#define XNU_SYS_ipc_grant_create    448
#define XNU_SYS_ipc_grant_map       449
#define XNU_SYS_ipc_grant_map_token 450
#define XNU_SYS_ipc_grant_revoke    451
#define XNU_SYS_ipc_grant_info      452

#define IPC_MSG_MAX 256
#define IPC_SEND_NONBLOCK 0x1U
#define IPC_RECV_NONBLOCK 0x1U

struct xnu_ipc_msg {
    uint32_t len;
    uint32_t type;
    int32_t sender_pid;
    uint32_t flags;
    uint8_t data[IPC_MSG_MAX];
};

struct xnu_ipc_grant_info {
    uint64_t token;
    uint64_t len;
    uint32_t max_prot;
    uint32_t owner_pid;
    uint32_t owner_refs;
    uint32_t map_refs;
    uint32_t revoked;
    uint32_t reserved;
};

static int failures;

#define CHECK(cond, msg) do {                                  \
        if (cond) { printf("  ok: %s\n", msg); }               \
        else { printf("  FAIL: %s (errno=%d)\n", msg, errno);  \
               failures++; }                                   \
        fflush(stdout);                                        \
    } while (0)

static long ipc_endpoint_create(void) {
    return syscall(XNU_SYS_ipc_endpoint_create);
}

static long ipc_close(long handle) {
    return syscall(XNU_SYS_ipc_handle_close, handle);
}

static int ipc_send_msg(long handle, uint32_t type, const void *data,
                        uint32_t len, uint32_t flags) {
    struct xnu_ipc_msg msg;
    memset(&msg, 0, sizeof(msg));
    msg.len = len;
    msg.type = type;
    if (len && data) memcpy(msg.data, data, len);
    long r = syscall(XNU_SYS_ipc_send, handle, &msg, flags);
    return r < 0 ? -1 : 0;
}

static int ipc_recv_msg(long handle, struct xnu_ipc_msg *msg,
                        uint32_t flags) {
    memset(msg, 0, sizeof(*msg));
    long r = syscall(XNU_SYS_ipc_recv, handle, msg, flags);
    return r < 0 ? -1 : 0;
}

static long ipc_grant_create(uint64_t len, uint32_t prot) {
    return syscall(XNU_SYS_ipc_grant_create, len, prot);
}

static long ipc_grant_map(long handle, uint64_t len, int prot) {
    return syscall(XNU_SYS_ipc_grant_map, handle, 0ULL, len, prot);
}

static long ipc_grant_map_token(uint64_t token, uint64_t len, int prot) {
    return syscall(XNU_SYS_ipc_grant_map_token, token, 0ULL, len, prot);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("== hybrid IPC phase-2 test ==\n");

    /* Two mailboxes: requests parent->child and acks child->parent.  A
     * single shared FIFO would let the parent's ack recv dequeue its own
     * token message before the child is scheduled. */
    long ep = ipc_endpoint_create();
    long ack_ep = ipc_endpoint_create();
    CHECK(ep > 0 && ack_ep > 0, "endpoint create returns handles");
    if (ep <= 0 || ack_ep <= 0) { printf("IPC TEST ABORT\n"); return 1; }

    struct xnu_ipc_msg msg;
    errno = 0;
    CHECK(ipc_recv_msg(ep, &msg, IPC_RECV_NONBLOCK) < 0 && errno == EAGAIN,
          "non-blocking recv on empty endpoint gives EAGAIN");

    CHECK(ipc_send_msg(ep, 0x11, "self-msg", 8, 0) == 0,
          "self send");
    CHECK(ipc_recv_msg(ep, &msg, 0) == 0 &&
          msg.type == 0x11 && msg.len == 8 &&
          memcmp(msg.data, "self-msg", 8) == 0 &&
          msg.sender_pid == getpid(),
          "self recv with sender attribution");

    errno = 0;
    CHECK(ipc_send_msg(0, 0x12, "x", 1, 0) < 0 && errno == EBADF,
          "send on invalid handle gives EBADF");

    long gh = ipc_grant_create(4096, PROT_READ | PROT_WRITE);
    CHECK(gh > 0, "grant create returns a handle");
    if (gh <= 0) { printf("IPC TEST ABORT\n"); return 1; }

    struct xnu_ipc_grant_info info;
    memset(&info, 0, sizeof(info));
    errno = 0;
    CHECK(syscall(XNU_SYS_ipc_grant_info, gh, &info) == 0 &&
          info.token != 0 && info.len == 4096 &&
          info.max_prot == (PROT_READ | PROT_WRITE) &&
          info.owner_pid == (uint32_t)getpid(),
          "grant info exposes token/length/prot");

    errno = 0;
    long mapr = ipc_grant_map(gh, 4096, PROT_READ | PROT_WRITE);
    CHECK(mapr > 0, "owner maps grant");
    if (mapr <= 0) { printf("IPC TEST ABORT\n"); return 1; }
    char *grant = (char *)(uintptr_t)mapr;
    strcpy(grant, "grant-payload");

    pid_t pid = fork();
    if (pid == 0) {
        /* Child: handle table was cloned by fork. */
        int bad = 0;
        struct xnu_ipc_msg cmsg;
        if (ipc_recv_msg(ep, &cmsg, 0) != 0 || cmsg.type != 0x21 ||
            cmsg.sender_pid <= 0) {
            _exit(10);
        }
        uint64_t token = 0;
        memcpy(&token, cmsg.data, sizeof(token));

        errno = 0;
        long bogus = ipc_grant_map_token(token ^ 1ULL, 4096,
                                         PROT_READ | PROT_WRITE);
        if (bogus > 0 || (errno != EPERM && errno != ENOENT)) bad = 20;

        long cr = ipc_grant_map_token(token, 4096, PROT_READ | PROT_WRITE);
        if (cr <= 0) _exit(bad ? bad : 11);
        char *cgrant = (char *)(uintptr_t)cr;
        if (strcmp(cgrant, "grant-payload") != 0) bad = 21;
        strcpy(cgrant + 128, "child-wrote-grant");
        if (ipc_send_msg(ack_ep, 0x22, "ack", 3, 0) != 0) bad = 22;
        munmap(cgrant, 4096);

        /* Parent revokes before this second token message. */
        if (ipc_recv_msg(ep, &cmsg, 0) != 0 || cmsg.type != 0x23) {
            _exit(bad ? bad : 12);
        }
        memcpy(&token, cmsg.data, sizeof(token));
        errno = 0;
        long after = ipc_grant_map_token(token, 4096, PROT_READ);
        if (after > 0 || errno != EPERM) bad = 23;
        _exit(bad);
    }
    CHECK(pid > 0, "fork() IPC child");

    uint64_t token = info.token;
    CHECK(ipc_send_msg(ep, 0x21, &token, sizeof(token), 0) == 0,
          "parent sends grant token");

    CHECK(ipc_recv_msg(ack_ep, &msg, 0) == 0 && msg.type == 0x22 &&
          msg.len == 3 && memcmp(msg.data, "ack", 3) == 0 &&
          msg.sender_pid == pid,
          "child ack over endpoint");
    CHECK(strcmp(grant + 128, "child-wrote-grant") == 0,
          "child token-mapping write visible in owner mapping");

    CHECK(syscall(XNU_SYS_ipc_grant_revoke, gh) == 0, "grant revoke");
    CHECK(ipc_send_msg(ep, 0x23, &token, sizeof(token), 0) == 0,
          "parent re-sends revoked token");

    int status = 0;
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
          "child observed revocation and exited 0");

    errno = 0;
    long after = ipc_grant_map_token(token, 4096, PROT_READ);
    CHECK(after < 0 && errno == EPERM,
          "revoked token cannot map in parent either");

    CHECK(munmap(grant, 4096) == 0, "owner unmaps grant");
    CHECK(ipc_close(gh) == 0, "grant handle close");
    CHECK(ipc_close(ep) == 0, "request endpoint handle close");
    CHECK(ipc_close(ack_ep) == 0, "ack endpoint handle close");

    errno = 0;
    CHECK(ipc_close(ep) < 0 && errno == EBADF,
          "double close rejected with EBADF");

    if (failures) {
        printf("IPC TEST FAILED: %d check(s)\n", failures);
        return 1;
    }
    printf("IPC TEST PASSED\n");
    return 0;
}
