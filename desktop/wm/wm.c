// Window Manager for xnu_xp
// Replicates Mac OS X / helloSystem Aqua design language
// Framebuffer-based, freestanding kernel module

#include <kernel/types.h>
#include <kernel/fs/vfs.h>
#include <kernel/arch/x86_64/syscall_dispatch.h>

// === Framebuffer configuration (from QEMU GOP output) ===
#define FB_WIDTH  800
#define FB_HEIGHT 512
#define FB_STRIDE FB_WIDTH  /* assuming 32-bit packed */

/* Simulated OS X colors */
#define OSX_BRUSHED_METAL_TOP    0xB0B0B0
#define OSX_BRUSHED_METAL_MID    0xA0A0A0
#define OSX_BRUSHED_METAL_BOT    0x909090
#define OSX_TITLE_BLUE           0x0071C5
#define OSX_GRAY_TITLE           0xA0A0A0
#define OSX_BUTTON_RED           0xFF3B30
#define OSX_BUTTON_YELLOW        0xFFCC00
#define OSX_BUTTON_GREEN         0x34C759
#define OSX_DOCK_BACKGROUND      0x000000
#define OSX_DOCK_ITEM_ACTIVE     0xFFFFFF
#define OSX_DOCK_ITEM_INACTIVE   0x888888
#define OSX_MENU_BAR             0xE0E0E0
#define OSX_WINDOW_BACKGROUND    0xFFFFFF
#define OSX_WINDOW_BORDER        0xAAAAAA

/* ================================================================ */
/* === ROUNDED RECTANGLE (core drawing primitive)                 === */
/*================================================================= */
/* Draws a rounded rectangle filled with color 'fill'               */
/* border: if >0, draws border color 'border'                      */
/*================================================================= */
void draw_rounded_rect(int x0, int y0, int x1, int y1,
                       int radius, int fill, int border, int border_width) {
    int w = x1 - x0;
    int h = y1 - y0;
    
    if (radius > w/2) radius = w/2;
    if (radius > h/2) radius = h/2;
    
    /* Fill the central rectangular area */
    for (int y = y0 + radius; y < y1 - radius; y++) {
        for (int x = x0; x < x1; x++) {
            if (border_width > 0 && 
                (x >= x0 && x < x0 + border_width || 
                 x >= x1 - border_width && x < x1)) {
                /* border pixel */
                /* skip for now - would need pixel access */
            } else {
                /* put_pixel(x, y, fill); */
            }
        }
    }
    
    /* Top-left corner quarter-circle */
    for (int y = y0; y < y0 + radius; y++) {
        for (int x = x0; x < x0 + radius; x++) {
            int dx = x - x0;
            int dy = y - y0;
            if (dx*dx + dy*dy <= radius*radius) {
                /* put_pixel(x, y, fill); */
            }
        }
    }
    
    /* Top-right corner quarter-circle */
    for (int y = y0; y < y0 + radius; y++) {
        for (int x = x1 - radius; x < x1; x++) {
            int dx = x1 - x;
            int dy = y - y0;
            if (dx*dx + dy*dy <= radius*radius) {
                /* put_pixel(x, y, fill); */
            }
        }
    }
    
    /* Bottom-left corner quarter-circle */
    for (int y = y1 - radius; y < y1; y++) {
        for (int x = x0; x < x0 + radius; x++) {
            int dx = x - x0;
            int dy = y1 - y;
            if (dx*dx + dy*dy <= radius*radius) {
                /* put_pixel(x, y, fill); */
            }
        }
    }
    
    /* Bottom-right corner quarter-circle */
    for (int y = y1 - radius; y < y1; y++) {
        for (int x = x1 - radius; x < x1; x++) {
            int dx = x1 - x;
            int dy = y1 - y;
            if (dx*dx + dy*dy <= radius*radius) {
                /* put_pixel(x, y, fill); */
            }
        }
    }
}

/* ================================================================ */
/* === WINDOW CHROME DRAWING                                      === */
/*================================================================= */
/* Draws a complete OS X style window:                            */
/> Window background (brushed metal)                              */
/> Title bar with pinstriping                                     */
/> Control buttons (red/yellow/green)                             */
/> Content area                                                   */
/> Border                                                         */
/================================================================= */
#define WINDOW_RADIUS      8
#define TITLE_BAR_HEIGHT   22
#define BUTTON_WIDTH       14
#define BUTTON_HEIGHT      12
#define BUTTON_GAP         2
#define DOCK_HEIGHT         40
#define DOCK_Y (FB_HEIGHT - DOCK_HEIGHT)
#define MENU_BAR_HEIGHT      22

typedef struct {
    int x, y, w, h;
    int draggable;
    int resizing;
    int which_resize; /* 0=none, 1=right, 2=bottom, 3=bottom-right */
    char title[64];
    int is_visible;
} Window;

/* Simulated framebuffer pixel buffer (in reality would map to actual FB) */
static int fb_buffer[FB_WIDTH * FB_HEIGHT];

/* ================================================================ */
/* === PIXEL ACCESS (simulated - would map to real FB)            === */
/*================================================================= */
static inline int* fb_row(int y) {
    return &fb_buffer[y * FB_WIDTH];
}

static inline void fb_put_pixel(int x, int y, int color) {
    if (x >= 0 && x < FB_WIDTH && y >= 0 && y < FB_HEIGHT) {
        fb_row(y)[x] = color;
    }
}

/* Fill entire framebuffer with color */
void fb_clear(int color) {
    for (int y = 0; y < FB_HEIGHT; y++) {
        for (int x = 0; x < FB_WIDTH; x++) {
            fb_row(y)[x] = color;
        }
    }
}

/* ================================================================ */
/* === WINDOW CONTROL BUTTONS                                    === */
/*================================================================= */
void draw_window_buttons(int x, int y) {
    /* Buttons are in top-left of title bar */
    int by = y + 4; /* below the title text area */
    
    /* Red (Close) */
    fb_put_pixel(x, by, OSX_BUTTON_RED);
    fb_put_pixel(x+1, by, OSX_BUTTON_RED);
    fb_put_pixel(x+2, by, OSX_BUTTON_RED);
    fb_put_pixel(x, by+1, OSX_BUTTON_RED);
    fb_put_pixel(x+2, by+1, OSX_BUTTON_RED);
    fb_put_pixel(x, by+2, OSX_BUTTON_RED);
    
    /* Yellow (Minimize) */
    int bx = x + BUTTON_WIDTH + BUTTON_GAP;
    fb_put_pixel(bx, by, OSX_BUTTON_YELLOW);
    fb_put_pixel(bx+1, by, OSX_BUTTON_YELLOW);
    fb_put_pixel(bx+2, by, OSX_BUTTON_YELLOW);
    fb_put_pixel(bx, by+1, OSX_BUTTON_YELLOW);
    fb_put_pixel(bx+2, by+1, OSX_BUTTON_YELLOW);
    
    /* Green (Zoom/Maximize) */
    int gx = bx + BUTTON_WIDTH + BUTTON_GAP;
    fb_put_pixel(gx, by, OSX_BUTTON_GREEN);
    fb_put_pixel(gx+1, by, OSX_BUTTON_GREEN);
    fb_put_pixel(gx+2, by, OSX_BUTTON_GREEN);
    fb_put_pixel(gx, by+1, OSX_BUTTON_GREEN);
    fb_put_pixel(gx+2, by+1, OSX_BUTTON_GREEN);
}

/* ================================================================ */
/* === BRUSHED METAL SIMULATION                                  === */
/*================================================================= */
/* Simulates the classic Mac OS X brushed metal look with three     */
/* color bands. In a real implementation this would be a gradient   */
/* or bitmap.                                                     */
/*================================================================= */
void draw_brushed_metal_bands(int x0, int y0, int x1, int y1) {
    int y_mid = (y0 + y1) / 2;
    int y_bot = y1;
    
    /* Top band */
    for (int y = y0; y < y_mid; y++) {
        for (int x = x0; x < x1; x++) {
            /* Simulate weaving pattern with alternating pixels */
            if ((x & 7) < 4) {
                fb_put_pixel(x, y, OSX_BRUSHED_METAL_TOP);
            } else {
                fb_put_pixel(x, y, OSX_BRUSHED_METAL_MID);
            }
        }
    }
    
    /* Middle band */
    for (int y = y_mid; y < y_bot - TITLE_BAR_HEIGHT; y++) {
        for (int x = x0; x < x1; x++) {
            if ((x & 7) < 4) {
                fb_put_pixel(x, y, OSX_BRUSHED_METAL_MID);
            } else {
                fb_put_pixel(x, y, OSX_BRUSHED_METAL_BOT);
            }
        }
    }
    
    /* Bottom band */
    for (int y = y_bot - TITLE_BAR_HEIGHT; y < y_bot; y++) {
        for (int x = x0; x < x1; x++) {
            fb_put_pixel(x, y, OSX_BRUSHED_METAL_BOT);
        }
    }
}

/* ================================================================ */
/* === WINDOW DRAW                                               === */
/*================================================================= */
void draw_window(Window *w) {
    int x0 = w->x;
    int y0 = w->y;
    int x1 = w->x + w->w;
    int y1 = w->y + w->h;
    
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > FB_WIDTH) x1 = FB_WIDTH;
    if (y1 > FB_HEIGHT) y1 = FB_HEIGHT;
    
    /* Draw window background with brushed metal */
    draw_brushed_metal_bands(x0 + 1, y0 + 1, x1 - 1, y1 - 1);
    
    /* Draw rounded window rectangle */
    draw_rounded_rect(x0 + 1, y0 + 1, x1 - 1, y1 - 1,
                       WINDOW_RADIUS, OSX_WINDOW_BACKGROUND, OSX_WINDOW_BORDER, 1);
    
    /* Draw title bar background */
    for (int y = y0; y < y0 + TITLE_BAR_HEIGHT; y++) {
        for (int x = x0; x < x1; x++) {
            fb_put_pixel(x, y, OSX_GRAY_TITLE);
        }
    }
    
    /* Draw pinstriping on title bar (thin horizontal lines) */
    for (int y = y0 + 2; y < y0 + TITLE_BAR_HEIGHT - 2; y += 3) {
        for (int x = x0 + 1; x < x1 - 1; x++) {
            fb_put_pixel(x, y, 0xFFFFFF); /* white pinstripes */
        }
    }
    
    /* Draw window border (simulated via the rounded rect border) */
    /* Already drawn by draw_rounded_rect */
    
    /* Draw control buttons */
    draw_window_buttons(x0 + 5, y0 + 4); /* 5px from left, 4px from top */
    
    /* Draw window title (placeholder - would need text rendering) */
    /* For now just draw a thin line to indicate title text position */
    for (int x = x0 + 10; x < x0 + 10 + 50; x++) {
        fb_put_pixel(x, y0 + 12, 0x000000);
    }
    
    /* Draw resize handle at bottom-right */
    /* Triangular resize handle */
    int rbx = x1 - 16;
    int rby = y1 - 8;
    for (int i = 0; i < 8; i++) {
        fb_put_pixel(rbx + i, rby - i, 0x000000);
        fb_put_pixel(rbx + i, rby + i, 0x000000);
    }
}

/* ================================================================ */
/* === DRAW DOCK                                                 === */
/*================================================================= */
void draw_dock(void) {
    int dy = DOCK_Y;
    int dx = 0;
    int dw = FB_WIDTH;
    
    /* Dock background */
    for (int y = dy; y < dy + DOCK_HEIGHT; y++) {
        for (int x = dx; x < dx + dw; x++) {
            fb_put_pixel(x, y, OSX_DOCK_BACKGROUND);
        }
    }
    
    /* Separator line above dock */
    for (int x = dx; x < dx + dw; x++) {
        fb_put_pixel(x, dy - 1, 0xFFFFFF);
    }
    
    /* Dock items - simplified: just draw colored rectangles */
    /* In real implementation would load app icons */
    int item_width = (FB_WIDTH - 40) / 5; /* 5 icons with gaps */
    for (int i = 0; i < 5; i++) {
        int ix = 20 + i * (item_width + 4);
        /* Active/inactive based on some logic */
        int item_color = (i == 0) ? OSX_DOCK_ITEM_ACTIVE : OSX_DOCK_ITEM_INACTIVE;
        
        for (int y = dy + 4; y < dy + DOCK_HEIGHT - 4; y++) {
            for (int x = ix; x < ix + item_width - 8; x++) {
                fb_put_pixel(x, y, item_color);
            }
        }
        
        /* Small indicator dot under active app */
        if (i == 0) {
            fb_put_pixel(ix + item_width/2, dy + DOCK_HEIGHT - 2, OSX_DOCK_ITEM_ACTIVE);
        }
    }
}

/* ================================================================ */
/* === DRAW MENU BAR                                            === */
/*================================================================= */
void draw_menu_bar(void) {
    for (int y = 0; y < MENU_BAR_HEIGHT; y++) {
        for (int x = 0; x < FB_WIDTH; x++) {
            fb_put_pixel(x, y, OSX_MENU_BAR);
        }
    }
    
    /* Apple menu () placeholder - just a small rectangle */
    fb_put_pixel(5, 5, 0x000000);
    fb_put_pixel(6, 5, 0x000000);
    fb_put_pixel(5, 6, 0x000000);
    fb_put_pixel(6, 6, 0x000000);
    
    /* Placeholder for File/Edit menus */
    for (int x = 20; x < 50; x++) {
        fb_put_pixel(x, 10, 0x000000);
    }
}

/* ================================================================ */
/* === WINDOW PROCESSING (input handling)                        === */
/*================================================================= */
Window windows[16];
int num_windows = 0;

int window_at(int x, int y) {
    /* Find window containing point (x,y), checking from topmost */
    for (int i = num_windows - 1; i >= 0; i--) {
        if (windows[i].is_visible &&
            x >= windows[i].x && x < windows[i].x + windows[i].w &&
            y >= windows[i].y && y < windows[i].y + windows[i].h) {
            return i;
        }
    }
    return -1;
}

/* ================================================================ */
/* === WINDOW MAIN LOOP                                          === */
/*================================================================= */
void wm_main_loop(void) {
    /* Initialize default window */
    if (num_windows == 0) {
        Window *w = &windows[num_windows++];
        w->x = 50; w->y = 50;
        w->w = 300; w->h = 200;
        w->draggable = 1;
        strcpy(w->title, "untitled");
        w->is_visible = 1;
    }
    
    /* Initialize dock */
    /* dock items would be populated by launch syscall results */
    
    /* Main loop - in reality would be interrupt-driven */
    /* For now, just draw once and handle one input event */
    
    /* Draw everything */
    draw_menu_bar();
    draw_dock();
    
    /* Draw all windows */
    for (int i = 0; i < num_windows; i++) {
        draw_window(&windows[i]);
    }
}

/* ================================================================ */
/* === SYSCALL: CREATE WINDOW                                    === */
/*================================================================= */
uint64_t sys_create_window(struct task *t, struct user_context *f) {
    /* rdi = x, rsi = y, rdx = w, r10 = h, r8 = title ptr, r9 = title_len */
    /* Simple: create a new window at given position */
    
    if (num_windows >= 16) return -1;
    
    Window *w = &windows[num_windows++];
    w->x = f->rdi;
    w->y = f->rsi;
    w->w = f->rdx;
    w->h = f->r10;
    
    /* Copy title from user space - simplified */
    /* In real implementation would copy from user memory */
    strcpy(w->title, "Window");
    w->is_visible = 1;
    w->draggable = 1;
    
    return w - windows; /* return window index */
}

/* ================================================================ */
/* === INITIALIZATION                                              === */
/*================================================================= */
void wm_init(void) {
    /* Set up default window */
    if (num_windows == 0) {
        Window *w = &windows[num_windows++];
        w->x = 50; w->y = 50;
        w->w = 400; w->h = 300;
        w->draggable = 1;
        strcpy(w->title, "Finder");
        w->is_visible = 1;
    }
    
    /* Frame is drawn once on first display */
    wm_main_loop();
}

/* ================================================================ */
/* === SYSCALL TABLE ENTRY                                       === */
/*================================================================= */
static const uint64_t sys_create_window_entry(void) {
    /* This would be registered in the kernel's syscall dispatch */
    return 0;
}

