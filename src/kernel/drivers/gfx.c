#include <kernel/gfx.h>
#include <kernel/spinlock.h>
#include <kernel/types.h>
#include <kernel/serial.h>

extern void *memset(void *dst, int c, size_t n);

static float my_sqrtf(float x);

void gfx_init_surface(struct gfx_surface *s, uint32_t *pixels, uint32_t width, uint32_t height, uint32_t stride){
    s->pixels = pixels;
    s->width = width;
    s->height = height;
    s->stride = stride;
}

void gfx_put_pixel(struct gfx_surface *s, uint32_t x, uint32_t y, uint32_t color){
    if (x >= s->width || y >= s->height) return;
    s->pixels[y * s->stride + x] = color;
}

uint32_t gfx_get_pixel(struct gfx_surface *s, uint32_t x, uint32_t y){
    if (x >= s->width || y >= s->height) return 0;
    return s->pixels[y * s->stride + x];
}

void gfx_hline(struct gfx_surface *s, uint32_t x, uint32_t y, uint32_t w, uint32_t color){
    if (y >= s->height) return;
    if (x >= s->width) return;
    uint32_t end = x + w;
    if (end > s->width) end = s->width;
    uint32_t *row = s->pixels + y * s->stride + x;
    for (uint32_t i = x; i < end; i++) row[i] = color;
}

void gfx_vline(struct gfx_surface *s, uint32_t x, uint32_t y, uint32_t h, uint32_t color){
    if (x >= s->width) return;
    if (y >= s->height) return;
    uint32_t end = y + h;
    if (end > s->height) end = s->height;
    for (uint32_t i = y; i < end; i++) s->pixels[i * s->stride + x] = color;
}

void gfx_rect(struct gfx_surface *s, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color){
    gfx_hline(s, x, y, w, color);
    gfx_hline(s, x, y + h - 1, w, color);
    gfx_vline(s, x, y, h, color);
    gfx_vline(s, x + w - 1, y, h, color);
}

void gfx_fill_rect(struct gfx_surface *s, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color){
    if (x >= s->width || y >= s->height) return;
    uint32_t end_x = x + w; if (end_x > s->width) end_x = s->width;
    uint32_t end_y = y + h; if (end_y > s->height) end_y = s->height;
    for (uint32_t cy = y; cy < end_y; cy++){
        uint32_t *row = s->pixels + cy * s->stride + x;
        for (uint32_t cx = x; cx < end_x; cx++) row[cx] = color;
    }
}

void gfx_line(struct gfx_surface *s, int x0, int y0, int x1, int y1, uint32_t color){
    int dx = x1 - x0; if (dx < 0) dx = -dx;
    int dy = y1 - y0; if (dy < 0) dy = -dy;
    int sx = x0 < x1 ? 1 : -1;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;

    while (1){
        if (x0 >= 0 && x0 < (int)s->width && y0 >= 0 && y0 < (int)s->height)
            gfx_put_pixel(s, (uint32_t)x0, (uint32_t)y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy){ err -= dy; x0 += sx; }
        if (e2 < dx){ err += dx; y0 += sy; }
    }
}

void gfx_circle(struct gfx_surface *s, int x0, int y0, int radius, uint32_t color){
    int x = radius, y = 0;
    int err = 0;
    while (x >= y){
        gfx_put_pixel(s, x0 + x, y0 + y, color);
        gfx_put_pixel(s, x0 + y, y0 + x, color);
        gfx_put_pixel(s, x0 - y, y0 + x, color);
        gfx_put_pixel(s, x0 - x, y0 + y, color);
        gfx_put_pixel(s, x0 - x, y0 - y, color);
        gfx_put_pixel(s, x0 - y, y0 - x, color);
        gfx_put_pixel(s, x0 + y, y0 - x, color);
        gfx_put_pixel(s, x0 + x, y0 - y, color);
        y++;
        err += 1 + 2*y;
        if (2*(err-x) + 1 > 0){ x--; err += 1 - 2*x; }
    }
}

void gfx_fill_circle(struct gfx_surface *s, int x0, int y0, int radius, uint32_t color){
    for (int dy = -radius; dy <= radius; dy++){
        int dx = (int)my_sqrtf((float)(radius*radius - dy*dy));
        gfx_hline(s, x0 - dx, y0 + dy, 2*dx + 1, color);
    }
}

void gfx_blit(struct gfx_surface *dst, uint32_t dx, uint32_t dy,
              const struct gfx_surface *src, uint32_t sx, uint32_t sy,
              uint32_t w, uint32_t h){
    if (dx >= dst->width || dy >= dst->height) return;
    uint32_t end_x = dx + w; if (end_x > dst->width) end_x = dst->width;
    uint32_t end_y = dy + h; if (end_y > dst->height) end_y = dst->height;
    uint32_t src_end_x = sx + (end_x - dx);
    uint32_t src_end_y = sy + (end_y - dy);
    if (src_end_x > src->width) src_end_x = src->width;
    if (src_end_y > src->height) src_end_y = src->height;
    for (uint32_t cy = dy, syy = sy; cy < end_y && syy < src_end_y; cy++, syy++){
        const uint32_t *srow = src->pixels + syy * src->stride + sx;
        uint32_t *drow = dst->pixels + cy * dst->stride + dx;
        for (uint32_t cx = dx; cx < end_x; cx++) drow[cx] = srow[cx - dx + sx];
    }
}

void gfx_clear(struct gfx_surface *s, uint32_t color){
    size_t n = (size_t)s->height * s->stride;
    for (size_t i = 0; i < n; i++) s->pixels[i] = color;
}

static float my_sqrtf(float x){
    if (x <= 0) return 0;
    float g = x;
    for (int i = 0; i < 8; i++) g = 0.5f * (g + x / g);
    return g;
}
