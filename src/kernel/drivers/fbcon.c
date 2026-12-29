#include <kernel/types.h>
#include <kernel/spinlock.h>
#include <kernel/gfx.h>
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
    uint32_t cursor_color;
    int cursor_on;
    int cursor_visible;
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
    uint32_t move_lines = (fb.rows - 1) * 16;
    uint8_t *dst = (uint8_t *)fb.base;
    uint8_t *src = (uint8_t *)fb.base + fb.stride * 16 * 4;
    size_t count = (size_t)move_lines * fb.stride * 4;
    for (size_t i = 0; i < count; i++) dst[i] = src[i];
    uint32_t y_start = (fb.rows - 1) * 16;
    for (uint32_t y = y_start; y < fb.rows * 16 && y < fb.height; y++) {
        uint32_t *rowp = fb.base + y * fb.stride;
        for (uint32_t x = 0; x < fb.width; x++) rowp[x] = fb.bg;
    }
}

static void newline(void) {
    fb.cx = 0;
    fb.cy++;
    if (fb.cy >= fb.rows) {
        scroll_up();
        fb.cy = fb.rows - 1;
    }
}

static void draw_cursor(void){
    if (!fb.cursor_visible || !fb.ready) return;
    uint32_t x = fb.cx * 8;
    uint32_t y = fb.cy * 16;
    for (uint32_t i = 0; i < 16 && y + i < fb.height; i++){
        if (x < fb.width) fb.base[(y + i) * fb.stride + x] = fb.cursor_color;
    }
}

static void erase_cursor(void){
    if (!fb.ready) return;
    uint32_t x = fb.cx * 8;
    uint32_t y = fb.cy * 16;
    if (x < fb.width && y < fb.height){
        /* redraw the character under cursor with bg */
        for (uint32_t i = 0; i < 16 && y + i < fb.height; i++){
            if (x < fb.width) fb.base[(y + i) * fb.stride + x] = fb.bg;
        }
    }
}

static void putc_unlocked(char c) {
    if (!fb.ready) return;
    erase_cursor();
    if (c == '\n') { newline(); draw_cursor(); return; }
    if (c == '\r') { fb.cx = 0; draw_cursor(); return; }
    if (c == '\b') {
        if (fb.cx > 0) { fb.cx--; clear_cell(fb.cx, fb.cy); }
        draw_cursor();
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
    draw_cursor();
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
    fb.cursor_color = 0x0000FFFF; /* cyan cursor */
    fb.cursor_on = 1;
    fb.cursor_visible = 0;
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

void fbcon_cursor_enable(int enable){
    uint64_t flags = spin_lock_irqsave(&fb_lock);
    erase_cursor();
    fb.cursor_visible = enable ? 1 : 0;
    if (enable) draw_cursor();
    spin_unlock_irqrestore(&fb_lock, flags);
}

void fbcon_cursor_set(uint32_t x, uint32_t y){
    uint64_t flags = spin_lock_irqsave(&fb_lock);
    erase_cursor();
    if (x < fb.cols) fb.cx = x;
    if (y < fb.rows) fb.cy = y;
    draw_cursor();
    spin_unlock_irqrestore(&fb_lock, flags);
}

void fbcon_cursor_get(uint32_t *x, uint32_t *y){
    uint64_t flags = spin_lock_irqsave(&fb_lock);
    if (x) *x = fb.cx;
    if (y) *y = fb.cy;
    spin_unlock_irqrestore(&fb_lock, flags);
}

void fbcon_set_colors(uint32_t fg, uint32_t bg){
    uint64_t flags = spin_lock_irqsave(&fb_lock);
    erase_cursor();
    fb.fg = fg;
    fb.bg = bg;
    draw_cursor();
    spin_unlock_irqrestore(&fb_lock, flags);
}

void fbcon_clear(void){
    uint64_t flags = spin_lock_irqsave(&fb_lock);
    erase_cursor();
    for (uint32_t y = 0; y < fb.height; y++) {
        uint32_t *rowp = fb.base + y * fb.stride;
        for (uint32_t x = 0; x < fb.width; x++) rowp[x] = fb.bg;
    }
    fb.cx = 0; fb.cy = 0;
    draw_cursor();
    spin_unlock_irqrestore(&fb_lock, flags);
}

void fbcon_scroll_region(uint32_t top, uint32_t bottom){
    (void)top;(void)bottom;
}

void fbcon_set_cursor_color(uint32_t color){
    uint64_t flags = spin_lock_irqsave(&fb_lock);
    erase_cursor();
    fb.cursor_color = color;
    draw_cursor();
    spin_unlock_irqrestore(&fb_lock, flags);
}

uint32_t fbcon_get_cursor_color(void){
    return fb.cursor_color;
}

void fbcon_draw_logo(void){
    if (!fb.ready) return;
    uint32_t w = fb.width, h = fb.height;
    uint32_t border = 0x00D8D8D8;
    uint32_t title_bg = 0x00101010;
    for (uint32_t y = 0; y < 8 && y < h; y++) {
        uint32_t *rowp = fb.base + y * fb.stride;
        for (uint32_t x = 0; x < w; x++) rowp[x] = border;
    }
    for (uint32_t y = h - 8; y < h; y++) {
        uint32_t *rowp = fb.base + y * fb.stride;
        for (uint32_t x = 0; x < w; x++) rowp[x] = border;
    }
    for (uint32_t y = 8; y < h - 8; y++) {
        uint32_t *rowp = fb.base + y * fb.stride;
        for (uint32_t x = 0; x < 8 && x < w; x++) rowp[x] = border;
        for (uint32_t x = w - 8; x < w; x++) rowp[x] = border;
    }
    const char *title = "xnu_xp";
    size_t tlen = 6;
    uint32_t tx = (w - tlen * 8) / 2;
    uint32_t ty = (h - 16) / 2;
    for (size_t i = 0; i < tlen; i++) {
        draw_char(title[i], tx / 8, ty / 16, border, title_bg);
        tx += 8;
    }
}
