#include <kernel/initramfs.h>
#include <kernel/panic.h>

extern const uint8_t _binary_build_initramfs_bin_start[] __attribute__((weak));
extern const uint8_t _binary_build_initramfs_bin_end[] __attribute__((weak));

struct initramfs_header {
    uint8_t magic[8];
    uint32_t count;
} __attribute__((packed));

struct initramfs_entry {
    char name[32];
    uint64_t offset;
    uint64_t size;
} __attribute__((packed));

static int name_eq(const char *a, const char *b, size_t max) {
    for (size_t i = 0; i < max; i++) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
    return 1;
}

int initramfs_lookup(const char *name, const uint8_t **out, size_t *size) {
    const uint8_t *base = _binary_build_initramfs_bin_start;
    const uint8_t *end = _binary_build_initramfs_bin_end;
    if (!base || !end || !name || !out || !size) return 0;

    static const uint8_t magic[8] = {'X', 'N', 'U', 'I', '0', '0', '0', '1'};
    const struct initramfs_header *h = (const struct initramfs_header *)base;
    if ((size_t)(end - base) < sizeof(*h)) return 0;
    for (int i = 0; i < 8; i++) if (h->magic[i] != magic[i]) return 0;

    const struct initramfs_entry *entries =
        (const struct initramfs_entry *)(base + sizeof(*h));
    for (uint32_t i = 0; i < h->count; i++) {
        const struct initramfs_entry *e = &entries[i];
        if (name_eq(name, e->name, sizeof(e->name)) &&
            e->offset <= (uint64_t)(end - base) &&
            e->size <= (uint64_t)(end - base) - e->offset) {
            *out = base + e->offset;
            *size = (size_t)e->size;
            return 1;
        }
    }
    return 0;
}
