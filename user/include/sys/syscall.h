#pragma once
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

extern int errno;
unsigned long strlen(const char *s);
void *memcpy(void *d, const void *s, unsigned long n);
void *memset(void *d, int c, unsigned long n);
int memcmp(const void *a, const void *b, unsigned long n);
char *getenv(const char *name);
int setenv(const char *name, const char *value, int overwrite);
int putenv(char *s);
int printf(const char *fmt, ...);
int snprintf(char *buf, unsigned long size, const char *fmt, ...);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, unsigned long n);
char *strcpy(char *d, const char *s);
char *strncpy(char *d, const char *s, unsigned long n);
char *strchr(const char *s, int c);
int memcmp(const void *a, const void *b, unsigned long n);
void *memmove(void *d, const void *s, unsigned long n);
void *malloc(unsigned long n);
void free(void *p);
void *calloc(unsigned long n, unsigned long sz);
void *realloc(void *p, unsigned long n);

#define SYS_getpid 39
#define SYS_clone 56
#define SYS_vfork 58
#define SYS_execve 59
#define SYS_exit 60
#define SYS_wait4 61
#define SYS_kill 62
#define SYS_rt_sigaction 13
#define SYS_rt_sigprocmask 14
#define SYS_rt_sigreturn 15
#define SYS_brk 12
#define SYS_write 1
#define SYS_mmap 9
#define SYS_open 2
#define SYS_openat 257
#define SYS_close 3
#define SYS_stat 4
#define SYS_lstat 6
#define SYS_poll 7
#define SYS_read 0
#define SYS_lseek 8
#define SYS_fstat 5
#define SYS_newfstatat 262
#define SYS_dup 32
#define SYS_dup2 33
#define SYS_dup3 292
#define SYS_fcntl 72
#define SYS_ioctl 16
#define SYS_pread64 17
#define SYS_pwrite64 18
#define SYS_readv 19
#define SYS_writev 20
#define SYS_access 21
#define SYS_faccessat 269
#define SYS_getcwd 79
#define SYS_chdir 80
#define SYS_getdents64 217
#define SYS_uname 63
#define SYS_getrandom 318
#define SYS_sysinfo 99
#define SYS_clock_gettime 228
#define SYS_exit_group 231
#define SYS_nanosleep 35
#define SYS_pipe 22
#define SYS_pipe2 293
#define SYS_mkdir 83
#define SYS_symlink 88
#define SYS_readlink 89
#define SYS_rmdir 84
#define SYS_unlink 87
#define SYS_rename 82
#define AT_FDCWD (-100)
#define AT_EMPTY_PATH 0x1000
#define O_RDONLY 00000000
#define O_WRONLY 00000001
#define O_RDWR 00000002
#define O_CREAT 00000100
#define O_TRUNC 00001000
#define O_APPEND 00002000
#define O_NONBLOCK 00004000
#define O_DIRECTORY 00200000
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define F_OK 0
#define R_OK 4
#define W_OK 2
#define X_OK 1
#define DT_UNKNOWN 0
#define DT_DIR 4
#define DT_REG 8
#define SYS_mprotect 10
#define SYS_munmap 11
#define PROT_READ  0x1
#define PROT_WRITE 0x2
#define PROT_EXEC  0x4
#define MAP_SHARED  0x01
#define MAP_PRIVATE 0x02
#define MAP_FIXED   0x10
#define MAP_ANONYMOUS 0x20
#define SIGUSR1 10
#define SA_RESTORER 0x04000000ULL

long write(int fd, const void *buf, size_t len);
void exit(int status) __attribute__((noreturn));
void _exit(int status) __attribute__((noreturn));
int getpid(void);
void *brk(void *addr);
long execve(const char *path, char *const argv[], char *const envp[]);
long open(const char *path, int flags, ...);
int close(int fd);
long read(int fd, void *buf, unsigned long len);
long lseek(int fd, long off, int whence);
void *mmap(void *addr, unsigned long len, int prot, int flags, int fd, unsigned long off);
long munmap(void *addr, unsigned long len);

struct pollfd {
    int fd;
    short events;
    short revents;
};
#define POLLIN 0x001
#define POLLOUT 0x004
#define POLLERR 0x008
#define POLLHUP 0x010

/* Linux x86_64 struct stat (144 bytes). */
struct stat64 {
    unsigned long st_dev;
    unsigned long st_ino;
    unsigned long st_nlink;
    unsigned int st_mode;
    unsigned int st_uid;
    unsigned int st_gid;
    unsigned int st_pad0;
    unsigned long st_rdev;
    unsigned long st_size;
    unsigned long st_blksize;
    unsigned long st_blocks;
    long st_atime;
    unsigned long st_atime_nsec;
    long st_mtime;
    unsigned long st_mtime_nsec;
    long st_ctime;
    unsigned long st_ctime_nsec;
    unsigned long st_unused[3];
};

long syscall0(long nr);
long syscall1(long nr, long a1);
long syscall2(long nr, long a1, long a2);
long syscall3(long nr, long a1, long a2, long a3);
long syscall4(long nr, long a1, long a2, long a3, long a4);
long syscall5(long nr, long a1, long a2, long a3, long a4, long a5);
long syscall6(long nr, long a1, long a2, long a3, long a4, long a5, long a6);

void sigrestorer(void);

struct user_sigaction {
    void (*handler)(int);
    unsigned long flags;
    void (*restorer)(void);
    unsigned long mask;
};

#ifdef __cplusplus
}
#endif
