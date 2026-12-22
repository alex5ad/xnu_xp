#pragma once
#include <kernel/types.h>

void fbcon_init(uint64_t base_phys, uint64_t size, uint32_t width, uint32_t height, uint32_t stride, uint32_t bpp);
int fbcon_ready(void);
void fbcon_putc(char c);
void fbcon_write(const char *s, size_t len);
