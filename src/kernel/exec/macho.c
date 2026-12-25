#include <kernel/macho.h>
#include <kernel/heap.h>
#include <kernel/pmm.h>
#include <kernel/vmm.h>
#include <kernel/serial.h>
#include <kernel/fs.h>

#define MH_MAGIC_64     0xfeedfacfU
#define MH_EXECUTE      0x2
#define MH_DYLIB        0x6
#define CPU_TYPE_X86_64 0x01000007U

#define LC_SEGMENT_64   0x19
#define LC_MAIN         0x80000028U
#define LC_ID_DYLIB     0xD
#define LC_LOAD_DYLIB   0xC
#define LC_LOAD_DYLINKER 0x12

struct mach_header_64 {
    uint32_t magic;
    uint32_t cputype;
    uint32_t cpusubtype;
    uint32_t filetype;
    uint32_t ncmds;
    uint32_t sizeofcmds;
    uint32_t flags;
    uint32_t reserved;
};

struct load_command {
    uint32_t cmd;
    uint32_t cmdsize;
};

struct segment_command_64 {
    uint32_t cmd;
    uint32_t cmdsize;
    char segname[16];
    uint64_t vmaddr;
    uint64_t vmsize;
    uint64_t fileoff;
    uint64_t filesize;
    uint32_t maxprot;
    uint32_t initprot;
    uint32_t nsects;
    uint32_t flags;
};

struct entry_point_command {
    uint32_t cmd;
    uint32_t cmdsize;
    uint64_t entryoff;
    uint64_t stacksize;
};

struct dylib {
    uint32_t offset;           /* path string offset from start of cmd */
    uint32_t timestamp;
    uint32_t current_version;
    uint32_t compatibility_version;
};

struct dylib_command {
    uint32_t cmd;
    uint32_t cmdsize;
    struct dylib dylib;
    /* path string follows at (char*)cmd + dylib.offset */
};

extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memset(void *dst, int c, size_t n);
extern size_t strlen(const char *s);

/* VM_PROT_READ=1, VM_PROT_WRITE=2, VM_PROT_EXEC=4 (xnu vm_prot.h) */
static uint64_t seg_flags(uint32_t initprot) {
    uint64_t f = PTE_USER;
    if (initprot & 2) f |= PTE_WRITE;
    if (!(initprot & 4)) f |= PTE_NX;
    return f;
}

/* Map one LC_SEGMENT_64 into the user pml4, copying file bytes and
 * zero-filling the remainder up to vmsize (mirrors the ELF PT_LOAD path). */
static int macho_map_segment(uint64_t *pml4, const void *image, size_t size,
                             const struct segment_command_64 *seg) {
    if (seg->vmsize < seg->filesize) return -1;
    if (seg->fileoff > size || seg->filesize > size - seg->fileoff) return -1;
    if (seg->vmsize >= 0x0000800000000000ULL) return -1;
    uint64_t seg_va = seg->vmaddr;
    uint64_t file_end = seg_va + seg->filesize;
    uint64_t mem_end = seg_va + seg->vmsize;
    uint64_t va_start = align_down(seg_va, PAGE_SIZE);
    uint64_t va_end = align_up(mem_end, PAGE_SIZE);
    uint64_t flags = seg_flags(seg->initprot);
    const uint8_t *bytes = (const uint8_t *)image;

    for (uint64_t va = va_start; va < va_end; va += PAGE_SIZE) {
        paddr_t pa = vmm_user_va_to_phys(pml4, va);
        int reused = (pa != 0);
        if (!reused) {
            pa = pmm_alloc_page();
            if (!pa) return -1;
        }
        pa &= PAGE_MASK;
        vmm_map_page_in(pml4, va, pa, flags);
        uint8_t *dst = (uint8_t *)(HHDM_BASE + pa);

        if (!reused) memset(dst, 0, PAGE_SIZE);

        uint64_t copy_start = seg_va > va ? seg_va : va;
        uint64_t copy_end = file_end < va + PAGE_SIZE ? file_end : va + PAGE_SIZE;
        if (copy_end > copy_start) {
            uint64_t off = seg->fileoff + (copy_start - seg_va);
            uint64_t len = copy_end - copy_start;
            if (off > size || len > size - off) return -1;
            memcpy(dst + (copy_start - va), bytes + off, (size_t)len);
        }

        uint64_t zero_start = file_end > va ? file_end : va;
        uint64_t zero_end = mem_end < va + PAGE_SIZE ? mem_end : va + PAGE_SIZE;
        if (zero_end > zero_start) {
            memset(dst + (zero_start - va), 0, (size_t)(zero_end - zero_start));
        }
    }
    return 0;
}

/* Linux puts argc, argv[], envp[] and auxv at the top of the user stack. */
static uint64_t setup_initial_stack(uint64_t *pml4, uint64_t stack_top,
                                    const char *program_name) {
    size_t name_len = strlen(program_name) + 1;
    uint64_t name_va = stack_top - 128;
    if (vmm_copy_to_user(pml4, name_va, program_name, name_len) != 0) return 0;

    uint64_t words[] = {
        1,                 /* argc */
        name_va,           /* argv[0] */
        0,                 /* argv terminator */
        0,                 /* envp terminator */
        6, 4096,          /* AT_PAGESZ */
        0, 0              /* AT_NULL */
    };
    uint64_t rsp = stack_top - sizeof(words);
    if (vmm_copy_to_user(pml4, rsp, words, sizeof(words)) != 0) return 0;
    return rsp;
}

static int segname_is(const struct segment_command_64 *seg, const char *name) {
    size_t n = 0;
    while (name[n]) { if (seg->segname[n] != name[n]) return 0; n++; }
    for (size_t i = n; i < 16; i++) if (seg->segname[i]) return 0;
    return 1;
}

/* Walk the load commands, locate the __TEXT segment vmaddr and the
 * LC_MAIN entryoff. Returns 0 on success. */
static int macho_parse(const void *image, size_t size,
                       uint64_t *text_vaddr, uint64_t *entry_off,
                       int *have_main) {
    const struct mach_header_64 *h = (const struct mach_header_64 *)image;
    if (h->ncmds > 1024) return -1;
    uint64_t off = sizeof(struct mach_header_64);
    *text_vaddr = 0;
    *entry_off = 0;
    *have_main = 0;
    for (uint32_t i = 0; i < h->ncmds; i++) {
        if (off + sizeof(struct load_command) > size) return -1;
        const struct load_command *lc = (const struct load_command *)(image + off);
        if (lc->cmdsize < sizeof(struct load_command) ||
            (size_t)lc->cmdsize > size - off) return -1;
        if (lc->cmd == LC_SEGMENT_64) {
            if (lc->cmdsize < sizeof(struct segment_command_64)) return -1;
            const struct segment_command_64 *seg =
                (const struct segment_command_64 *)(image + off);
            if (segname_is(seg, "__TEXT")) *text_vaddr = seg->vmaddr;
        } else if (lc->cmd == LC_MAIN) {
            if (lc->cmdsize < sizeof(struct entry_point_command)) return -1;
            const struct entry_point_command *ep =
                (const struct entry_point_command *)(image + off);
            *entry_off = ep->entryoff;
            *have_main = 1;
        }
        off += lc->cmdsize;
    }
    return 0;
}

/* Collect the dylib paths referenced by LC_LOAD_DYLIB / LC_LOAD_DYLINKER /
 * LC_ID_DYLIB into out->dyld_paths[].  Returns 0 on success, -1 if there
 * are more than MACHO_MAX_DYLIBS or a path is malformed.  The caller is
 * expected to feed these to a future dyld. */
static int macho_parse_dylibs(const void *image, size_t size,
                              struct macho_image *out) {
    const struct mach_header_64 *h = (const struct mach_header_64 *)image;
    uint64_t off = sizeof(struct mach_header_64);
    out->dyld_count = 0;
    for (uint32_t i = 0; i < h->ncmds; i++) {
        if (off + sizeof(struct load_command) > size) return -1;
        const struct load_command *lc = (const struct load_command *)(image + off);
        if (lc->cmdsize < sizeof(struct load_command) ||
            (size_t)lc->cmdsize > size - off) return -1;
        if (lc->cmd == LC_LOAD_DYLIB || lc->cmd == LC_LOAD_DYLINKER ||
            lc->cmd == LC_ID_DYLIB) {
            if (lc->cmdsize < sizeof(struct dylib_command)) return -1;
            const struct dylib_command *dc =
                (const struct dylib_command *)(image + off);
            if (out->dyld_count >= MACHO_MAX_DYLIBS) return -1;
            const char *path = (const char *)image + off + dc->dylib.offset;
            if ((const uint8_t *)path < (const uint8_t *)image ||
                (const uint8_t *)path + 1 > (const uint8_t *)image + size)
                return -1;
            size_t n = 0;
            while (path[n] && n + 1 < MACHO_DYLIB_PATH_MAX) n++;
            if (n + 1 > MACHO_DYLIB_PATH_MAX) return -1;
            memcpy(out->dyld_paths[out->dyld_count], path, n + 1);
            out->dyld_count++;
        }
        off += lc->cmdsize;
    }
    return 0;
}

int macho_load_user_into(uint64_t *pml4, const void *image, size_t size,
                         struct macho_image *out) {
    if (!pml4 || !image || !out || size < sizeof(struct mach_header_64)) return -1;
    memset(out, 0, sizeof(*out));

    const struct mach_header_64 *h = (const struct mach_header_64 *)image;
    if (h->magic != MH_MAGIC_64) return -1;
    if (h->cputype != CPU_TYPE_X86_64) return -1;
    if (h->filetype != MH_EXECUTE && h->filetype != MH_DYLIB) return -1;
    if ((size_t)h->sizeofcmds > size) return -1;

    uint64_t text_vaddr = 0;
    uint64_t entry_off = 0;
    int have_main = 0;
    if (macho_parse(image, size, &text_vaddr, &entry_off, &have_main) != 0) return -1;
    if (!text_vaddr) return -1;
    if (h->filetype == MH_EXECUTE && !have_main) return -1;
    out->entry = h->filetype == MH_DYLIB ? 0 : (text_vaddr + entry_off);

    /* Record dylib dependencies (LC_LOAD_DYLIB / LC_LOAD_DYLINKER /
     * LC_ID_DYLIB) for a future dyld. */
    if (macho_parse_dylibs(image, size, out) != 0) return -1;

    /* Map all LC_SEGMENT_64 segments. */
    uint64_t off = sizeof(struct mach_header_64);
    uint64_t image_end = 0;
    for (uint32_t i = 0; i < h->ncmds; i++) {
        if (off + sizeof(struct load_command) > size) return -1;
        const struct load_command *lc = (const struct load_command *)(image + off);
        if (lc->cmd == LC_SEGMENT_64) {
            if (lc->cmdsize < sizeof(struct segment_command_64)) return -1;
            const struct segment_command_64 *seg =
                (const struct segment_command_64 *)(image + off);
            if (macho_map_segment(pml4, image, size, seg) != 0) return -1;
            if (seg->vmaddr + seg->vmsize > image_end)
                image_end = seg->vmaddr + seg->vmsize;
        }
        off += lc->cmdsize;
    }

    uint64_t stack_top = 0x00007FFFFFF00000ULL;
    for (int i = 0; i < 2048; i++) { /* 8MB initial user stack */
        uint64_t va = stack_top - (uint64_t)(i + 1) * PAGE_SIZE;
        if (vmm_map_user_page(pml4, va, PTE_WRITE | PTE_NX) != 0) return -1;
    }
    uint64_t initial_rsp = setup_initial_stack(pml4, stack_top, "/init");
    if (!initial_rsp) return -1;

    out->user_stack_top = initial_rsp;
    out->brk_start = align_up(image_end, PAGE_SIZE);
    out->phdr_vaddr = 0;
    out->phnum = 0;
    out->interp[0] = 0;
    return 0;
}

/* If image is a fat (universal) file, return the x86_64 slice
 * (buf, buf_size). Otherwise return the image itself. */
static int macho_extract_slice(const void *image, size_t size,
                               const uint8_t **buf, size_t *buf_size) {
    const uint8_t *p = (const uint8_t *)image;
    if (size < 8) return -1;
    uint32_t magic = (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
    if (magic != 0xCAFEBABE) {
        *buf = (const uint8_t *)image;
        *buf_size = size;
        return 0;
    }
    if (size < 8) return -1;
    uint32_t nfat = (uint32_t)p[4] | ((uint32_t)p[5]<<8) | ((uint32_t)p[6]<<16) | ((uint32_t)p[7]<<24);
    for (uint32_t i = 0; i < nfat; i++) {
        uint64_t off = 8 + (uint64_t)i * 24;
        if (off + 24 > size) return -1;
        uint32_t cputype;
        uint64_t foff, fsize;
        memcpy(&cputype, p + off, 4);
        memcpy(&foff, p + off + 8, 8);
        memcpy(&fsize, p + off + 16, 8);
        if (cputype == CPU_TYPE_X86_64) {
            if (foff > size || fsize > size - foff) return -1;
            *buf = p + foff;
            *buf_size = (size_t)fsize;
            return 0;
        }
    }
    return -1;
}

int macho_load_user(const void *image, size_t size, struct macho_image *out) {
    uint64_t *pml4 = vmm_new_user_pml4();
    if (!pml4) return -1;
    if (macho_load_user_from_image(pml4, image, size, out) != 0) return -1;

    serial_write("[macho] user image loaded entry=");
    serial_write_hex64(out->entry);
    serial_write("\n");
    return 0;
}

int macho_load_user_from_image(uint64_t *pml4, const void *image, size_t size,
                               struct macho_image *out) {
    const uint8_t *buf;
    size_t buf_size;
    if (macho_extract_slice(image, size, &buf, &buf_size) != 0) return -1;
    return macho_load_user_into(pml4, buf, buf_size, out);
}

static int vfs_read_exact(struct file *f, uint64_t off, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf;
    while (len > 0) {
        f->pos = off;
        size_t got = 0;
        if (vfs_read(f, p, len, &got) != 0 || got == 0) return -1;
        p += got; off += got; len -= got;
    }
    return 0;
}

int macho_load_user_from_vfs(uint64_t *pml4, struct file *file, size_t size,
                             struct macho_image *out) {
    if (!pml4 || !file || !out || size == 0 || size > (size_t)-1 / 2) return -1;
    uint8_t *buf = kmalloc(size);
    if (!buf) return -1;
    if (vfs_read_exact(file, 0, buf, size) != 0) {
        kfree(buf);
        return -1;
    }
    int rc = macho_load_user_from_image(pml4, buf, size, out);
    kfree(buf);
    if (rc == 0) {
        serial_write("[macho] user image loaded entry=");
        serial_write_hex64(out->entry);
        serial_write("\n");
    }
    return rc;
}
