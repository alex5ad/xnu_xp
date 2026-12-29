#pragma once
#include <stddef.h>
#include <stdint.h>

#define GFX_COLOR_RGB(r,g,b) (((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))
#define GFX_COLOR_R(c) (((c) >> 16) & 0xFF)
#define GFX_COLOR_G(c) (((c) >> 8) & 0xFF)
#define GFX_COLOR_B(c) ((c) & 0xFF)

#define GFX_BLACK    0x00000000
#define GFX_WHITE    0x00FFFFFF
#define GFX_RED      0x00FF0000
#define GFX_GREEN    0x0000FF00
#define GFX_BLUE     0x000000FF
#define GFX_YELLOW   0x00FFFF00
#define GFX_CYAN     0x0000FFFF
#define GFX_MAGENTA  0x00FF00FF
#define GFX_GRAY     0x00808080

struct gfx_surface {
    uint32_t *pixels;
    uint32_t width;
    uint32_t height;
    uint32_t stride; /* pixels per row */
    int mapped;      /* 1 if mmap'd, 0 if using write syscalls */
};

struct fb_info {
    unsigned long base;
    unsigned long size;
    unsigned width;
    unsigned height;
    unsigned stride;
    unsigned bpp;
};

int gfx_open_framebuffer(const char *path);
int gfx_get_info(int fd, struct fb_info *info);
int gfx_mmap_framebuffer(int fd, struct gfx_surface *s);
void gfx_unmap_framebuffer(struct gfx_surface *s);

void gfx_put_pixel(struct gfx_surface *s, uint32_t x, uint32_t y, uint32_t color);
uint32_t gfx_get_pixel(struct gfx_surface *s, uint32_t x, uint32_t y);

void gfx_hline(struct gfx_surface *s, uint32_t x, uint32_t y, uint32_t w, uint32_t color);
void gfx_vline(struct gfx_surface *s, uint32_t x, uint32_t y, uint32_t h, uint32_t color);
void gfx_rect(struct gfx_surface *s, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);
void gfx_fill_rect(struct gfx_surface *s, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);

void gfx_line(struct gfx_surface *s, int x0, int y0, int x1, int y1, uint32_t color);

void gfx_circle(struct gfx_surface *s, int x0, int y0, int radius, uint32_t color);
void gfx_fill_circle(struct gfx_surface *s, int x0, int y0, int radius, uint32_t color);

void gfx_blit(struct gfx_surface *dst, uint32_t dx, uint32_t dy,
              const struct gfx_surface *src, uint32_t sx, uint32_t sy,
              uint32_t w, uint32_t h);

void gfx_clear(struct gfx_surface *s, uint32_t color);

void gfx_draw_char(struct gfx_surface *s, uint32_t x, uint32_t y, char c, uint32_t fg, uint32_t bg);
void gfx_draw_string(struct gfx_surface *s, uint32_t x, uint32_t y, const char *str, uint32_t fg, uint32_t bg);
