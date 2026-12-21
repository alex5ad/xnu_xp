#pragma once
#include <kernel/types.h>
__attribute__((noreturn)) void panic(const char *msg, uint64_t code);
void klog(const char *s);
void klogf_u64(const char *prefix, uint64_t v);
#define ASSERT(x) do { if (!(x)) panic("ASSERT: " #x, 0); } while (0)
