#include <kernel/slab.h>
#include <kernel/heap.h>

#define SLAB_CHUNK_OBJECTS 32

struct kmem_cache *kmem_cache_create(const char *name, size_t size) {
    struct kmem_cache *c = kzalloc(sizeof(*c));
    if (!c) return NULL;
    if (size < sizeof(void *)) size = sizeof(void *);
    size = (size + 15) & ~(size_t)15;

    uint32_t n = 0;
    while (name[n] && n < sizeof(c->name) - 1) { c->name[n] = name[n]; n++; }
    c->object_size = size;
    c->chunk_objects = SLAB_CHUNK_OBJECTS;
    spinlock_init(&c->lock);
    return c;
}

void *kmem_cache_alloc(struct kmem_cache *c) {
    if (!c) return NULL;
    uint64_t flags = spin_lock_irqsave(&c->lock);
    if (!c->free_list) {
        size_t bytes = c->object_size * c->chunk_objects;
        uint8_t *chunk = (uint8_t *)kmalloc(bytes);
        if (!chunk) { spin_unlock_irqrestore(&c->lock, flags); return NULL; }
        for (size_t i = 0; i + c->object_size <= bytes; i += c->object_size) {
            void **next = (void **)(chunk + i);
            *next = c->free_list;
            c->free_list = chunk + i;
        }
        c->chunks++;
    }

    void *obj = c->free_list;
    c->free_list = *(void **)obj;
    c->allocations++;
    spin_unlock_irqrestore(&c->lock, flags);
    return obj;
}

void kmem_cache_free(struct kmem_cache *c, void *obj) {
    if (!c || !obj) return;
    uint64_t flags = spin_lock_irqsave(&c->lock);
    *(void **)obj = c->free_list;
    c->free_list = obj;
    spin_unlock_irqrestore(&c->lock, flags);
}
