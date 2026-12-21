#pragma once
#include <kernel/types.h>
#include <kernel/spinlock.h>

/*
 * M1 slab-style object cache. It sits above the page-backed heap and
 * recycles fixed-size objects via a per-cache free list.
 */
struct kmem_cache {
    char name[24];
    size_t object_size;
    size_t chunk_objects;
    spinlock_t lock;
    void *free_list;
    uint64_t chunks;
    uint64_t allocations;
};

struct kmem_cache *kmem_cache_create(const char *name, size_t size);
void *kmem_cache_alloc(struct kmem_cache *c);
void kmem_cache_free(struct kmem_cache *c, void *obj);
