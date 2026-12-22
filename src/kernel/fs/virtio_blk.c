#include <kernel/blkdev.h>
#include <kernel/heap.h>
#include <kernel/serial.h>
#include <kernel/vmm.h>

extern void *memset(void *dst, int c, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);

/*
 * Virtio-blk over the legacy PCI transport (PIO BAR). Synchronous:
 * one request in flight on queue 0, polling the used ring.
 *
 * Legacy register offsets (packed from BAR base):
 *   0x00 host features (read)    0x04 guest features (write)
 *   0x08 queue PFN (write)       0x0C queue size (read)
 *   0x0E queue select (write)    0x10 queue notify (write)
 *   0x12 device status (rw)      0x13 ISR status (read)
 *   0x14 device config: capacity (u64, in 512B sectors), ...
 */

static inline void outl_pci(uint32_t v) {
    __asm__ volatile("mov $0x0CF8, %%dx; outl %0, %%dx" :: "a"(v) : "dx", "memory");
}
static inline uint32_t inl_pci(void) {
    uint32_t v;
    __asm__ volatile("mov $0x0CFC, %%dx; inl %%dx, %0" : "=a"(v) :: "dx");
    return v;
}
static inline void outb_io(uint16_t port, uint8_t v) {
    __asm__ volatile("outb %0, %%dx" :: "a"(v), "d"(port));
}
static inline uint8_t inb_io(uint16_t port) {
    uint8_t v;
    __asm__ volatile("inb %%dx, %0" : "=a"(v) : "d"(port));
    return v;
}
static inline void outl_io(uint16_t port, uint32_t v) {
    __asm__ volatile("outl %0, %%dx" :: "a"(v), "d"(port));
}
static inline uint32_t inl_io(uint16_t port) {
    uint32_t v;
    __asm__ volatile("inl %%dx, %0" : "=a"(v) : "d"(port));
    return v;
}
static inline void outw_io(uint16_t port, uint16_t v) {
    __asm__ volatile("outw %0, %%dx" :: "a"(v), "d"(port));
}
static inline uint16_t inw_io(uint16_t port) {
    uint16_t v;
    __asm__ volatile("inw %%dx, %0" : "=a"(v) : "d"(port));
    return v;
}

static uint32_t pci_config_read32(int bus, int dev, int fn, int off) {
    outl_pci(0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
             ((uint32_t)fn << 8) | (uint32_t)(off & 0xFC));
    return inl_pci();
}

struct vring_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
};

struct vring_avail {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[0];
};

struct vring_used_elem {
    uint32_t id;
    uint32_t len;
};

struct vring_used {
    uint16_t flags;
    uint16_t idx;
    struct vring_used_elem ring[0];
};

struct blk_hdr {
    uint32_t type;      /* 0 = read, 1 = write */
    uint32_t reserved;
    uint64_t sector;
};

struct virtio_blk {
    uint16_t io_base;
    uint32_t queue_size;
    void *queue_mem;        /* page-aligned allocation base */
    struct vring_desc *desc;
    struct vring_avail *avail;
    struct vring_used *used;
    uint16_t avail_idx;
    uint16_t last_used_idx;
    struct blk_hdr hdr;
    uint8_t status;
    unsigned char *bounce; /* heap (HHDM) sector bounce buffer */
};

#define VIRTQ_DESC_F_NEXT 1
#define VIRTQ_DESC_F_WRITE 2

static void blk_status_set(struct virtio_blk *vb, uint8_t v) {
    outb_io(vb->io_base + 0x12, v);
}
static uint8_t blk_status_get(struct virtio_blk *vb) {
    return inb_io(vb->io_base + 0x12);
}

static int virtio_submit(struct virtio_blk *vb, int is_write, uint64_t lba,
                         uint32_t count, void *buf) {
    /* Chain: desc0 = header (out), then one desc per sector is wasteful;
     * instead desc1 = whole data buffer (contiguous bounce handled by
     * caller per sector), desc2 = status byte. Caller passes one sector
     * at a time for simplicity: count must be 1 here. */
    (void)count;
    vb->hdr.type = is_write ? 1 : 0;
    vb->hdr.reserved = 0;
    vb->hdr.sector = lba;
    vb->status = 0xFF;

    uint64_t hdr_phys = vmm_virt_to_phys(&vb->hdr);
    /* Copy through the bounce buffer: caller buffers may live on a
     * non-HHDM stack, whose virt->phys translation would be bogus. */
    if (is_write) memcpy(vb->bounce, buf, 512);
    uint64_t buf_phys = vmm_virt_to_phys(vb->bounce);
    uint64_t st_phys = vmm_virt_to_phys(&vb->status);

    vb->desc[0].addr = hdr_phys;
    vb->desc[0].len = sizeof(vb->hdr);
    vb->desc[0].flags = VIRTQ_DESC_F_NEXT;
    vb->desc[0].next = 1;

    vb->desc[1].addr = buf_phys;
    vb->desc[1].len = 512;
    vb->desc[1].flags = VIRTQ_DESC_F_NEXT | (is_write ? 0 : VIRTQ_DESC_F_WRITE);
    vb->desc[1].next = 2;

    vb->desc[2].addr = st_phys;
    vb->desc[2].len = 1;
    vb->desc[2].flags = VIRTQ_DESC_F_WRITE;
    vb->desc[2].next = 0;

    __atomic_thread_fence(__ATOMIC_RELEASE);
    uint16_t head = vb->avail_idx;
    vb->avail->ring[head % vb->queue_size] = 0;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    vb->avail->idx = (uint16_t)(vb->avail_idx + 1);
    vb->avail_idx = (uint16_t)(vb->avail_idx + 1);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    outw_io(vb->io_base + 0x10, 0); /* notify queue 0 */

    /* Poll the used ring (bounded spin). */
    for (uint64_t spin = 0; spin < 5000000ULL; spin++) {
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (vb->used->idx != vb->last_used_idx) break;
        if (spin == 4999999ULL) return -1; /* timeout */
        __asm__ volatile("pause");
    }
    struct vring_used_elem *e =
        &vb->used->ring[vb->last_used_idx % vb->queue_size];
    vb->last_used_idx = (uint16_t)(vb->last_used_idx + 1);
    (void)e;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (vb->status != 0) return -1;
    if (!is_write) memcpy(buf, vb->bounce, 512);
    return 0;
}

static int vb_read(struct blkdev *b, uint64_t lba, uint32_t count, void *buf) {
    struct virtio_blk *vb = (struct virtio_blk *)b->priv;
    unsigned char *p = (unsigned char *)buf;
    for (uint32_t i = 0; i < count; i++) {
        if (virtio_submit(vb, 0, lba + i, 1, p + i * 512) != 0) return -1;
    }
    return 0;
}

static int vb_write(struct blkdev *b, uint64_t lba, uint32_t count,
                    const void *buf) {
    struct virtio_blk *vb = (struct virtio_blk *)b->priv;
    const unsigned char *p = (const unsigned char *)buf;
    for (uint32_t i = 0; i < count; i++) {
        if (virtio_submit(vb, 1, lba + i, 1, (void *)(p + i * 512)) != 0)
            return -1;
    }
    return 0;
}

int virtio_blk_init(struct blkdev *out) {
    /* Scan bus 0 for vendor 0x1AF4 (Red Hat virtio), device 0x1001 legacy
     * transitional or 0x1042 modern. We drive the legacy PIO interface. */
    int found_dev = -1;
    uint16_t found_id = 0;
    uint32_t io_base = 0;
    for (int dev = 0; dev < 32; dev++) {
        uint32_t id = pci_config_read32(0, dev, 0, 0x00);
        uint16_t vendor = (uint16_t)id;
        uint16_t device = (uint16_t)(id >> 16);
        if (vendor != 0x1AF4) continue;
        if (device != 0x1001 && device != 0x1042) continue;
        uint32_t bar0 = pci_config_read32(0, dev, 0, 0x10);
        if (!(bar0 & 1)) continue; /* need an I/O BAR for legacy PIO */
        /* Enable I/O decoding and bus mastering for DMA. */
        uint32_t cmd = pci_config_read32(0, dev, 0, 0x04);
        uint32_t addr = 0x80000000u | ((uint32_t)dev << 11) | 0x04u;
        outl_pci(addr);
        {
            uint32_t v = cmd | 0x5u; /* IO + BUS MASTER */
            __asm__ volatile("mov $0x0CFC, %%dx; outl %0, %%dx" :: "a"(v) : "dx", "memory");
        }
        found_dev = dev;
        found_id = device;
        io_base = bar0 & ~3u;
        break;
    }
    if (found_dev < 0) return -1;

    struct virtio_blk *vb = (struct virtio_blk *)kzalloc(sizeof(*vb));
    if (!vb) return -1;
    vb->bounce = (unsigned char *)kmalloc(512);
    if (!vb->bounce) { kfree(vb); return -1; }
    vb->io_base = (uint16_t)io_base;

    /* Reset, then ACK + DRIVER. */
    blk_status_set(vb, 0);
    for (int i = 0; i < 1000000; i++) {
        if (blk_status_get(vb) == 0) break;
    }
    blk_status_set(vb, 1); /* ACKNOWLEDGE */
    blk_status_set(vb, 1 | 2); /* + DRIVER */

    /* Features: accept none (no mandatory blk features). */
    (void)inl_io(vb->io_base + 0x00);
    outl_io(vb->io_base + 0x04, 0);

    /* Queue 0 sizing + ring allocation (single page-aligned block). */
    outw_io(vb->io_base + 0x0E, 0); /* select queue 0 */
    uint32_t qsize = inw_io(vb->io_base + 0x0C);
    if (qsize == 0 || qsize > 4096) { kfree(vb); return -1; }
    vb->queue_size = qsize;

    /* Legacy virtio: used ring must be page-aligned (VRING_ALIGN=4096). */
    uint64_t desc_bytes = (uint64_t)qsize * 16;
    uint64_t avail_off = desc_bytes;
    uint64_t avail_bytes = 4 + 2ULL * qsize; /* flags, idx, ring[] */
    uint64_t used_off = (avail_off + avail_bytes + 4095ULL) & ~4095ULL;
    uint64_t used_bytes = 4 + 8ULL * qsize; /* flags, idx, ring[] */
    uint64_t total = used_off + used_bytes;
    void *raw = kmalloc((size_t)total + 8192);
    if (!raw) { kfree(vb->bounce); kfree(vb); return -1; }
    uintptr_t base = ((uintptr_t)raw + 4095) & ~(uintptr_t)4095;
    vb->queue_mem = (void *)base;
    vb->desc = (struct vring_desc *)base;
    vb->avail = (struct vring_avail *)((unsigned char *)base + avail_off);
    vb->used = (struct vring_used *)((unsigned char *)base + used_off);
    memset((void *)base, 0, (size_t)total);

    uint64_t desc_phys = vmm_virt_to_phys(vb->desc);
    outl_io(vb->io_base + 0x08, (uint32_t)(desc_phys >> 12));

    blk_status_set(vb, 1 | 2 | 4); /* + DRIVER_OK */

    /* Capacity (sectors) from device-specific config at BAR+0x14. */
    uint32_t lo = inl_io(vb->io_base + 0x14);
    uint32_t hi = inl_io(vb->io_base + 0x18);
    uint64_t sectors = ((uint64_t)hi << 32) | lo;

    out->sectors = sectors;
    out->read = vb_read;
    out->write = vb_write;
    out->priv = vb;
    serial_write("[virtio-blk] pci dev=");
    serial_write_dec64((uint64_t)found_dev);
    serial_write(" id=0x");
    serial_write_hex64(found_id);
    serial_write(" io=0x");
    serial_write_hex64(io_base);
    serial_write(" queue=");
    serial_write_dec64(qsize);
    serial_write(" sectors=");
    serial_write_dec64(sectors);
    serial_write("\n");
    return 0;
}
