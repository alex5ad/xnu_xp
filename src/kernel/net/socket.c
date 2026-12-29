/**
 * @file
 * xnu_xp: BSD socket syscall wrapper over lwIP.
 *
 * lwIP socket fds are offset by SOCK_FD_BASE to avoid colliding with
 * xnu_xp's VFS fd table (stdin/stdout/stderr, files, pipes, etc.).
 */

#include <kernel/proc.h>
#include <kernel/serial.h>

#include "lwip/sockets.h"
#include "lwip/netif.h"
#include "lwip/ip_addr.h"
#include "lwip/err.h"

extern void *memset(void *dst, int c, size_t n);

#define SOCK_FD_BASE 128

static int sock_to_lwip(int fd) {
    if (fd < SOCK_FD_BASE) return -1;
    return fd - SOCK_FD_BASE;
}
static int lwip_to_sock(int lwip_fd) {
    if (lwip_fd < 0) return lwip_fd;
    return lwip_fd + SOCK_FD_BASE;
}

/* int socket(int domain, int type, int protocol) */
uint64_t sys_sock_socket(uint64_t domain, uint64_t type,
                                uint64_t protocol) {
    int lwip_fd = lwip_socket((int)domain, (int)type, (int)protocol);
    if (lwip_fd < 0) return (uint64_t)-EIO;
    return (uint64_t)lwip_to_sock(lwip_fd);
}

/* int connect(int sockfd, const struct sockaddr *addr, socklen_t addrlen) */
uint64_t sys_sock_connect(uint64_t sockfd, uint64_t addr, uint64_t addrlen) {
    int lwip_fd = sock_to_lwip((int)sockfd);
    if (lwip_fd < 0) return (uint64_t)-EBADF;
    int rc = lwip_connect(lwip_fd, (const struct sockaddr *)(uintptr_t)addr,
                          (socklen_t)addrlen);
    if (rc < 0) return (uint64_t)-EIO;
    return (uint64_t)rc;
}

/* int bind(int sockfd, const struct sockaddr *addr, socklen_t addrlen) */
uint64_t sys_sock_bind(uint64_t sockfd, uint64_t addr, uint64_t addrlen) {
    int lwip_fd = sock_to_lwip((int)sockfd);
    if (lwip_fd < 0) return (uint64_t)-EBADF;
    int rc = lwip_bind(lwip_fd, (const struct sockaddr *)(uintptr_t)addr,
                       (socklen_t)addrlen);
    if (rc < 0) return (uint64_t)-EIO;
    return (uint64_t)rc;
}

/* int listen(int sockfd, int backlog) */
uint64_t sys_sock_listen(uint64_t sockfd, uint64_t backlog) {
    int lwip_fd = sock_to_lwip((int)sockfd);
    if (lwip_fd < 0) return (uint64_t)-EBADF;
    int rc = lwip_listen(lwip_fd, (int)backlog);
    if (rc < 0) return (uint64_t)-EIO;
    return (uint64_t)rc;
}

/* int accept(int sockfd, struct sockaddr *addr, socklen_t *addrlen) */
uint64_t sys_sock_accept(uint64_t sockfd, uint64_t addr, uint64_t addrlen) {
    int lwip_fd = sock_to_lwip((int)sockfd);
    if (lwip_fd < 0) return (uint64_t)-EBADF;
    struct sockaddr sa;
    socklen_t salen = sizeof(sa);
    memset(&sa, 0, sizeof(sa));
    int new_fd = lwip_accept(lwip_fd, addr ? (struct sockaddr *)(uintptr_t)addr : NULL,
                             addrlen ? (socklen_t *)(uintptr_t)addrlen : &salen);
    if (new_fd < 0) return (uint64_t)-EIO;
    return (uint64_t)lwip_to_sock(new_fd);
}

/* ssize_t sendto(int sockfd, const void *buf, size_t len, int flags,
 *                const struct sockaddr *dest_addr, socklen_t addrlen) */
uint64_t sys_sock_sendto(uint64_t sockfd, uint64_t buf, uint64_t len,
                                uint64_t flags, uint64_t dest, uint64_t destlen) {
    int lwip_fd = sock_to_lwip((int)sockfd);
    if (lwip_fd < 0) return (uint64_t)-EBADF;
    ssize_t rc = lwip_sendto(lwip_fd, (const void *)(uintptr_t)buf,
                             (size_t)len, (int)flags,
                             dest ? (const struct sockaddr *)(uintptr_t)dest : NULL,
                             dest ? (socklen_t)destlen : 0);
    if (rc < 0) return (uint64_t)-EIO;
    return (uint64_t)rc;
}

/* ssize_t recvfrom(int sockfd, void *buf, size_t len, int flags,
 *                  struct sockaddr *src_addr, socklen_t *addrlen) */
uint64_t sys_sock_recvfrom(uint64_t sockfd, uint64_t buf, uint64_t len,
                                  uint64_t flags, uint64_t src, uint64_t srcaddrlen) {
    int lwip_fd = sock_to_lwip((int)sockfd);
    if (lwip_fd < 0) return (uint64_t)-EBADF;
    struct sockaddr sa;
    socklen_t salen = sizeof(sa);
    memset(&sa, 0, sizeof(sa));
    ssize_t rc = lwip_recvfrom(lwip_fd, (void *)(uintptr_t)buf, (size_t)len,
                               (int)flags,
                               src ? (struct sockaddr *)(uintptr_t)src : NULL,
                               srcaddrlen ? (socklen_t *)(uintptr_t)srcaddrlen : &salen);
    if (rc < 0) return (uint64_t)-EIO;
    return (uint64_t)rc;
}

/* int close(int fd) - intercept socket fds */
uint64_t sys_sock_close(uint64_t fd) {
    if (fd >= SOCK_FD_BASE) {
        int lwip_fd = sock_to_lwip((int)fd);
        int rc = lwip_close(lwip_fd);
        if (rc < 0) return (uint64_t)-EIO;
        return (uint64_t)rc;
    }
    return (uint64_t)-1; /* not a socket, let VFS handle it */
}

/* int ioctl(int fd, unsigned long request, ...) - stub for sockets */
uint64_t sys_sock_ioctl(uint64_t fd, uint64_t request, uint64_t arg) {
    (void)fd; (void)request; (void)arg;
    return (uint64_t)-ENOSYS;
}
