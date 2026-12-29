#pragma once
#include <kernel/types.h>

void fbcon_init(uint64_t base_phys, uint64_t size, uint32_t width, uint32_t height, uint32_t stride, uint32_t bpp);
int fbcon_ready(void);
void fbcon_putc(char c);
void fbcon_write(const char *s, size_t len);
void fbcon_draw_logo(void);
void fbcon_cursor_enable(int enable);
void fbcon_cursor_set(uint32_t x, uint32_t y);
void fbcon_cursor_get(uint32_t *x, uint32_t *y);
void fbcon_set_colors(uint32_t fg, uint32_t bg);
void fbcon_clear(void);
void fbcon_scroll_region(uint32_t top, uint32_t bottom);
void fbcon_set_cursor_color(uint32_t color);
uint32_t fbcon_get_cursor_color(void);
