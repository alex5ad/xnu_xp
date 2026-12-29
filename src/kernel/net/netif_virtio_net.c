/**
 * @file
 * Virtio-net over legacy PCI (PIO BAR), modeled on src/kernel/fs/virtio_blk.c.
 *
 * Provides an lwIP netif ("vn0") for IPv4 TCP/UDP over virtio-net.
 * Single-CPU polling driver: RX is polled by the lwIP tcpip thread / socket
 * layer, TX is submitted and polled for completion.
 */

#include <kernel/heap.h>
#include <kernel/proc.h>
#include <kernel/serial.h>
#include <kernel/spinlock.h>
#include <kernel/vmm.h>

#include "lwip/tcpip.h"
#include "lwip/def.h"
#include "lwip/err.h"
#include "lwip/mem.h"
#include "lwip/netif.h"
#include "lwip/opt.h"
#include "lwip/pbuf.h"
#include "lwip/sys.h"
#include "lwip/tcpip.h"
#include "lwip/etharp.h"

extern void *memset(void *dst, int c, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);

/* lwIP's ethernet_input is defined in netif/ethernet.c but not declared
 * in a public header. Declare it here for netif_add(). */
extern err_t ethernet_input(struct pbuf *p, struct netif *netif);

/* ------------------------------------------------------------------ */
/* PIO helpers                                                        */
/* ------------------------------------------------------------------ */

static inline void outl_pci(uint32_t v) {
    __asm__ volatile("mov $0x0CF8, %%dx; outl %0, %%dx" ::"a"(v) : "dx", "memory");
}
static inline uint32_t inl_pci(void) {
    uint32_t v;
    __asm__ volatile("mov $0x0CFC, %%dx; inl %%dx, %0" : "=a"(v) :: "dx");
    return v;
}
static inline void outb_io(uint16_t port, uint8_t v) {
    __asm__ volatile("outb %0, %%dx" ::"a"(v), "d"(port));
}
static inline uint8_t inb_io(uint16_t port) {
    uint8_t v;
    __asm__ volatile("inb %%dx, %0" : "=a"(v) : "d"(port));
    return v;
}
static inline void outl_io(uint16_t port, uint32_t v) {
    __asm__ volatile("outl %0, %%dx" ::"a"(v), "d"(port));
}
static inline uint32_t inl_io(uint16_t port) {
    uint32_t v;
    __asm__ volatile("inl %%dx, %0" : "=a"(v) : "d"(port));
    return v;
}
static inline void outw_io(uint16_t port, uint16_t v) {
    __asm__ volatile("outw %0, %%dx" ::"a"(v), "d"(port));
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

/* ------------------------------------------------------------------ */
/* Virtio ring                                                        */
/* ------------------------------------------------------------------ */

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

#define VIRTQ_DESC_F_NEXT   1
#define VIRTQ_DESC_F_WRITE  2

#define VIRTIO_NET_F_MAC    5

/* Legacy virtio-net header (prepended to every RX/TX buffer). */
struct virtio_net_hdr {
    uint8_t flags;
    uint8_t gso_type;
    uint16_t hdr_len;
    uint16_t gso_size;
    uint16_t csum_start;
    uint16_t csum_offset;
    uint16_t num_buffers;
} __attribute__((packed));

/* ------------------------------------------------------------------ */
/* Driver state                                                       */
/* ------------------------------------------------------------------ */

struct virtio_net {
    uint16_t io_base;
    uint32_t queue_size;
    void *queue_mem[2];     /* page-aligned ring base per queue */
    struct vring_desc *desc[2];
    struct vring_avail *avail[2];
    struct vring_used *used[2];
    uint16_t avail_idx[2];
    uint16_t last_used_idx[2];
    uint8_t mac[6];
    uint8_t status;
    struct netif *netif;    /* lwIP netif */
    uint8_t *rx_buf[16];    /* RX data buffers (HHDM) */
    uint64_t rx_buf_phys[16];
};

static struct virtio_net *g_vn;

/* ------------------------------------------------------------------ */
/* Status helpers                                                     */
/* ------------------------------------------------------------------ */

static void vn_status_set(struct virtio_net *vn, uint8_t v) {
    outb_io(vn->io_base + 0x12, v);
}
static uint8_t vn_status_get(struct virtio_net *vn) {
    return inb_io(vn->io_base + 0x12);
}

/* ------------------------------------------------------------------ */
/* Virtqueue submission                                               */
/* ------------------------------------------------------------------ */

/* Submit one descriptor chain on queue q (head index = q*3).  Returns 0
 * on success, -1 on timeout.  is_write: data buffer direction. */
static int vn_submit_chain(struct virtio_net *vn, int q, uint64_t hdr_phys,
                           uint64_t data_phys, uint32_t data_len,
                           int data_is_write) {
    if (data_len > 2048) return -1;
    vn->status = 0xFF;

    int base = q * 3;
    struct vring_desc *d = vn->desc[q];

    d[base + 0].addr = hdr_phys;
    d[base + 0].len = sizeof(struct virtio_net_hdr);
    d[base + 0].flags = VIRTQ_DESC_F_NEXT;
    d[base + 0].next = (uint16_t)(base + 1);

    d[base + 1].addr = data_phys;
    d[base + 1].len = data_len;
    d[base + 1].flags = VIRTQ_DESC_F_NEXT |
                        (data_is_write ? VIRTQ_DESC_F_WRITE : 0);
    d[base + 1].next = (uint16_t)(base + 2);

    d[base + 2].addr = (uint64_t)&vn->status;
    d[base + 2].len = 1;
    d[base + 2].flags = VIRTQ_DESC_F_WRITE;
    d[base + 2].next = 0;

    __atomic_thread_fence(__ATOMIC_RELEASE);
    uint16_t head = vn->avail_idx[q];
    vn->avail[q]->ring[head % vn->queue_size] = (uint16_t)base;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    vn->avail[q]->idx = (uint16_t)(vn->avail_idx[q] + 1);
    vn->avail_idx[q] = (uint16_t)(vn->avail_idx[q] + 1);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    outw_io(vn->io_base + 0x10, (uint16_t)q); /* notify queue q */

    for (uint64_t spin = 0; spin < 5000000ULL; spin++) {
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (vn->used[q]->idx != vn->last_used_idx[q]) break;
        if (spin == 4999999ULL) return -1;
        __asm__ volatile("pause");
    }
    vn->last_used_idx[q] = (uint16_t)(vn->last_used_idx[q] + 1);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return vn->status == 0 ? 0 : -1;
}

/* ------------------------------------------------------------------ */
/* lwIP netif callbacks                                               */
/* ------------------------------------------------------------------ */

/* lwIP calls this to transmit a pbuf. */
static err_t vn_output(struct netif *netif, struct pbuf *p,
                       const struct ip4_addr *addr) {
    (void)addr;
    struct virtio_net *vn = (struct virtio_net *)netif->state;
    if (!vn) return ERR_IF;

    /* Copy pbuf payload into a bounce buffer (virtio needs a contiguous
     * physical region per descriptor; pbuf chains would need multiple
     * descriptors - for v1 use a single bounce buffer). */
    static uint8_t tx_buf[2048];
    static spinlock_t tx_lock = SPINLOCK_INIT;

    uint64_t flags = spin_lock_irqsave(&tx_lock);
    uint16_t total = 0;
    for (struct pbuf *q = p; q != NULL; q = q->next) {
        memcpy(tx_buf + total, q->payload, q->len);
        total += q->len;
    }
    if (total > sizeof(tx_buf)) {
        spin_unlock_irqrestore(&tx_lock, flags);
        return ERR_MEM;
    }

    struct virtio_net_hdr hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.num_buffers = 0;
    uint64_t hdr_phys = vmm_virt_to_phys(&hdr);
    uint64_t data_phys = vmm_virt_to_phys(tx_buf);

    int rc = vn_submit_chain(vn, 1, hdr_phys, data_phys, total, 0);
    spin_unlock_irqrestore(&tx_lock, flags);
    return rc == 0 ? ERR_OK : ERR_IF;
}

/* Deliver a received pbuf to lwIP. */
static void vn_input(struct virtio_net *vn, uint8_t *data, uint16_t len) {
    struct netif *netif = vn->netif;
    if (!netif) return;

    struct pbuf *p = pbuf_alloc(PBUF_RAW, len, PBUF_POOL);
    if (!p) return;
    memcpy(p->payload, data, len);
    netif->input(p, netif);
}

/* Poll the RX queue for received frames.  Call periodically from the
 * tcpip thread / socket layer. */
void vn_poll_rx(void) {
    struct virtio_net *vn = g_vn;
    if (!vn) return;

    while (vn->used[0]->idx != vn->last_used_idx[0]) {
        struct vring_used_elem *e =
            &vn->used[0]->ring[vn->last_used_idx[0] % vn->queue_size];
        vn->last_used_idx[0] = (uint16_t)(vn->last_used_idx[0] + 1);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);

        /* Descriptor chain base = used->id (we queued base indices). */
        uint16_t base = e->id;
        uint32_t data_len = vn->desc[0][base + 1].len - sizeof(struct virtio_net_hdr);
        if (data_len > 0 && data_len <= 2048) {
            uint8_t *rx_data = vn->rx_buf[base / 3];
            vn_input(vn, rx_data, data_len);
        }

        /* Re-submit the RX buffer for reuse. */
        struct virtio_net_hdr hdr;
        memset(&hdr, 0, sizeof(hdr));
        hdr.num_buffers = 0;
        uint64_t hdr_phys = vmm_virt_to_phys(&hdr);
        uint64_t data_phys = vn->rx_buf_phys[base / 3];
        vn_submit_chain(vn, 0, hdr_phys, data_phys, 2048, 1);
    }
}

/* ------------------------------------------------------------------ */
/* Initialization                                                     */
/* ------------------------------------------------------------------ */

static err_t vn_init(struct netif *netif) {
    (void)netif;
    return ERR_OK;
}

int virtio_net_init(void) {
    /* Scan bus 0 for vendor 0x1AF4 (virtio), device 0x1004 (legacy net)
     * or 0x1041 (modern net). */
    int found_dev = -1;
    uint16_t io_base = 0;
    for (int dev = 0; dev < 32; dev++) {
        uint32_t id = pci_config_read32(0, dev, 0, 0x00);
        uint16_t vendor = (uint16_t)id;
        uint16_t device = (uint16_t)(id >> 16);
        if (vendor != 0x1AF4) continue;
        if (device != 0x1004 && device != 0x1041) continue;
        uint32_t bar0 = pci_config_read32(0, dev, 0, 0x10);
        if (!(bar0 & 1)) continue;
        uint32_t cmd = pci_config_read32(0, dev, 0, 0x04);
        uint32_t addr = 0x80000000u | ((uint32_t)dev << 11) | 0x04u;
        outl_pci(addr);
        {
            uint32_t v = cmd | 0x5u;
            __asm__ volatile("mov $0x0CFC, %%dx; outl %0, %%dx" :: "a"(v)
                             : "dx", "memory");
        }
        found_dev = dev;
        io_base = (uint16_t)(bar0 & ~3u);
        break;
    }
    if (found_dev < 0) {
        serial_write("[virtio-net] no device found\n");
        return -1;
    }

    struct virtio_net *vn = (struct virtio_net *)kzalloc(sizeof(*vn));
    if (!vn) return -1;
    vn->io_base = io_base;
    g_vn = vn;

    /* Read MAC address from device config (legacy: BAR+0x00, 6 bytes). */
    for (int i = 0; i < 6; i++) vn->mac[i] = inb_io(io_base + i);

    /* Reset + ACK + DRIVER. */
    vn_status_set(vn, 0);
    for (int i = 0; i < 1000000; i++) {
        if (vn_status_get(vn) == 0) break;
    }
    vn_status_set(vn, 1);
    vn_status_set(vn, 1 | 2);

    /* Features: none required. */
    (void)inl_io(io_base + 0x00);
    outl_io(io_base + 0x04, 0);

    /* Set up both queues (0 = RX, 1 = TX). */
    for (int q = 0; q < 2; q++) {
        outw_io(io_base + 0x0E, (uint16_t)q);
        uint32_t qsize = inw_io(io_base + 0x0C);
        if (qsize == 0 || qsize > 4096) { kfree(vn); return -1; }
        vn->queue_size = qsize;

        uint64_t desc_bytes = (uint64_t)qsize * 16;
        uint64_t avail_off = desc_bytes;
        uint64_t avail_bytes = 4 + 2ULL * qsize;
        uint64_t used_off = (avail_off + avail_bytes + 4095ULL) & ~4095ULL;
        uint64_t used_bytes = 4 + 8ULL * qsize;
        uint64_t total = used_off + used_bytes;
        void *raw = kmalloc((size_t)total + 8192);
        if (!raw) { kfree(vn); return -1; }
        uintptr_t base = ((uintptr_t)raw + 4095) & ~(uintptr_t)4095;
        vn->queue_mem[q] = (void *)base;
        vn->desc[q] = (struct vring_desc *)base;
        vn->avail[q] = (struct vring_avail *)((unsigned char *)base + avail_off);
        vn->used[q] = (struct vring_used *)((unsigned char *)base + used_off);
        memset((void *)base, 0, (size_t)total);

        uint64_t desc_phys = vmm_virt_to_phys(vn->desc[q]);
        outl_io(io_base + 0x08, (uint32_t)(desc_phys >> 12));
        vn->avail_idx[q] = 0;
        vn->last_used_idx[q] = 0;
    }

    /* Allocate RX data buffers. */
    for (int i = 0; i < 16; i++) {
        vn->rx_buf[i] = (uint8_t *)kmalloc(2048);
        if (!vn->rx_buf[i]) { kfree(vn); return -1; }
        vn->rx_buf_phys[i] = vmm_virt_to_phys(vn->rx_buf[i]);
    }

    vn_status_set(vn, 1 | 2 | 4); /* DRIVER_OK */

    /* Submit initial RX buffers. */
    struct virtio_net_hdr hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.num_buffers = 0;
    for (int i = 0; i < 16; i++) {
        uint64_t hdr_phys = vmm_virt_to_phys(&hdr);
        vn_submit_chain(vn, 0, hdr_phys, vn->rx_buf_phys[i], 2048, 1);
    }

    /* Register lwIP netif. */
    static struct netif vn_netif;
    ip4_addr_t ipaddr, netmask, gw;
    IP4_ADDR(&ipaddr, 10, 0, 2, 15);
    IP4_ADDR(&netmask, 255, 255, 255, 0);
    IP4_ADDR(&gw, 10, 0, 2, 2);

    netif_add(&vn_netif, &ipaddr, &netmask, &gw, vn, vn_init, ethernet_input);
    vn_netif.output = vn_output;
    netif_set_default(&vn_netif);
    netif_set_up(&vn_netif);
    vn->netif = &vn_netif;

    serial_write("[virtio-net] pci dev=");
    serial_write_dec64(found_dev);
    serial_write(" io=0x");
    serial_write_hex64(io_base);
    serial_write(" mac=");
    for (int i = 0; i < 6; i++) {
        serial_write_hex64(vn->mac[i]);
        if (i < 5) serial_write(":");
    }
    serial_write("\n");
    return 0;
}

/* ------------------------------------------------------------------ */
/* xnu_xp network initialization                                      */
/* ------------------------------------------------------------------ */

static void lwip_rx_poll_thread(void *arg) {
    (void)arg;
    for (;;) {
        vn_poll_rx();
        sys_check_timeouts();
        sys_msleep(10);
    }
}

/* Initialize the virtio-net device, lwIP TCP/IP stack, and start the RX
 * poll thread.  Called from kmain() after the scheduler is running. */
int net_init(void) {
    if (virtio_net_init() != 0) return -1;

    /* lwIP tcpip thread: processes netif/socket messages and timers. */
    tcpip_init(NULL, NULL);

    /* RX poll thread: polls virtio-net RX queue and feeds lwIP. */
    struct task *t = task_create_kernel("lwip-rx", lwip_rx_poll_thread, NULL);
    if (!t) return -1;

    serial_write("[net] lwIP TCP/IP stack initialized\n");
    return 0;
}
