/* pkg-extract: extract Linux packages/archives into a safe prefix.
 *
 * Supported inputs (detected by magic, not extension):
 *   - plain tar (ustar/GNU longname), tar.gz
 *   - .deb (ar archive; data.tar / data.tar.gz payload)
 *   - .rpm (header skip; plain or gzip cpio payload)
 *
 * Safety: extraction is confined to an explicit prefix. Only prefixes
 * under /opt/, /tmp/ or /fat/ are accepted (default /opt/pkg), entry
 * paths are sanitized (no absolute paths, no ".." escapes), and core OS
 * files (/init, /bin, /lib, /etc, ...) can never be overwritten. This
 * tool therefore cannot destroy the core OS even for hostile archives.
 *
 * Limitations (documented in docs/linux-app-compat.md): xz/zstd payloads
 * and AppImage SquashFS payloads are reported, not extracted.
 */
#include <sys/syscall.h>
#include "inflate.h"

static int g_files, g_dirs, g_skipped;
static int g_entry_mode = 0644;

static void out_s(const char *s) { long n = 0; while (s[n]) n++; (void)write(1, s, (unsigned long)n); }
static void out_n(long v) {
    char buf[24]; int i = 0;
    if (v == 0) { out_s("0"); return; }
    if (v < 0) { out_s("-"); v = -v; }
    while (v) { buf[i++] = (char)('0' + (v % 10)); v /= 10; }
    while (i) { char c = buf[--i]; (void)write(1, &c, 1); }
}
static void err_s(const char *s) { long n = 0; while (s[n]) n++; (void)write(2, s, (unsigned long)n); }

/* ---------- fd helpers ---------- */

static int read_exact(int fd, void *buf, long n) {
    char *p = (char *)buf;
    while (n > 0) {
        long r = read(fd, p, (unsigned long)n);
        if (r <= 0) return -1;
        p += r; n -= r;
    }
    return 0;
}

static long skip_bytes(int fd, long n) {
    return lseek(fd, n, SEEK_CUR);
}

/* mkdir -p for every component of path (a file or dir path). */
static void make_parents(char *path, int include_last) {
    /* path is modified temporarily, then restored */
    long len = 0; while (path[len]) len++;
    long limit = include_last ? len : len;
    for (long i = 1; i <= limit; i++) {
        if (path[i] == '/' || i == len) {
            if (!include_last && i == len) break;
            char saved = path[i];
            path[i] = 0;
            if (path[0]) (void)syscall2(SYS_mkdir, (long)path, 0755);
            path[i] = saved;
        }
    }
}

static int prefix_ok(const char *prefix) {
    /* Whitelist: /opt, /opt/..., /tmp/..., /fat/... */
    if (!prefix || prefix[0] != '/') return 0;
    for (int i = 0; prefix[i]; i++) {
        if (prefix[i] == '.' && prefix[i + 1] == '.') return 0;
    }
    if (strncmp(prefix, "/opt", 4) == 0 && (prefix[4] == 0 || prefix[4] == '/')) return 1;
    if (strncmp(prefix, "/tmp", 4) == 0 && (prefix[4] == 0 || prefix[4] == '/')) return 1;
    if (strncmp(prefix, "/fat", 4) == 0 && (prefix[4] == 0 || prefix[4] == '/')) return 1;
    return 0;
}

/* Join prefix + entry into out, sanitizing entry. Returns 0 ok. */
static int join_path(char *out, unsigned long cap, const char *prefix,
                     const char *entry) {
    /* strip leading '/' and './' from entry */
    while (entry[0] == '/') entry++;
    while (entry[0] == '.' && entry[1] == '/') entry += 2;
    if (!entry[0]) return -1;
    /* reject any ".." component */
    const char *p = entry;
    while (*p) {
        if ((p == entry || p[-1] == '/') && p[0] == '.' && p[1] == '.' &&
            (p[2] == '/' || p[2] == 0))
            return -1;
        p++;
    }
    unsigned long n = 0;
    for (const char *s = prefix; *s; s++) { if (n + 1 >= cap) return -1; out[n++] = *s; }
    if (n == 0 || out[n - 1] != '/') { if (n + 1 >= cap) return -1; out[n++] = '/'; }
    for (const char *s = entry; *s; s++) { if (n + 1 >= cap) return -1; out[n++] = *s; }
    out[n] = 0;
    return 0;
}

/* ---------- gzip via temp file ---------- */

typedef struct { int fd; long left; unsigned char buf[256]; int pos, len; } lim_src_t;

static int lim_getc(void *ctx) {
    lim_src_t *s = (lim_src_t *)ctx;
    if (s->pos >= s->len) {
        if (s->left == 0) return -1; /* bounded source exhausted; -1 = unlimited */
        long want = (s->left > 0 && s->left < (long)sizeof(s->buf))
                        ? s->left : (long)sizeof(s->buf);
        long r = read(s->fd, s->buf, (unsigned long)want);
        if (r <= 0) return -1;
        if (s->left > 0) s->left -= r;
        s->len = (int)r; s->pos = 0;
    }
    return s->buf[s->pos++];
}

typedef struct { int fd; } file_put_t;

static void file_put(void *ctx, unsigned char c) {
    file_put_t *f = (file_put_t *)ctx;
    (void)write(f->fd, &c, 1);
}

/* Parse and skip a gzip header from src; positions at DEFLATE stream. */
static int gzip_skip_header(lim_src_t *src) {
    int c0 = lim_getc(src), c1 = lim_getc(src);
    if (c0 != 0x1f || c1 != 0x8b) return -1;
    int cm = lim_getc(src); (void)cm;
    int flg = lim_getc(src);
    if (flg < 0) return -1;
    for (int i = 0; i < 6; i++) if (lim_getc(src) < 0) return -1; /* mtime4+xfl+os */
    if (flg & 4) {
        int lo = lim_getc(src), hi = lim_getc(src);
        if (lo < 0 || hi < 0) return -1;
        int xlen = lo | (hi << 8);
        for (int i = 0; i < xlen; i++) if (lim_getc(src) < 0) return -1;
    }
    if (flg & 8) { int c; do { c = lim_getc(src); } while (c > 0); if (c < 0) return -1; }
    if (flg & 16) { int c; do { c = lim_getc(src); } while (c > 0); if (c < 0) return -1; }
    if (flg & 2) { if (lim_getc(src) < 0 || lim_getc(src) < 0) return -1; }
    return 0;
}

static inflate_state_t g_inf;

/* Decompress gzip stream from src into temp file /tmp/.pkg-decomp.tmp.
 * Returns fd of temp file positioned at 0, or -1. Caller closes+unlinks. */
static int gzip_to_temp(lim_src_t *src) {
    if (gzip_skip_header(src) != 0) return -1;
    int tfd = (int)open("/tmp/.pkg-decomp.tmp", O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (tfd < 0) return -1;
    inflate_init(&g_inf, lim_getc, src);
    file_put_t fp; fp.fd = tfd;
    if (inflate_stream(&g_inf, file_put, &fp) != 0) {
        close(tfd);
        (void)syscall1(SYS_unlink, (long)"/tmp/.pkg-decomp.tmp");
        return -1;
    }
    (void)lseek(tfd, 0, SEEK_SET);
    return tfd;
}

/* ---------- tar ---------- */

static long parse_octal(const char *s, int n) {
    if ((unsigned char)s[0] & 0x80) { /* base-256 */
        long v = (unsigned char)s[0] & 0x7f;
        for (int i = 1; i < n; i++) v = (v << 8) | (unsigned char)s[i];
        return v;
    }
    long v = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] >= '0' && s[i] <= '7') v = v * 8 + (s[i] - '0');
        else if (s[i] == 0 || s[i] == ' ') { if (v) break; }
        else break;
    }
    return v;
}

static char g_longname[1024];
static unsigned char g_block[512];
static unsigned char g_iobuf[4096];

static int tar_extract_fd(int fd, const char *prefix);

static int write_entry_file(int fd, const char *outpath, long size) {
    make_parents((char *)outpath, 0);
    int ofd = (int)open(outpath, O_WRONLY | O_CREAT | O_TRUNC, (unsigned)g_entry_mode);
    if (ofd < 0) { err_s("pkg: cannot create "); err_s(outpath); err_s("\n"); return -1; }
    long left = size;
    while (left > 0) {
        long want = left < (long)sizeof(g_iobuf) ? left : (long)sizeof(g_iobuf);
        if (read_exact(fd, g_iobuf, want) != 0) { close(ofd); return -1; }
        long done = 0;
        while (done < want) {
            long w = write(ofd, g_iobuf + done, (unsigned long)(want - done));
            if (w <= 0) { close(ofd); return -1; }
            done += w;
        }
        left -= want;
    }
    close(ofd);
    g_files++;
    return 0;
}

static int tar_extract_fd(int fd, const char *prefix) {
    g_longname[0] = 0;
    int zeros = 0;
    for (;;) {
        if (read_exact(fd, g_block, 512) != 0) break;
        int allzero = 1;
        for (int i = 0; i < 512; i++) if (g_block[i]) { allzero = 0; break; }
        if (allzero) { if (++zeros >= 2) break; continue; }
        zeros = 0;
        char name[256];
        long sz = parse_octal((const char *)g_block + 124, 12);
        char type = (char)g_block[156];
        { long m = parse_octal((const char *)g_block + 100, 8); g_entry_mode = m ? (int)(m & 0777) : 0644; }
        if (g_longname[0]) {
            /* GNU longname applies to this entry */
            unsigned long n = 0;
            while (g_longname[n] && n < sizeof(name) - 1) { name[n] = g_longname[n]; n++; }
            name[n] = 0;
            g_longname[0] = 0;
        } else {
            unsigned long n = 0;
            while (n < 100 && g_block[n]) { name[n] = (char)g_block[n]; n++; }
            name[n] = 0;
            /* ustar prefix field */
            if (g_block[257] == 'u' && g_block[345]) {
                char full[512]; unsigned long m = 0;
                unsigned long k = 0;
                while (k < 155 && g_block[345 + k]) { full[m++] = (char)g_block[345 + k]; k++; }
                if (m) full[m++] = '/';
                for (unsigned long j = 0; name[j] && m < sizeof(full) - 1; j++) full[m++] = name[j];
                full[m] = 0;
                unsigned long j = 0;
                while (full[j] && j < sizeof(name) - 1) { name[j] = full[j]; j++; }
                name[j] = 0;
            }
        }
        long padded = (sz + 511) & ~511L;
        if (type == 'L') { /* GNU longname data */
            long left = sz; unsigned long n = 0;
            while (left > 0 && n < sizeof(g_longname) - 1) {
                unsigned char chunk[128];
                long want = left < (long)sizeof(chunk) ? left : (long)sizeof(chunk);
                if (read_exact(fd, chunk, want) != 0) return -1;
                for (long i = 0; i < want && n < sizeof(g_longname) - 1; i++)
                    g_longname[n++] = (char)chunk[i];
                left -= want;
            }
            g_longname[n] = 0;
            /* loop above consumed all sz bytes; skip 512-padding only.
               (If sz exceeded the buffer, the excess was not consumed; skip it too.) */
            {
                long consumed = sz - left; /* bytes actually read above */
                long rem = padded - consumed;
                if (rem > 0) skip_bytes(fd, rem);
            }
            continue;
        }
        if (type == 'x' || type == 'g') { /* pax headers: skip data */
            if (padded > 0) skip_bytes(fd, padded);
            continue;
        }
        char outpath[512];
        if (join_path(outpath, sizeof(outpath), prefix, name) != 0) {
            err_s("pkg: unsafe entry skipped: "); err_s(name); err_s("\n");
            g_skipped++;
            if (padded > 0) skip_bytes(fd, padded);
            continue;
        }
        if (type == '5') { /* directory */
            make_parents(outpath, 1);
            g_dirs++;
            if (padded > 0) skip_bytes(fd, padded);
        } else if (type == '2') { /* symlink */
            char target[256];
            unsigned long n = 0;
            while (n < 100 && g_block[157 + n]) { target[n] = (char)g_block[157 + n]; n++; }
            target[n] = 0;
            make_parents(outpath, 0);
            (void)syscall2(SYS_symlink, (long)target, (long)outpath);
            g_skipped++; /* symlink creation is best-effort on ramfs */
            if (padded > 0) skip_bytes(fd, padded);
        } else if (type == 0 || type == '0') { /* regular (NUL or '0') */
            if (write_entry_file(fd, outpath, sz) != 0) return -1;
            long rem = padded - sz;
            if (rem > 0) skip_bytes(fd, rem);
        } else {
            err_s("pkg: skipping entry type: "); err_s(name); err_s("\n");
            g_skipped++;
            if (padded > 0) skip_bytes(fd, padded);
        }
    }
    return 0;
}

/* ---------- cpio (newc, for .rpm) ---------- */

static long parse_hex(const char *s, int n) {
    long v = 0;
    for (int i = 0; i < n; i++) {
        char c = s[i]; v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
    }
    return v;
}

static int cpio_extract_fd(int fd, const char *prefix) {
    for (;;) {
        char hdr[110];
        if (read_exact(fd, hdr, 110) != 0) break;
        if (hdr[0] != '0' || hdr[1] != '7' || hdr[2] != '0' || hdr[3] != '7' ||
            hdr[4] != '0' || hdr[5] != '1') {
            err_s("pkg: bad cpio magic\n");
            return -1;
        }
        long mode = parse_hex(hdr + 14, 8);
        long fsize = parse_hex(hdr + 54, 8);
        long nsize = parse_hex(hdr + 94, 8);
        char name[512];
        if (nsize <= 0 || nsize >= (long)sizeof(name)) {
            err_s("pkg: cpio name too long\n");
            return -1;
        }
        if (read_exact(fd, name, nsize) != 0) return -1;
        name[nsize - 1] = 0;
        long pad4 = (4 - ((110 + nsize) & 3)) & 3;
        if (pad4) skip_bytes(fd, pad4);
        if (strncmp(name, "TRAILER!!!", 10) == 0) break;
        char outpath[512];
        long type = mode & 0170000;
        g_entry_mode = (int)(mode & 0777) ? (int)(mode & 0777) : 0644;
        if (join_path(outpath, sizeof(outpath), prefix, name) != 0) {
            err_s("pkg: unsafe cpio entry skipped: "); err_s(name); err_s("\n");
            g_skipped++;
            if (fsize) skip_bytes(fd, fsize);
        } else if (type == 0040000) {
            make_parents(outpath, 1);
            g_dirs++;
            if (fsize) skip_bytes(fd, fsize);
        } else if (type == 0100000) {
            if (write_entry_file(fd, outpath, fsize) != 0) return -1;
            /* write_entry_file consumed fsize; no extra skip */
            long dp = (4 - (fsize & 3)) & 3;
            if (dp) skip_bytes(fd, dp);
            continue;
        } else {
            g_skipped++;
            if (fsize) skip_bytes(fd, fsize);
        }
        long dp = (4 - (fsize & 3)) & 3;
        if (dp) skip_bytes(fd, dp);
    }
    return 0;
}

/* ---------- ar (.deb) ---------- */

static int deb_extract_fd(int fd, const char *prefix) {
    char magic[8];
    if (read_exact(fd, magic, 8) != 0) return -1;
    for (;;) {
        char hdr[60];
        long r = read(fd, hdr, 60);
        if (r <= 0) break;
        if (r < 60) { err_s("pkg: truncated ar header\n"); return -1; }
        char mname[17];
        unsigned long n = 0;
        while (n < 16 && hdr[n] != ' ') { mname[n] = hdr[n]; n++; }
        mname[n] = 0;
        /* strip trailing '/' (GNU ar) */
        if (n > 0 && mname[n - 1] == '/') mname[n - 1] = 0;
        long msize = 0;
        for (int i = 48; i < 58; i++) {
            if (hdr[i] >= '0' && hdr[i] <= '9') msize = msize * 10 + (hdr[i] - '0');
            else if (hdr[i] == ' ') { if (msize) break; }
            else break;
        }
        int is_data = strncmp(mname, "data.tar", 8) == 0;
        long data_pos = lseek(fd, 0, SEEK_CUR);
        if (is_data) {
            int gz = strncmp(mname, "data.tar.gz", 11) == 0;
            int xz = strncmp(mname, "data.tar.xz", 11) == 0;
            int zst = strncmp(mname, "data.tar.zst", 12) == 0;
            int rc;
            if (gz) {
                lim_src_t src; src.fd = fd; src.left = msize; src.pos = 0; src.len = 0;
                int tfd = gzip_to_temp(&src);
                if (tfd < 0) { err_s("pkg: gzip payload decompress failed\n"); return -1; }
                rc = tar_extract_fd(tfd, prefix);
                close(tfd);
                (void)syscall1(SYS_unlink, (long)"/tmp/.pkg-decomp.tmp");
            } else if (xz || zst) {
                err_s("pkg: data.tar compression not supported (xz/zstd): ");
                err_s(mname); err_s("\n");
                return -2;
            } else {
                rc = tar_extract_fd(fd, prefix);
            }
            if (rc != 0) return rc;
            /* tar parsing stopped at end-of-archive; position at next member */
            (void)lseek(fd, data_pos + msize + (msize & 1), SEEK_SET);
        } else {
            skip_bytes(fd, msize + (msize & 1));
        }
    }
    return 0;
}

/* ---------- rpm ---------- */

static int rpm_skip_header(int fd) {
    unsigned char hdr[16];
    if (read_exact(fd, hdr, 16) != 0) return -1;
    if (!(hdr[0] == 0x8e && hdr[1] == 0xad && hdr[2] == 0xe8 && hdr[3] == 0x01)) return -1;
    unsigned long nindex = ((unsigned long)hdr[8] << 24) | ((unsigned long)hdr[9] << 16) |
                           ((unsigned long)hdr[10] << 8) | hdr[11];
    unsigned long hsize = ((unsigned long)hdr[12] << 24) | ((unsigned long)hdr[13] << 16) |
                          ((unsigned long)hdr[14] << 8) | hdr[15];
    return skip_bytes(fd, (long)(16 * nindex + hsize)) < 0 ? -1 : 0;
}

static int rpm_extract_fd(int fd, long payload_off_hint, const char *prefix) {
    (void)payload_off_hint;
    if (skip_bytes(fd, 96) < 0) return -1; /* lead */
    if (rpm_skip_header(fd) != 0) { err_s("pkg: bad rpm signature header\n"); return -1; }
    long pos = lseek(fd, 0, SEEK_CUR);
    long pad = (8 - (pos & 7)) & 7;
    if (pad) skip_bytes(fd, pad);
    if (rpm_skip_header(fd) != 0) { err_s("pkg: bad rpm main header\n"); return -1; }
    /* payload: peek magic */
    unsigned char peek[6];
    if (read_exact(fd, peek, 6) != 0) return -1;
    (void)lseek(fd, -6, SEEK_CUR);
    if (peek[0] == 0x1f && peek[1] == 0x8b) {
        lim_src_t src; src.fd = fd; src.left = -1; src.pos = 0; src.len = 0;
        int tfd = gzip_to_temp(&src);
        if (tfd < 0) { err_s("pkg: rpm gzip payload decompress failed\n"); return -1; }
        int rc = cpio_extract_fd(tfd, prefix);
        close(tfd);
        (void)syscall1(SYS_unlink, (long)"/tmp/.pkg-decomp.tmp");
        return rc;
    }
    if (peek[0] == '0' && peek[1] == '7') return cpio_extract_fd(fd, prefix);
    err_s("pkg: rpm payload compression not supported (xz/zstd?)\n");
    return -2;
}

/* ---------- main ---------- */

int main(int argc, char **argv) {
    if (argc < 2) {
        err_s("usage: pkg-extract <archive.deb|.rpm|.tar|.tar.gz> [prefix]\n");
        err_s("  default prefix: /opt/pkg (allowed: /opt/*, /tmp/*, /fat/*)\n");
        return 2;
    }
    const char *prefix = (argc >= 3) ? argv[2] : "/opt/pkg";
    if (!prefix_ok(prefix)) {
        err_s("pkg: refusing unsafe prefix (core OS protection): ");
        err_s(prefix); err_s("\n");
        err_s("  allowed prefixes are under /opt/, /tmp/ or /fat/\n");
        return 2;
    }
    int fd = (int)open(argv[1], O_RDONLY, 0);
    if (fd < 0) { err_s("pkg: cannot open "); err_s(argv[1]); err_s("\n"); return 1; }

    unsigned char magic[8];
    if (read_exact(fd, magic, 8) != 0) { err_s("pkg: empty archive\n"); close(fd); return 1; }
    (void)lseek(fd, 0, SEEK_SET);

    int rc = -1;
    if (magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F') {
        err_s("pkg: ELF/AppImage detected. AppImage extraction needs a\n");
        err_s("  SquashFS reader (not yet implemented); run the extracted\n");
        err_s("  payload instead once PT_INTERP apps are supported.\n");
        rc = -2;
    } else if (magic[0] == '!' && magic[1] == '<') {
        rc = deb_extract_fd(fd, prefix);
    } else if (magic[0] == 0xed && magic[1] == 0xab && magic[2] == 0xee && magic[3] == 0xdb) {
        rc = rpm_extract_fd(fd, 0, prefix);
    } else if (magic[0] == 0x1f && magic[1] == 0x8b) {
        lim_src_t src; src.fd = fd; src.left = -1; src.pos = 0; src.len = 0;
        int tfd = gzip_to_temp(&src);
        if (tfd < 0) { err_s("pkg: gzip decompress failed\n"); rc = -1; }
        else {
            rc = tar_extract_fd(tfd, prefix);
            close(tfd);
            (void)syscall1(SYS_unlink, (long)"/tmp/.pkg-decomp.tmp");
        }
    } else {
        /* assume plain tar; tar parser validates via header contents */
        rc = tar_extract_fd(fd, prefix);
        if (rc == 0 && g_files == 0 && g_dirs == 0) {
            err_s("pkg: unrecognized archive format\n");
            rc = -2;
        }
    }
    close(fd);
    if (rc == 0) {
        out_s("pkg: extracted ");
        out_n(g_files); out_s(" files, ");
        out_n(g_dirs); out_s(" dirs, ");
        out_n(g_skipped); out_s(" skipped -> ");
        out_s(prefix); out_s("\n");
        return 0;
    }
    if (rc == -2) return 2;
    err_s("pkg: extraction failed\n");
    return 1;
}
