#include <sys/syscall.h>

extern size_t strlen(const char *s);

static void puts1(const char *s) {
    (void)write(1, s, strlen(s));
}

static unsigned char imgbuf[65536];

static void signal_handler(int sig) {
    (void)sig;
    puts1("[abi] signal handler ran\n");
}


static int memeq(const char *a, const char *b, unsigned long n) {
    for (unsigned long i = 0; i < n; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

static int contains(const char *buf, long n, const char *needle) {
    long nl = (long)strlen(needle);
    if (nl == 0 || n < nl) return 0;
    for (long i = 0; i + nl <= n; i++)
        if (memeq(buf + i, needle, (unsigned long)nl)) return 1;
    return 0;
}

int main(void) {
    puts1("[abi] static ELF entry\n");

    /* mmap: anonymous R|W mapping, touch it, mprotect, munmap. */
    long map = syscall6(SYS_mmap, 0, 4096, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, 0, 0);
    if (map < 0) {
        puts1("[abi] mmap failed\n");
    } else {
        char *mem = (char *)map;
        mem[0] = 0x5A;
        mem[1] = 0xA5;
        if ((unsigned char)mem[0] == 0x5A && (unsigned char)mem[1] == 0xA5)
            puts1("[abi] mmap write ok\n");
        else
            puts1("[abi] mmap verify failed\n");

        /* W^X: R|W|X must be rejected. */
        long r = syscall3(SYS_mprotect, map, 4096,
                          PROT_READ | PROT_WRITE | PROT_EXEC);
        if (r < 0)
            puts1("[abi] mprotect W^X rejected ok\n");
        else
            puts1("[abi] mprotect W^X failed\n");

        /* mprotect can drop W (leaving R), then add X (RX). */
        r = syscall3(SYS_mprotect, map, 4096, PROT_READ);
        if (r < 0)
            puts1("[abi] mprotect strip W failed\n");
        else {
            r = syscall3(SYS_mprotect, map, 4096, PROT_READ | PROT_EXEC);
            if (r < 0)
                puts1("[abi] mprotect add X failed\n");
            else
                puts1("[abi] mprotect prot ok\n");
        }

        syscall2(SYS_munmap, map, 4096);
        puts1("[abi] munmap ok\n");
    }

    /* brk: query the current break, then extend it. */
    long cur = syscall1(SYS_brk, 0);
    long nxt = syscall1(SYS_brk, (long)((char *)cur + 4096));
    if (nxt == (long)((char *)cur + 4096))
        puts1("[abi] brk extend ok\n");
    else
        puts1("[abi] brk extend failed\n");


    /* ---- M3 VFS/file tests ---- */
    {
        char buf[256];
        struct stat64 st;
        long n = -1;
        long fd = open("/etc/hello.txt", O_RDONLY, 0);
        if (fd < 0) {
            puts1("[m3] file open failed\n");
        } else {
            n = read((int)fd, buf, sizeof(buf));
            puts1(n == 21 && memeq(buf, "hello from initramfs\n", 21)
                      ? "[m3] file read ok\n" : "[m3] file read failed\n");
            long r = lseek((int)fd, 0, SEEK_SET);
            n = read((int)fd, buf, 1);
            puts1(r == 0 && n == 1 && buf[0] == 'h'
                      ? "[m3] file lseek ok\n" : "[m3] file lseek failed\n");
            r = fstat((int)fd, &st);
            puts1(r == 0 && st.st_size == 21
                      ? "[m3] file fstat ok\n" : "[m3] file fstat failed\n");
            close((int)fd);
            n = read((int)fd, buf, 1);
            puts1(n < 0 ? "[m3] file close ok\n" : "[m3] file close failed\n");
        }
        long a1 = access("/etc/hello.txt", F_OK);
        long a2 = access("/no-such-file", F_OK);
        puts1(a1 == 0 && a2 < 0 ? "[m3] access ok\n" : "[m3] access failed\n");

        long dfd = open("/dev/null", O_WRONLY, 0);
        long w = dfd >= 0 ? write((int)dfd, "x", 1) : -1;
        if (dfd >= 0) close((int)dfd);
        puts1(w == 1 ? "[m3] dev null ok\n" : "[m3] dev null failed\n");

        dfd = open("/dev/zero", O_RDONLY, 0);
        n = dfd >= 0 ? read((int)dfd, buf, 4) : -1;
        int zeros = n == 4 && buf[0] == 0 && buf[1] == 0 && buf[2] == 0 && buf[3] == 0;
        if (dfd >= 0) close((int)dfd);
        puts1(zeros ? "[m3] dev zero ok\n" : "[m3] dev zero failed\n");

        dfd = open("/dev/full", O_WRONLY, 0);
        w = dfd >= 0 ? write((int)dfd, "x", 1) : 0;
        if (dfd >= 0) close((int)dfd);
        puts1(w < 0 ? "[m3] dev full ok\n" : "[m3] dev full failed\n");

        dfd = open("/proc/version", O_RDONLY, 0);
        n = dfd >= 0 ? read((int)dfd, buf, sizeof(buf) - 1) : -1;
        int has = n > 0 && contains(buf, n, "xnu-xp");
        if (dfd >= 0) close((int)dfd);
        puts1(has ? "[m3] proc version ok\n" : "[m3] proc version failed\n");

        /* ramfs: create/write/read/dup-shared-offset/unlink under /tmp. */
        fd = open("/tmp/vmtest.txt", O_CREAT | O_RDWR, 0644);
        if (fd < 0) {
            puts1("[m3] ramfs create failed\n");
        } else {
            w = write((int)fd, "M3OK!", 5);
            lseek((int)fd, 0, SEEK_SET);
            n = read((int)fd, buf, sizeof(buf));
            int rd_ok = w == 5 && n == 5 && memeq(buf, "M3OK!", 5);
            long dupfd = syscall1(SYS_dup, fd);
            int sh_ok = 0;
            if (dupfd >= 0) {
                lseek((int)dupfd, 0, SEEK_SET);
                n = read((int)fd, buf, 1); /* shared offset: now at 0 via dup */
                sh_ok = n == 1 && buf[0] == 'M';
                close((int)dupfd);
            }
            long fr = fstat((int)fd, &st);
            puts1(rd_ok ? "[m3] ramfs write/read ok\n" : "[m3] ramfs write/read failed\n");
            puts1(sh_ok ? "[m3] ramfs dup shared ok\n" : "[m3] ramfs dup shared failed\n");
            puts1(fr == 0 && st.st_size == 5 ? "[m3] ramfs fstat ok\n" : "[m3] ramfs fstat failed\n");
            close((int)fd);
            long u = syscall1(SYS_unlink, (long)"/tmp/vmtest.txt");
            long fd2 = open("/tmp/vmtest.txt", O_RDONLY, 0);
            puts1(u == 0 && fd2 < 0 ? "[m3] ramfs unlink ok\n" : "[m3] ramfs unlink failed\n");
        }

        /* Directory listing of / must show mountpoints and initramfs dirs. */
        dfd = open("/", O_RDONLY | O_DIRECTORY, 0);
        n = dfd >= 0 ? syscall3(SYS_getdents64, dfd, (long)buf, sizeof(buf)) : -1;
        int dents_ok = n > 0 && contains(buf, n, "bin") && contains(buf, n, "tmp") &&
                       contains(buf, n, "init");
        if (dfd >= 0) close((int)dfd);
        puts1(dents_ok ? "[m3] getdents ok\n" : "[m3] getdents failed\n");

        /* cwd handling + relative open. */
        char cwd[64];
        long c1 = syscall2(SYS_getcwd, (long)cwd, (long)sizeof(cwd));
        long c2 = syscall1(SYS_chdir, (long)"/etc");
        long c3 = syscall2(SYS_getcwd, (long)cwd, (long)sizeof(cwd));
        long rfd = open("hello.txt", O_RDONLY, 0);
        if (rfd >= 0) close((int)rfd);
        long c4 = syscall1(SYS_chdir, (long)"/");
        int cwd_ok = c1 == 2 && c2 == 0 && c3 == 5 && memeq(cwd, "/etc", 4) &&
                     rfd >= 0 && c4 == 0;
        puts1(cwd_ok ? "[m3] cwd ok\n" : "[m3] cwd failed\n");

        /* Pipe round-trip (data present, so no blocking needed). */
        int pfd[2];
        long pr = pipe(pfd);
        long pw = pr == 0 ? write(pfd[1], "P!", 2) : -1;
        long pn = pr == 0 ? read(pfd[0], buf, 2) : -1;
        int pipe_ok = pr == 0 && pw == 2 && pn == 2 && memeq(buf, "P!", 2);
        if (pr == 0) { close(pfd[0]); close(pfd[1]); }
        puts1(pipe_ok ? "[m3] pipe ok\n" : "[m3] pipe failed\n");
    }


    /* ---- M3b extended file tests ---- */
    {
        char buf[256];
        struct stat64 st;
        long fd, n, r;

        /* writev / readv. */
        fd = open("/tmp/iov.txt", O_CREAT | O_RDWR | O_TRUNC, 0644);
        struct { char *b; unsigned long l; } wv[2] = {{"ab", 2}, {"cde", 3}};
        long wn = fd >= 0 ? syscall3(SYS_writev, fd, (long)wv, 2) : -1;
        char rb1[2], rb2[3];
        struct { char *b; unsigned long l; } rv[2] = {{rb1, 2}, {rb2, 3}};
        if (fd >= 0) lseek((int)fd, 0, SEEK_SET);
        long rn = fd >= 0 ? syscall3(SYS_readv, fd, (long)rv, 2) : -1;
        int iov_ok = fd >= 0 && wn == 5 && rn == 5 &&
                     memeq(rb1, "ab", 2) && memeq(rb2, "cde", 3);
        if (fd >= 0) { close((int)fd); syscall1(SYS_unlink, (long)"/tmp/iov.txt"); }
        puts1(iov_ok ? "[m3] iov ok\n" : "[m3] iov failed\n");

        /* pread64 / pwrite64 do not move the file offset. */
        fd = open("/tmp/pp.txt", O_CREAT | O_RDWR | O_TRUNC, 0644);
        if (fd >= 0) { write((int)fd, "0123456789", 10); lseek((int)fd, 0, SEEK_SET); }
        n = fd >= 0 ? syscall4(SYS_pread64, fd, (long)buf, 2, 3) : -1;
        int pread_ok = n == 2 && memeq(buf, "34", 2);
        long pos = fd >= 0 ? lseek((int)fd, 0, SEEK_CUR) : -1;
        r = fd >= 0 ? syscall4(SYS_pwrite64, fd, (long)"XY", 2, 0) : -1;
        if (fd >= 0) lseek((int)fd, 0, SEEK_SET);
        long m = fd >= 0 ? read((int)fd, buf, 10) : -1;
        int pp_ok = fd >= 0 && pread_ok && pos == 0 &&
                    r == 2 && m == 10 && memeq(buf, "XY23456789", 10);
        if (fd >= 0) close((int)fd);
        puts1(pp_ok ? "[m3] pread/pwrite ok\n" : "[m3] pread/pwrite failed\n");

        /* O_APPEND ignores the seek position; O_TRUNC zeroes the file. */
        fd = open("/tmp/pp.txt", O_WRONLY | O_APPEND, 0);
        if (fd >= 0) { lseek((int)fd, 0, SEEK_SET); write((int)fd, "!", 1); }
        long sz = -1;
        if (fd >= 0) { fstat((int)fd, &st); sz = (long)st.st_size; close((int)fd); }
        fd = open("/tmp/pp.txt", O_RDWR | O_TRUNC, 0);
        long sz2 = -1;
        if (fd >= 0) { fstat((int)fd, &st); sz2 = (long)st.st_size; close((int)fd); }
        syscall1(SYS_unlink, (long)"/tmp/pp.txt");
        puts1(fd >= 0 && sz == 11 && sz2 == 0 ? "[m3] append/trunc ok\n"
                                              : "[m3] append/trunc failed\n");

        /* mkdir / rename / rmdir on ramfs; mkdir on a ro mount fails. */
        long mk = syscall2(SYS_mkdir, (long)"/tmp/dir1", 0755);
        long nf = open("/tmp/dir1/f.txt", O_CREAT | O_RDWR, 0644);
        if (nf >= 0) { write((int)nf, "data", 4); close((int)nf); }
        long rn2 = syscall2(SYS_rename, (long)"/tmp/dir1/f.txt", (long)"/tmp/dir1/g.txt");
        long oldf = open("/tmp/dir1/f.txt", O_RDONLY, 0);
        long newf = open("/tmp/dir1/g.txt", O_RDONLY, 0);
        if (newf >= 0) close((int)newf);
        long un = syscall1(SYS_unlink, (long)"/tmp/dir1/g.txt");
        long rd = syscall1(SYS_rmdir, (long)"/tmp/dir1");
        long rd2 = syscall1(SYS_rmdir, (long)"/tmp/dir1");
        long mkro = syscall2(SYS_mkdir, (long)"/nodir", 0755);
        int dir_ok = mk == 0 && rn2 == 0 && oldf < 0 && newf >= 0 && un == 0 &&
                     rd == 0 && rd2 < 0 && mkro < 0;
        if (!dir_ok) {
            puts1("[m3] dir codes mk="); 
            char nb[16]; int ni = 0; long v = mk;
            if (v < 0) { nb[ni++] = '-'; v = -v; }
            char rev[12]; int ri = 0;
            if (v == 0) rev[ri++] = '0';
            while (v) { rev[ri++] = (char)('0' + (v % 10)); v /= 10; }
            while (ri) nb[ni++] = rev[--ri];
            nb[ni] = 0; puts1(nb);
            puts1(" rn="); puts1(rn2 == 0 ? "0" : "E");
            puts1(" oldf<0="); puts1(oldf < 0 ? "1" : "0");
            puts1(" newf>=0="); puts1(newf >= 0 ? "1" : "0");
            puts1(" un="); puts1(un == 0 ? "0" : "E");
            puts1(" rd="); puts1(rd == 0 ? "0" : "E");
            puts1(" rd2<0="); puts1(rd2 < 0 ? "1" : "0");
            puts1(" mkro<0="); puts1(mkro < 0 ? "1" : "0");
            puts1("\n");
        }
        puts1(dir_ok ? "[m3] mkdir/rename/rmdir ok\n" : "[m3] mkdir/rename/rmdir failed\n");

        /* ioctl TCGETS on the console; fcntl F_GETFL on a file. */
        unsigned char tio[36];
        long io = syscall3(SYS_ioctl, 1, 0x5401, (long)tio);
        fd = open("/etc/hello.txt", O_RDONLY, 0);
        long fl = fd >= 0 ? syscall3(SYS_fcntl, fd, 3, 0) : -1;
        if (fd >= 0) close((int)fd);
        puts1(io == 0 && fl >= 0 && (fl & 3) == O_RDONLY ? "[m3] ioctl/fcntl ok\n"
                                                        : "[m3] ioctl/fcntl failed\n");

        /* Error paths. */
        long e1 = open("/init", O_WRONLY, 0);
        long e2 = open("/no-such-file", O_RDONLY, 0);
        long dfd = open("/", O_RDONLY, 0);
        long e3 = dfd >= 0 ? read((int)dfd, buf, 1) : -1;
        if (dfd >= 0) close((int)dfd);
        fd = open("/etc/hello.txt", O_RDONLY, 0);
        long e4 = fd >= 0 ? write((int)fd, "x", 1) : 0;
        if (fd >= 0) close((int)fd);
        long e5 = syscall1(SYS_chdir, (long)"/etc/hello.txt");
        puts1(e1 < 0 && e2 < 0 && e3 < 0 && e4 < 0 && e5 < 0
                  ? "[m3] error paths ok\n" : "[m3] error paths failed\n");

        /* getdents on subdirectories. */
        dfd = open("/dev", O_RDONLY | O_DIRECTORY, 0);
        n = dfd >= 0 ? syscall3(SYS_getdents64, dfd, (long)buf, sizeof(buf)) : -1;
        int dev_ok = n > 0 && contains(buf, n, "null") && contains(buf, n, "console");
        if (dfd >= 0) close((int)dfd);
        dfd = open("/proc", O_RDONLY | O_DIRECTORY, 0);
        n = dfd >= 0 ? syscall3(SYS_getdents64, dfd, (long)buf, sizeof(buf)) : -1;
        int proc_ok = n > 0 && contains(buf, n, "version") && contains(buf, n, "self");
        if (dfd >= 0) close((int)dfd);
        dfd = open("/bin", O_RDONLY | O_DIRECTORY, 0);
        n = dfd >= 0 ? read((int)dfd, buf, 1) : 0; /* dir read must fail */
        int bin_bad = dfd >= 0 && n < 0;
        if (dfd >= 0) {
            /* second call on a fresh fd: list /bin properly */
            close((int)dfd);
            dfd = open("/bin", O_RDONLY | O_DIRECTORY, 0);
        }
        n = dfd >= 0 ? syscall3(SYS_getdents64, dfd, (long)buf, sizeof(buf)) : -1;
        int bin_ok = bin_bad && n > 0 && contains(buf, n, "abi_test") &&
                     contains(buf, n, "hello") && contains(buf, n, "sh");
        if (dfd >= 0) close((int)dfd);
        puts1(dev_ok && proc_ok && bin_ok ? "[m3] getdents dirs ok\n"
                                          : "[m3] getdents dirs failed\n");

        /* Symlinks: create, follow, readlink, lstat type, stat target. */
        long sl = syscall2(SYS_symlink, (long)"/etc/hello.txt", (long)"/tmp/link.txt");
        fd = open("/tmp/link.txt", O_RDONLY, 0);
        n = fd >= 0 ? read((int)fd, buf, sizeof(buf)) : -1;
        if (fd >= 0) close((int)fd);
        int follow_ok = sl == 0 && n == 21 && memeq(buf, "hello from initramfs\n", 21);
        long rl = syscall3(SYS_readlink, (long)"/tmp/link.txt", (long)buf, sizeof(buf));
        int rl_ok = rl == 14 && memeq(buf, "/etc/hello.txt", 14);
        long lst = syscall4(SYS_newfstatat, -100, (long)"/tmp/link.txt",
                            (long)&st, 0x100 /* AT_SYMLINK_NOFOLLOW */);
        int lst_ok = lst == 0 && (st.st_mode & 0170000) == 0120000;
        long fst = syscall2(SYS_stat, (long)"/tmp/link.txt", (long)&st);
        int fst_ok = fst == 0 && (st.st_mode & 0170000) == 0100000;
        syscall1(SYS_unlink, (long)"/tmp/link.txt");
        puts1(follow_ok && rl_ok && lst_ok && fst_ok ? "[m3] symlink ok\n"
                                                     : "[m3] symlink failed\n");

        /* /proc/self/status and readlink(/proc/self). */
        fd = open("/proc/self/status", O_RDONLY, 0);
        n = fd >= 0 ? read((int)fd, buf, sizeof(buf) - 1) : -1;
        int self_ok = n > 0 && contains(buf, n, "Pid:");
        if (fd >= 0) close((int)fd);
        rl = syscall3(SYS_readlink, (long)"/proc/self", (long)buf, sizeof(buf));
        int selfrl_ok = rl > 6 && memeq(buf, "/proc/", 6);
        puts1(self_ok && selfrl_ok ? "[m3] proc self ok\n" : "[m3] proc self failed\n");

        /* openat relative to a directory fd. */
        long dirfd = open("/tmp", O_RDONLY | O_DIRECTORY, 0);
        long afd = dirfd >= 0 ? syscall4(SYS_openat, dirfd, (long)"rel.txt",
                                         O_CREAT | O_RDWR, 0644) : -1;
        if (afd >= 0) { write((int)afd, "rel", 3); close((int)afd); }
        if (dirfd >= 0) close((int)dirfd);
        fd = open("/tmp/rel.txt", O_RDONLY, 0);
        n = fd >= 0 ? read((int)fd, buf, sizeof(buf)) : -1;
        if (fd >= 0) close((int)fd);
        syscall1(SYS_unlink, (long)"/tmp/rel.txt");
        puts1(afd >= 0 && n == 3 && memeq(buf, "rel", 3)
                  ? "[m3] openat ok\n" : "[m3] openat failed\n");

        /* poll: empty pipe not ready, written pipe ready, stdout writable. */
        int pfd[2];
        long pr = pipe(pfd);
        struct pollfd p1[1];
        p1[0].fd = pfd[0]; p1[0].events = POLLIN; p1[0].revents = 0;
        long pempty = pr == 0 ? syscall3(SYS_poll, (long)p1, 1, 0) : -1;
        if (pr == 0) write(pfd[1], "z", 1);
        p1[0].revents = 0;
        long pfull = pr == 0 ? syscall3(SYS_poll, (long)p1, 1, 0) : -1;
        struct pollfd p2[1];
        p2[0].fd = pfd[1]; p2[0].events = POLLOUT; p2[0].revents = 0;
        long pout = pr == 0 ? syscall3(SYS_poll, (long)p2, 1, 0) : -1;
        if (pr == 0) { close(pfd[0]); close(pfd[1]); }
        int poll_ok = pempty == 0 && pfull == 1 && (p1[0].revents & POLLIN) &&
                      pout == 1 && (p2[0].revents & POLLOUT);
        puts1(poll_ok ? "[m3] poll ok\n" : "[m3] poll failed\n");

        /* dup2 redirect stdout into a ramfs file, then restore. */
        long saved = syscall1(SYS_dup, 1);
        long outfd = open("/tmp/redir.txt", O_CREAT | O_RDWR | O_TRUNC, 0644);
        r = outfd >= 0 ? syscall2(SYS_dup2, outfd, 1) : -1;
        if (r == 1) write(1, "redirected-data\n", 16);
        if (saved >= 0) syscall2(SYS_dup2, saved, 1);
        if (outfd >= 0) close((int)outfd);
        if (saved >= 0) close((int)saved);
        fd = open("/tmp/redir.txt", O_RDONLY, 0);
        n = fd >= 0 ? read((int)fd, buf, sizeof(buf) - 1) : -1;
        if (fd >= 0) close((int)fd);
        syscall1(SYS_unlink, (long)"/tmp/redir.txt");
        puts1(n == 16 && memeq(buf, "redirected-data\n", 16)
                  ? "[m3] dup2 redirect ok\n" : "[m3] dup2 redirect failed\n");

        /* Fork inherits open fds with shared offsets. */
        fd = open("/tmp/inherit.txt", O_CREAT | O_RDWR | O_TRUNC, 0644);
        if (fd >= 0) { write((int)fd, "inherit-ok", 10); lseek((int)fd, 0, SEEK_SET); }
        long ipid = fd >= 0 ? syscall1(SYS_clone, 17) : -1;
        if (ipid == 0) {
            long cn = read((int)fd, buf, 10);
            syscall1(SYS_exit, cn == 10 && memeq(buf, "inherit-ok", 10) ? 0 : 3);
        }
        int istatus = 0;
        long ireaped = ipid > 0 ? syscall4(SYS_wait4, ipid, (long)&istatus, 0, 0) : -1;
        if (fd >= 0) close((int)fd);
        syscall1(SYS_unlink, (long)"/tmp/inherit.txt");
        puts1(ireaped == ipid && ((istatus >> 8) & 0xFF) == 0
                  ? "[m3] fork inherit ok\n" : "[m3] fork inherit failed\n");

        /* Copy /bin/hello into ramfs and exec it from there (VFS execve). */
        long sfd = open("/bin/hello", O_RDONLY, 0);
        unsigned long total = 0;
        if (sfd >= 0) {
            for (;;) {
                long chunk = read((int)sfd, (char *)imgbuf + total,
                                  sizeof(imgbuf) - total);
                if (chunk <= 0) break;
                total += (unsigned long)chunk;
            }
            close((int)sfd);
        }
        long dfd2 = open("/tmp/hello2", O_CREAT | O_WRONLY | O_TRUNC, 0755);
        if (dfd2 >= 0) {
            unsigned long off = 0;
            while (off < total) {
                long w = write((int)dfd2, (char *)imgbuf + off, total - off);
                if (w <= 0) break;
                off += (unsigned long)w;
            }
            close((int)dfd2);
        }
        long epid = total > 0 && dfd2 >= 0 ? syscall1(SYS_clone, 17) : -1;
        if (epid == 0) {
            char *const a2[] = {(char *)"/tmp/hello2", (char *)0};
            char *const e2[] = {(char *)0};
            execve("/tmp/hello2", a2, e2);
            syscall1(SYS_exit, 98);
        }
        int estatus = 0;
        long ereaped = epid > 0 ? syscall4(SYS_wait4, epid, (long)&estatus, 0, 0) : -1;
        puts1(ereaped == epid && ((estatus >> 8) & 0xFF) == 0
                  ? "[m3] exec ramfs ok\n" : "[m3] exec ramfs failed\n");
        syscall1(SYS_unlink, (long)"/tmp/hello2");
    }


    /* FAT32 on virtio-blk (skipped cleanly when no device is attached). */
    {
        char buf[256];
        struct stat64 st;
        long fd = open("/fat/kernel.elf", O_RDONLY, 0);
        if (fd < 0) {
            puts1("[m3] fat32 skipped (no device)\n");
        } else {
            long n = read((int)fd, buf, 4);
            int magic = n == 4 && (unsigned char)buf[0] == 0x7f &&
                        buf[1] == 'E' && buf[2] == 'L' && buf[3] == 'F';
            long fr = fstat((int)fd, &st);
            puts1(magic && fr == 0 && st.st_size > 100000
                      ? "[m3] fat32 kernel ok\n" : "[m3] fat32 kernel failed\n");
            close((int)fd);
            fd = open("/fat/EFI/BOOT/BOOTX64.EFI", O_RDONLY, 0);
            n = fd >= 0 ? read((int)fd, buf, 2) : -1;
            puts1(fd >= 0 && n == 2 && buf[0] == 'M' && buf[1] == 'Z'
                      ? "[m3] fat32 efi ok\n" : "[m3] fat32 efi failed\n");
            if (fd >= 0) close((int)fd);
            /* FAT32 is mounted RW (driver supports write/truncate). Verify O_WRONLY opens. */
            long w = open("/fat/kernel.elf", O_WRONLY, 0);
            puts1(w >= 0 ? "[m3] fat32 rw open ok\n" : "[m3] fat32 rw open failed\n");
            if (w >= 0) close((int)w);
            long dfd = open("/fat", O_RDONLY | O_DIRECTORY, 0);
            n = dfd >= 0 ? syscall3(SYS_getdents64, dfd, (long)buf, sizeof(buf)) : -1;
            int dents = n > 0 && contains(buf, n, "kernel.elf") &&
                        contains(buf, n, "efi");
            if (dfd >= 0) close((int)dfd);
            puts1(dents ? "[m3] fat32 dents ok\n" : "[m3] fat32 dents failed\n");
        }
    }

    long pid = syscall1(SYS_clone, 17 /* SIGCHLD */);
    if (pid == 0) {
        puts1("[abi] fork child\n");
        syscall1(SYS_exit, 7);
    }
    int status = 0;
    long reaped = syscall4(SYS_wait4, pid, (long)&status, 0, 0);
    puts1(pid > 0 && reaped == pid ? "[abi] wait4 ok\n" : "[abi] wait4 failed\n");

    struct user_sigaction sa;
    sa.handler = signal_handler;
    sa.flags = SA_RESTORER;
    sa.restorer = sigrestorer;
    sa.mask = 0;
    if (syscall4(SYS_rt_sigaction, SIGUSR1, (long)&sa, 0, 8) == 0) {
        syscall2(SYS_kill, getpid(), SIGUSR1);
        puts1("[abi] after signal\n");
    } else {
        puts1("[abi] rt_sigaction failed\n");
    }


    /* Fork+exec the standalone /bin/hello program and reap it. */
    {
        long hpid = syscall1(SYS_clone, 17 /* SIGCHLD */);
        if (hpid == 0) {
            char *const hello_argv[] = {(char *)"/bin/hello", (char *)0};
            char *const hello_envp[] = {(char *)0};
            execve("/bin/hello", hello_argv, hello_envp);
            syscall1(SYS_exit, 99);
        }
        int hstatus = 0;
        long hreaped = syscall4(SYS_wait4, hpid, (long)&hstatus, 0, 0);
        int hello_ok = hpid > 0 && hreaped == hpid && ((hstatus >> 8) & 0xFF) == 0;
        puts1(hello_ok ? "[abi] hello exec ok\n" : "[abi] hello exec failed\n");
    }


    /* /bin/sh over a pipe: scripted commands, stdout captured to ramfs. */
    {
        int spfd[2];
        if (pipe(spfd) == 0) {
            const char *script =
                "echo shell-works\n"
                "cat /etc/hello.txt\n"
                "pwd\n"
                "/bin/hello\n"
                "exit\n";
            (void)write(spfd[1], script, strlen(script));
            close(spfd[1]);
            long sout = open("/tmp/shout.txt", O_CREAT | O_RDWR | O_TRUNC, 0644);
            long spid = syscall1(SYS_clone, 17);
            if (spid == 0) {
                syscall2(SYS_dup2, spfd[0], 0);
                if (sout >= 0) {
                    syscall2(SYS_dup2, sout, 1);
                    syscall2(SYS_dup2, sout, 2);
                }
                close(spfd[0]);
                if (sout >= 0) close((int)sout);
                char *const sh_argv[] = {(char *)"/bin/sh", (char *)0};
                char *const sh_envp[] = {(char *)0};
                execve("/bin/sh", sh_argv, sh_envp);
                syscall1(SYS_exit, 127);
            }
            close(spfd[0]);
            if (sout >= 0) close((int)sout);
            int shstatus = 0;
            long shreaped = spid > 0 ? syscall4(SYS_wait4, spid, (long)&shstatus, 0, 0) : -1;
            char sbuf[512];
            long sfd2 = open("/tmp/shout.txt", O_RDONLY, 0);
            long sn = sfd2 >= 0 ? read((int)sfd2, sbuf, sizeof(sbuf) - 1) : -1;
            if (sfd2 >= 0) close((int)sfd2);
            syscall1(SYS_unlink, (long)"/tmp/shout.txt");
            int sh_ok = shreaped == spid && ((shstatus >> 8) & 0xFF) == 0 &&
                        sn > 0 && contains(sbuf, sn, "shell-works") &&
                        contains(sbuf, sn, "hello from initramfs") &&
                        contains(sbuf, sn, "bare-bones userspace");
            puts1(sh_ok ? "[abi] shell ok\n" : "[abi] shell failed\n");
        } else {
            puts1("[abi] shell pipe failed\n");
        }
    }

    /* Basic userspace tools: /bin/echo, /bin/cat, /bin/ls, /bin/env. */
    {
        long outfd = open("/tmp/toolout.txt", O_CREAT | O_TRUNC | O_RDWR, 0644);
        if (outfd >= 0) {
            long pid = syscall1(SYS_clone, 17 /* SIGCHLD */);
            if (pid == 0) {
                syscall2(SYS_dup2, outfd, 1);
                syscall2(SYS_dup2, outfd, 2);
                close((int)outfd);
                char *const av[] = {(char *)"/bin/echo", (char *)"m3echo", (char *)"ok", 0};
                char *const ev[] = {(char *)"K=V", 0};
                execve("/bin/echo", av, ev);
                syscall1(SYS_exit, 127);
            }
            int st = 0;
            if (pid > 0) syscall4(SYS_wait4, pid, (long)&st, 0, 0);
            lseek((int)outfd, 0, SEEK_SET);
            char buf[256]; long n = read((int)outfd, buf, sizeof(buf) - 1);
            close((int)outfd);
            syscall1(SYS_unlink, (long)"/tmp/toolout.txt");
            int ok = (pid > 0) && ((st >> 8) & 0xFF) == 0 && n > 0 && contains(buf, n, "m3echo ok");
            if (ok) { puts1("[m3] echo tool ok\n"); }
            else {
                puts1("[m3] echo tool failed n=");
                /* print n as decimal */
                char nb[16]; int ni=0; long nv=n; if(nv<0){puts1("-"); nv=-nv;}
                char tmp[16]; int ti=0; if(nv==0) tmp[ti++]='0'; while(nv>0&&ti<16){tmp[ti++]=(char)('0'+(nv%10)); nv/=10;}
                while(ti--) nb[ni++]=tmp[ti]; nb[ni]=0; puts1(nb);
                puts1(" buf=");
                if (n>0) { long m=n; if(m>40)m=40; write(1,buf,(unsigned long)m); }
                puts1("\n");
            }
        }

        outfd = open("/tmp/catout.txt", O_CREAT | O_TRUNC | O_RDWR, 0644);
        if (outfd >= 0) {
            long pid = syscall1(SYS_clone, 17);
            if (pid == 0) {
                syscall2(SYS_dup2, outfd, 1);
                close((int)outfd);
                char *const av[] = {(char *)"/bin/cat", (char *)"/etc/hello.txt", 0};
                char *const ev[] = {0};
                execve("/bin/cat", av, ev);
                syscall1(SYS_exit, 127);
            }
            int st = 0;
            if (pid > 0) syscall4(SYS_wait4, pid, (long)&st, 0, 0);
            lseek((int)outfd, 0, SEEK_SET);
            char buf[256]; long n = read((int)outfd, buf, sizeof(buf) - 1);
            close((int)outfd);
            syscall1(SYS_unlink, (long)"/tmp/catout.txt");
            int ok = (pid > 0) && ((st >> 8) & 0xFF) == 0 && n > 0 && contains(buf, n, "hello from initramfs");
            puts1(ok ? "[m3] cat tool ok\n" : "[m3] cat tool failed\n");
        }

        outfd = open("/tmp/lsout.txt", O_CREAT | O_TRUNC | O_RDWR, 0644);
        if (outfd >= 0) {
            long pid = syscall1(SYS_clone, 17);
            if (pid == 0) {
                syscall2(SYS_dup2, outfd, 1);
                close((int)outfd);
                char *const av[] = {(char *)"/bin/ls", (char *)"/bin", 0};
                char *const ev[] = {0};
                execve("/bin/ls", av, ev);
                syscall1(SYS_exit, 127);
            }
            int st = 0;
            if (pid > 0) syscall4(SYS_wait4, pid, (long)&st, 0, 0);
            lseek((int)outfd, 0, SEEK_SET);
            char buf[512]; long n = read((int)outfd, buf, sizeof(buf) - 1);
            close((int)outfd);
            syscall1(SYS_unlink, (long)"/tmp/lsout.txt");
            int ok = (pid > 0) && ((st >> 8) & 0xFF) == 0 && n > 0 &&
                     contains(buf, n, "abi_test") && contains(buf, n, "sh");
            puts1(ok ? "[m3] ls tool ok\n" : "[m3] ls tool failed\n");
        }

        outfd = open("/tmp/envout.txt", O_CREAT | O_TRUNC | O_RDWR, 0644);
        if (outfd >= 0) {
            long pid = syscall1(SYS_clone, 17);
            if (pid == 0) {
                syscall2(SYS_dup2, outfd, 1);
                close((int)outfd);
                char *const av[] = {(char *)"/bin/env", 0};
                char *const ev[] = {(char *)"FOO=bar", (char *)"HELLO=world", 0};
                execve("/bin/env", av, ev);
                syscall1(SYS_exit, 127);
            }
            int st = 0;
            if (pid > 0) syscall4(SYS_wait4, pid, (long)&st, 0, 0);
            lseek((int)outfd, 0, SEEK_SET);
            char buf[256]; long n = read((int)outfd, buf, sizeof(buf) - 1);
            close((int)outfd);
            syscall1(SYS_unlink, (long)"/tmp/envout.txt");
            int ok = (pid > 0) && ((st >> 8) & 0xFF) == 0 && n > 0 && contains(buf, n, "FOO=bar");
            puts1(ok ? "[m3] env tool ok\n" : "[m3] env tool failed\n");
        }
    }

    puts1("[abi] done\n");
    /* Hand off to the static musl test binary (if present in the initramfs). */
    char *const musl_argv[] = {(char *)"/bin/musl_test", (char *)0};
    char *const musl_envp[] = {(char *)0};
    if (execve("/bin/musl_test", musl_argv, musl_envp) < 0)
        puts1("[abi] execve musl_test failed\n");
    syscall1(SYS_exit, 0);
    return 0;
}
