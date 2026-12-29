#include <kernel/kms.h>
#include <kernel/heap.h>
#include <kernel/proc.h>
#include <kernel/serial.h>
#include <kernel/vmm.h>
#include <kernel/spinlock.h>
#include <kernel/decompress.h>

extern void *memset(void *dst, int c, size_t n);
extern void *memcpy(void *dst, const void *src, size_t n);
extern volatile uint64_t g_timer_ticks;

static spinlock_t kms_lock = SPINLOCK_INIT;

struct kms_device g_kms;

/* ------------------------------------------------------------------ helpers */

static struct kms_connector *find_connector(uint32_t id){
    for (uint32_t i = 0; i < g_kms.num_connectors; i++)
        if (g_kms.connectors[i].id == id) return &g_kms.connectors[i];
    return NULL;
}

static struct kms_crtc *find_crtc(uint32_t id){
    for (uint32_t i = 0; i < g_kms.num_crtcs; i++)
        if (g_kms.crtcs[i].id == id) return &g_kms.crtcs[i];
    return NULL;
}

static __attribute__((unused)) struct kms_encoder *find_encoder(uint32_t id){
    for (uint32_t i = 0; i < g_kms.num_encoders; i++)
        if (g_kms.encoders[i].id == id) return &g_kms.encoders[i];
    return NULL;
}

static struct kms_fb *find_fb(uint32_t id){
    for (uint32_t i = 0; i < g_kms.num_fbs; i++)
        if (g_kms.fbs[i].id == id) return &g_kms.fbs[i];
    return NULL;
}

static __attribute__((unused)) struct vblank_waiter *find_waiter(uint32_t crtc_id){
    struct kms_crtc *c = find_crtc(crtc_id);
    if (!c) return NULL;
    for (uint32_t i = 0; i < (uint32_t)(KMS_MAX_CRTCS * 4); i++){
        struct vblank_waiter *w = &g_kms.waiters[i];
        if (w->task && (int)c->id == w->task->id) return w; /* not used */
    }
    return NULL;
}

/* ------------------------------------------------------------------ init */

static const struct kms_mode default_modes[] = {
    { .clock = 25175, .hdisplay = 640,  .hsync_start = 656, .hsync_end = 752,
      .htotal = 800,  .hskew = 0, .vdisplay = 480,  .vsync_start = 490,
      .vsync_end = 492, .vtotal = 525, .vrefresh = 60000, .flags = 0,
      .type = DRM_MODE_TYPE_PREFERRED | DRM_MODE_TYPE_DRIVER, .name = "640x480@60" },
    { .clock = 40000, .hdisplay = 640,  .hsync_start = 656, .hsync_end = 752,
      .htotal = 800,  .hskew = 0, .vdisplay = 480,  .vsync_start = 490,
      .vsync_end = 492, .vtotal = 525, .vrefresh = 60000, .flags = 0,
      .type = DRM_MODE_TYPE_DRIVER, .name = "640x480@60" },
    { .clock = 65000, .hdisplay = 800,  .hsync_start = 832, .hsync_end = 896,
      .htotal = 1056, .hskew = 0, .vdisplay = 600,  .vsync_start = 600,
      .vsync_end = 603, .vtotal = 628, .vrefresh = 60000, .flags = 0,
      .type = DRM_MODE_TYPE_DRIVER, .name = "800x600@60" },
    { .clock = 108000, .hdisplay = 1280, .hsync_start = 1328, .hsync_end = 1440,
      .htotal = 1688, .hskew = 0, .vdisplay = 720,  .vsync_start = 720,
      .vsync_end = 723, .vtotal = 750, .vrefresh = 60000, .flags = 0,
      .type = DRM_MODE_TYPE_DRIVER, .name = "1280x720@60" },
    { .clock = 148500, .hdisplay = 1920, .hsync_start = 2008, .hsync_end = 2052,
      .htotal = 2200, .hskew = 0, .vdisplay = 1080, .vsync_start = 1080,
      .vsync_end = 1084, .vtotal = 1125, .vrefresh = 60000, .flags = 0,
      .type = DRM_MODE_TYPE_DRIVER, .name = "1920x1080@60" },
};

int kms_init(void){
    memset(&g_kms, 0, sizeof(g_kms));

    /* Create default connector (virtual HDMI). */
    struct kms_connector *conn = &g_kms.connectors[0];
    conn->id = 1;
    conn->type = DRM_MODE_CONNECTOR_HDMIA;
    conn->status = DRM_CONNECTOR_CONNECTED;
    conn->encoder_id = 1;
    conn->width_mm = 520;
    conn->height_mm = 290;
    int nm = sizeof(default_modes) / sizeof(default_modes[0]);
    if (nm > KMS_MAX_MODES) nm = KMS_MAX_MODES;
    memcpy(conn->modes, default_modes, nm * sizeof(struct kms_mode));
    conn->count_modes = nm;
    g_kms.next_connector_id = 2;
    g_kms.num_connectors = 1;

    /* Create default encoder. */
    struct kms_encoder *enc = &g_kms.encoders[0];
    enc->id = 1;
    enc->type = 0; /* DVI-I */
    enc->crtc_id = 1;
    g_kms.next_encoder_id = 2;
    g_kms.num_encoders = 1;

    /* Create default CRTC with preferred mode. */
    struct kms_crtc *crtc = &g_kms.crtcs[0];
    crtc->id = 1;
    crtc->enabled = 1;
    crtc->mode = default_modes[0];
    crtc->fb_id = 0;
    crtc->x = 0; crtc->y = 0;
    crtc->vblank_count = g_timer_ticks;
    g_kms.next_crtc_id = 2;
    g_kms.num_crtcs = 1;

    /* Initialize waiters. */
    memset(g_kms.waiters, 0, sizeof(g_kms.waiters));

    g_kms.initialized = 1;
    serial_write("[kms] virtual KMS/DRM device initialized\n");
    serial_write("[kms] connector=1 (HDMI) crtc=1 encoder=1\n");
    serial_write("[kms] mode=640x480@60Hz\n");
    return 0;
}

/* ------------------------------------------------------------------ vblank */

void kms_vblank_tick(void){
    if (!g_kms.initialized) return;
    uint64_t flags = spin_lock_irqsave(&kms_lock);

    /* Advance CRTC vblank counters. */
    for (uint32_t i = 0; i < g_kms.num_crtcs; i++){
        g_kms.crtcs[i].vblank_count++;
    }

    /* Wake any waiters whose target count has been reached. */
    for (uint32_t i = 0; i < (uint32_t)(KMS_MAX_CRTCS * 4); i++){
        struct vblank_waiter *w = &g_kms.waiters[i];
        if (!w->task || !w->ready) continue;
        struct kms_crtc *c = find_crtc(w->task->id); /* task->id is hackily crtc id */
        (void)c;
        if (w->task->state == TASK_BLOCKED && w->task->wake_tick != 0 &&
            g_timer_ticks >= w->task->wake_tick){
            w->ready = 1;
            /* task will be woken by scheduler via wake_tick */
        }
    }

    spin_unlock_irqrestore(&kms_lock, flags);
}

uint64_t kms_vblank_count(uint32_t crtc_id){
    struct kms_crtc *c = find_crtc(crtc_id);
    if (!c) return g_timer_ticks;
    return c->vblank_count;
}

int kms_wait_vblank(uint32_t crtc_id, uint64_t target_count){
    struct kms_crtc *c = find_crtc(crtc_id);
    if (!c) return -EINVAL;

    uint64_t flags = spin_lock_irqsave(&kms_lock);
    if (c->vblank_count >= target_count){
        spin_unlock_irqrestore(&kms_lock, flags);
        return 0;
    }

    /* Find a free waiter slot. */
    struct vblank_waiter *slot = NULL;
    for (uint32_t i = 0; i < (uint32_t)(KMS_MAX_CRTCS * 4); i++){
        if (!g_kms.waiters[i].task){ slot = &g_kms.waiters[i]; break; }
    }
    if (!slot){
        spin_unlock_irqrestore(&kms_lock, flags);
        return -ENOMEM;
    }

    /* Mark current task as blocked waiting for vblank. */
    struct task *cur = sched_current();
    if (!cur){
        spin_unlock_irqrestore(&kms_lock, flags);
        return -EINVAL;
    }

    slot->task = cur;
    slot->vblank_count = target_count;
    slot->ready = 0;

    /* Store target in wake_tick as an approximate deadline. */
    cur->wake_tick = g_timer_ticks + (target_count - c->vblank_count) + 2;
    cur->state = TASK_BLOCKED;

    spin_unlock_irqrestore(&kms_lock, flags);

    /* Yield - scheduler will wake when wake_tick is reached. */
    sched_yield();

    /* Re-check after wake. */
    flags = spin_lock_irqsave(&kms_lock);
    slot->ready = 1;
    slot->task = NULL;
    spin_unlock_irqrestore(&kms_lock, flags);
    return 0;
}

/* ------------------------------------------------------------------ framebuffers */

int kms_add_fb(uint64_t user_addr, uint32_t width, uint32_t height,
               uint32_t pitch, uint32_t bpp, uint32_t *out_fb_id){
    if (!g_kms.initialized) return -ENOSYS;
    if (g_kms.num_fbs >= KMS_MAX_FBS) return -ENOMEM;
    if (!out_fb_id) return -EINVAL;

    uint64_t flags = spin_lock_irqsave(&kms_lock);

    uint32_t id = g_kms.next_fb_id++;
    struct kms_fb *fb = &g_kms.fbs[g_kms.num_fbs++];
    fb->id = id;
    fb->width = width;
    fb->height = height;
    fb->pitch = pitch;
    fb->bpp = bpp;
    fb->depth = bpp;
    fb->handle = user_addr;
    fb->size = (uint64_t)pitch * height;
    fb->mapped = 1;

    uint32_t fid = id;
    spin_unlock_irqrestore(&kms_lock, flags);

    *out_fb_id = fid;
    serial_write("[kms] fb added\n");
    return 0;
}

/* ------------------------------------------------------------------ CRTC */

int kms_set_crtc(uint32_t crtc_id, uint32_t fb_id, uint32_t x, uint32_t y,
                 const struct kms_mode *mode){
    if (!g_kms.initialized) return -ENOSYS;
    struct kms_crtc *c = find_crtc(crtc_id);
    if (!c) return -EINVAL;

    uint64_t flags = spin_lock_irqsave(&kms_lock);
    if (mode){
        c->mode = *mode;
    }
    c->enabled = 1;
    c->fb_id = fb_id;
    c->x = x;
    c->y = y;
    spin_unlock_irqrestore(&kms_lock, flags);

    serial_write("[kms] crtc set\n");
    return 0;
}

int kms_get_crtc(uint32_t crtc_id, struct kms_crtc *out){
    struct kms_crtc *c = find_crtc(crtc_id);
    if (!c || !out) return -EINVAL;
    *out = *c;
    out->vblank_count = c->vblank_count;
    return 0;
}

/* ------------------------------------------------------------------ connectors */

int kms_get_connector(uint32_t connector_id, struct kms_connector *out){
    struct kms_connector *c = find_connector(connector_id);
    if (!c || !out) return -EINVAL;
    *out = *c;
    return 0;
}

int kms_get_resources(uint32_t *connector_ids, uint32_t *crtc_ids,
                      uint32_t *encoder_ids, uint32_t *fb_ids,
                      uint32_t *nconn, uint32_t *ncrtc,
                      uint32_t *nenc, uint32_t *nfb){
    if (!g_kms.initialized) return -ENOSYS;
    uint64_t flags = spin_lock_irqsave(&kms_lock);

    uint32_t nc = 0, nr = 0, ne = 0, nf = 0;
    for (uint32_t i = 0; i < g_kms.num_connectors; i++)
        if (connector_ids && nc < *nconn) connector_ids[nc++] = g_kms.connectors[i].id;
    for (uint32_t i = 0; i < g_kms.num_crtcs; i++)
        if (crtc_ids && nr < *ncrtc) crtc_ids[nr++] = g_kms.crtcs[i].id;
    for (uint32_t i = 0; i < g_kms.num_encoders; i++)
        if (encoder_ids && ne < *nenc) encoder_ids[ne++] = g_kms.encoders[i].id;
    for (uint32_t i = 0; i < g_kms.num_fbs; i++)
        if (fb_ids && nf < *nfb) fb_ids[nf++] = g_kms.fbs[i].id;

    if (nconn) *nconn = nc;
    if (ncrtc) *ncrtc = nr;
    if (nenc) *nenc = ne;
    if (nfb) *nfb = nf;

    spin_unlock_irqrestore(&kms_lock, flags);
    return 0;
}

/* ------------------------------------------------------------------ page flip */

int kms_page_flip(uint32_t crtc_id, uint32_t fb_id, uint32_t flags){
    (void)flags;
    if (!g_kms.initialized) return -ENOSYS;
    struct kms_crtc *c = find_crtc(crtc_id);
    struct kms_fb *fb = NULL;
    if (fb_id != 0){
        fb = find_fb(fb_id);
        if (!fb) return -EINVAL;
    }
    if (!c) return -EINVAL;

    uint64_t kflags = spin_lock_irqsave(&kms_lock);
    c->fb_id = fb_id;
    spin_unlock_irqrestore(&kms_lock, kflags);

    serial_write("[kms] page_flip done\n");
    return 0;
}
