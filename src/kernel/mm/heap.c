#include <kernel/heap.h>
#include <kernel/pmm.h>
#include <kernel/serial.h>
#include <kernel/panic.h>
#include <kernel/spinlock.h>

/*
 * Early-kernel heap: first-fit free list over HHDM-mapped PMM pages.
 * Spinlock-protected for SMP safety (M1).
 */
struct block {
    size_t size;          /* payload size */
    uint8_t free;
    uint8_t _pad[7];
    struct block *next;
};

static struct block *head;
static uint8_t *heap_end;
static uint8_t *heap_limit;
static uint64_t hhdm_base;
static spinlock_t heap_lock = SPINLOCK_INIT;

#define HEAP_INITIAL_PAGES 256 /* 1MB */
#define MIN_SPLIT 32

static void heap_grow(size_t need) {
    size_t bytes = need + sizeof(struct block) + PAGE_SIZE;
    size_t pages = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    paddr_t pa = pmm_alloc_contiguous(pages);
    if (!pa) return;

    uint8_t *va = (uint8_t *)(hhdm_base + pa);
    struct block *b = (struct block *)va;
    b->size = pages * PAGE_SIZE - sizeof(struct block);
    b->free = 1;
    b->next = NULL;
    if (head == NULL) {
        head = b;
    } else {
        struct block *t = head;
        while (t->next) t = t->next;
        t->next = b;
    }
    heap_end = va + pages * PAGE_SIZE;
    if (heap_end > heap_limit) heap_limit = heap_end;
}

void heap_init(void) {
    /* get hhdm from bootinfo via linker? simpler: use constant */
    hhdm_base = 0xFFFF800000000000ULL;
    head = NULL;
    heap_end = NULL;
    heap_limit = NULL;
    spinlock_init(&heap_lock);
    heap_grow(HEAP_INITIAL_PAGES * PAGE_SIZE);
    serial_write("[heap] initialized (PMM-backed, spinlock)\n");
}

static size_t align16(size_t n) { return (n + 15) & ~(size_t)15; }

static void *kmalloc_locked(size_t size) {
    struct block *cur = head;
    while (cur) {
        if (cur->free && cur->size >= size) {
            if (cur->size >= size + sizeof(struct block) + MIN_SPLIT) {
                struct block *nb = (struct block *)((uint8_t *)cur + sizeof(struct block) + size);
                nb->size = cur->size - size - sizeof(struct block);
                nb->free = 1;
                nb->next = cur->next;
                cur->next = nb;
                cur->size = size;
            }
            cur->free = 0;
            return (uint8_t *)cur + sizeof(struct block);
        }
        cur = cur->next;
    }
    return NULL;
}

void *kmalloc(size_t size) {
    if (size == 0) return NULL;
    size = align16(size);
    uint64_t flags = spin_lock_irqsave(&heap_lock);
    void *p = kmalloc_locked(size);
    if (!p) {
        heap_grow(size);
        p = kmalloc_locked(size);
    }
    spin_unlock_irqrestore(&heap_lock, flags);
    return p;
}

void *kzalloc(size_t size) {
    void *p = kmalloc(size);
    if (!p) return NULL;
    uint8_t *b = (uint8_t *)p;
    for (size_t i = 0; i < size; i++) b[i] = 0;
    return p;
}

void kfree(void *ptr) {
    if (!ptr) return;
    uint64_t flags = spin_lock_irqsave(&heap_lock);
    struct block *b = (struct block *)((uint8_t *)ptr - sizeof(struct block));
    b->free = 1;
    /* coalesce */
    struct block *cur = head;
    while (cur && cur->next) {
        if (cur->free && cur->next->free) {
            uint8_t *end = (uint8_t *)cur + sizeof(struct block) + cur->size;
            if ((uint8_t *)cur->next == end) {
                cur->size += sizeof(struct block) + cur->next->size;
                cur->next = cur->next->next;
                continue;
            }
        }
        cur = cur->next;
    }
    spin_unlock_irqrestore(&heap_lock, flags);
}

void heap_dump(void) {
    size_t freeb = 0, usedb = 0;
    for (struct block *c = head; c; c = c->next) {
        if (c->free) freeb += c->size; else usedb += c->size;
    }
    serial_write("[heap] used="); serial_write_dec64(usedb);
    serial_write(" free="); serial_write_dec64(freeb); serial_write("\n");
}
