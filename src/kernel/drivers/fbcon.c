#include <kernel/types.h>
#include <kernel/spinlock.h>
#include "font8x16.h"

extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memset(void *dst, int c, size_t n);

struct fb_state {
    uint32_t *base;
    uint32_t width;
    uint32_t height;
    uint32_t stride; /* pixels */
    uint32_t cols;
    uint32_t rows;
    uint32_t cx;
    uint32_t cy;
    uint32_t fg;
    uint32_t bg;
    int ready;
};

static struct fb_state fb;
static spinlock_t fb_lock = SPINLOCK_INIT;

static void draw_char(char c, uint32_t col, uint32_t row, uint32_t fg, uint32_t bg) {
    unsigned char uc = (unsigned char)c;
    if (uc > 127) uc = '?';
    const uint8_t *glyph = font8x16[uc];
    uint32_t x0 = col * 8;
    uint32_t y0 = row * 16;
    for (uint32_t y = 0; y < 16; y++) {
        uint8_t bits = glyph[y];
        uint32_t py = y0 + y;
        if (py >= fb.height) break;
        uint32_t *rowp = fb.base + py * fb.stride;
        for (uint32_t x = 0; x < 8; x++) {
            uint32_t px = x0 + x;
            if (px >= fb.width) break;
            rowp[px] = (bits & (1u << (7 - x))) ? fg : bg;
        }
    }
}

static void clear_cell(uint32_t col, uint32_t row) {
    draw_char(' ', col, row, fb.fg, fb.bg);
}

static void scroll_up(void) {
    uint32_t line_bytes = fb.stride * 16 * 4;
    uint32_t move_lines = (fb.rows - 1) * 16;
    /* move pixel rows up by 16 */
    uint8_t *dst = (uint8_t *)fb.base;
    uint8_t *src = (uint8_t *)fb.base + fb.stride * 16 * 4;
    size_t count = (size_t)move_lines * fb.stride * 4;
    /* memmove-like (regions overlap) */
    for (size_t i = 0; i < count; i++) dst[i] = src[i];
    /* clear last text row */
    uint32_t y_start = (fb.rows - 1) * 16;
    for (uint32_t y = y_start; y < fb.rows * 16 && y < fb.height; y++) {
        uint32_t *rowp = fb.base + y * fb.stride;
        for (uint32_t x = 0; x < fb.width; x++) rowp[x] = fb.bg;
    }
    (void)line_bytes;
}

static void newline(void) {
    fb.cx = 0;
    fb.cy++;
    if (fb.cy >= fb.rows) {
        scroll_up();
        fb.cy = fb.rows - 1;
    }
}

static void putc_unlocked(char c) {
    if (!fb.ready) return;
    if (c == '\n') { newline(); return; }
    if (c == '\r') { fb.cx = 0; return; }
    if (c == '\b') {
        if (fb.cx > 0) { fb.cx--; clear_cell(fb.cx, fb.cy); }
        return;
    }
    if (c == '\t') {
        uint32_t n = 4 - (fb.cx % 4);
        while (n--) putc_unlocked(' ');
        return;
    }
    if ((unsigned char)c < 32) return;
    draw_char(c, fb.cx, fb.cy, fb.fg, fb.bg);
    fb.cx++;
    if (fb.cx >= fb.cols) newline();
}

void fbcon_init(uint64_t base_phys, uint64_t size, uint32_t width, uint32_t height, uint32_t stride, uint32_t bpp) {
    (void)size;
    spinlock_init(&fb_lock);
    if (!base_phys || !width || !height || !stride || bpp != 32) {
        fb.ready = 0;
        return;
    }
    fb.base = (uint32_t *)(uintptr_t)(0xFFFF800000000000ULL + base_phys);
    fb.width = width;
    fb.height = height;
    fb.stride = stride;
    fb.cols = width / 8;
    fb.rows = height / 16;
    fb.cx = 0; fb.cy = 0;
    fb.fg = 0x00D8D8D8; /* light gray */
    fb.bg = 0x00101010; /* near black */
    fb.ready = 1;
    /* clear screen */
    for (uint32_t y = 0; y < height; y++) {
        uint32_t *rowp = fb.base + y * stride;
        for (uint32_t x = 0; x < width; x++) rowp[x] = fb.bg;
    }
}

int fbcon_ready(void) { return fb.ready; }

void fbcon_putc(char c) {
    uint64_t flags = spin_lock_irqsave(&fb_lock);
    putc_unlocked(c);
    spin_unlock_irqrestore(&fb_lock, flags);
}

void fbcon_write(const char *s, size_t len) {
    uint64_t flags = spin_lock_irqsave(&fb_lock);
    for (size_t i = 0; i < len; i++) putc_unlocked(s[i]);
    spin_unlock_irqrestore(&fb_lock, flags);
}
