#pragma once
#include <kernel/types.h>
#include <kernel/proc.h>

/* ============================================================
 * Virtual KMS/DRM subsystem.
 *
 * This is a software-only (virtual) KMS/DRM implementation backed by
 * the existing framebuffer (/dev/fb0) and the LAPIC timer tick.
 * It provides the DRM API surface (connectors, CRTCs, encoders,
 * framebuffers, page flip, vblank wait) so that userspace display
 * servers can be written against a stable interface.
 *
 * Real hardware KMS/DRM is not available in this environment; the
 * virtual driver exposes a single fixed-resolution connector with a
 * predefined mode list, one CRTC, one encoder, and one primary FB.
 * ============================================================ */

/* DRM ioctl command numbers (Linux-compatible). */
#define DRM_IOCTL_BASE          0x40
#define DRM_IOCTL_MODE_GETRESOURCES   0x00
#define DRM_IOCTL_MODE_GETCRTC        0x02
#define DRM_IOCTL_MODE_SETCRTC        0x03
#define DRM_IOCTL_MODE_GETCONNECTOR   0x05
#define DRM_IOCTL_MODE_ADDFB          0x14
#define DRM_IOCTL_MODE_PAGE_FLIP      0x44
#define DRM_IOCTL_WAIT_VBLANK         0x0A

/* DRM type bits. */
#define DRM_MODE_TYPE_PREFERRED   (1 << 0)
#define DRM_MODE_TYPE_DRIVER      (1 << 1)

/* Connector status. */
#define DRM_CONNECTOR_CONNECTED   1
#define DRM_CONNECTOR_DISCONNECTED 2
#define DRM_CONNECTOR_UNKNOWN     3

/* Connector types. */
#define DRM_MODE_CONNECTOR_HDMIA  11
#define DRM_MODE_CONNECTOR_DVI    8
#define DRM_MODE_CONNECTOR_VGA    1
#define DRM_MODE_CONNECTOR_DISPLAYPORT 12

/* Page flip flags. */
#define DRM_MODE_PAGE_FLIP_EVENT  (1 << 0)

/* Wait vblank types. */
#define DRM_VBLANK_RELATIVE       0
#define DRM_VBLANK_ABSOLUTE       1
#define DRM_VBLANK_EVENT          (1 << 7)

/* Maximum counts. */
#define KMS_MAX_CONNECTORS   4
#define KMS_MAX_CRTCS        4
#define KMS_MAX_ENCODERS     4
#define KMS_MAX_MODES        16
#define KMS_MAX_FBS          16

struct kms_mode {
    uint32_t clock;      /* pixel clock in kHz */
    uint16_t hdisplay;
    uint16_t hsync_start;
    uint16_t hsync_end;
    uint16_t htotal;
    uint16_t hskew;
    uint16_t vdisplay;
    uint16_t vsync_start;
    uint16_t vsync_end;
    uint16_t vtotal;
    uint16_t vscan;
    uint32_t vrefresh;   /* refresh rate in mHz (e.g. 60000 = 60Hz) */
    uint32_t flags;
    uint32_t type;
    char     name[32];
};

struct kms_connector {
    uint32_t id;
    uint32_t type;
    uint32_t status;     /* connected/disconnected/unknown */
    uint32_t encoder_id;
    struct kms_mode modes[KMS_MAX_MODES];
    uint32_t count_modes;
    uint32_t width_mm;
    uint32_t height_mm;
};

struct kms_encoder {
    uint32_t id;
    uint32_t type;
    uint32_t crtc_id;
};

struct kms_crtc {
    uint32_t id;
    uint32_t enabled;
    struct kms_mode mode;
    uint32_t fb_id;              /* currently scanned-out FB */
    uint32_t x, y;               /* CRTC position within FB */
    uint64_t vblank_count;       /* vblank/frame counter */
};

struct kms_fb {
    uint32_t id;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;              /* bytes per row */
    uint32_t bpp;
    uint32_t depth;
    uint64_t handle;             /* user-space virtual address */
    uint64_t size;
    int      mapped;             /* 1 if the FB is a user mmap region */
};

struct vblank_waiter {
    struct task *task;
    uint64_t vblank_count;       /* target vblank count */
    int      ready;              /* 1 when vblank has occurred */
};

struct kms_device {
    struct kms_connector connectors[KMS_MAX_CONNECTORS];
    struct kms_encoder   encoders[KMS_MAX_ENCODERS];
    struct kms_crtc      crtcs[KMS_MAX_CRTCS];
    struct kms_fb        fbs[KMS_MAX_FBS];
    struct vblank_waiter waiters[KMS_MAX_CRTCS * 4];
    uint32_t num_connectors;
    uint32_t num_encoders;
    uint32_t num_crtcs;
    uint32_t num_fbs;
    uint32_t next_connector_id;
    uint32_t next_encoder_id;
    uint32_t next_crtc_id;
    uint32_t next_fb_id;
    int      initialized;
};

/* Global kms device instance. */
extern struct kms_device g_kms;

/* Initialize the virtual KMS device (called once from kmain). */
int kms_init(void);

/* Get the primary CRTC's current vblank count. */
uint64_t kms_vblank_count(uint32_t crtc_id);

/* Increment vblank counter and wake waiters (called from timer tick). */
void kms_vblank_tick(void);

/* Wait for vblank on a CRTC (blocks until target count reached). */
int kms_wait_vblank(uint32_t crtc_id, uint64_t target_count);

/* Page flip: schedule a CRTC to scan out a different FB. */
int kms_page_flip(uint32_t crtc_id, uint32_t fb_id, uint32_t flags);

/* Set CRTC mode. */
int kms_set_crtc(uint32_t crtc_id, uint32_t fb_id, uint32_t x, uint32_t y,
                 const struct kms_mode *mode);

/* Add a userspace-backed framebuffer. */
int kms_add_fb(uint64_t user_addr, uint32_t width, uint32_t height,
               uint32_t pitch, uint32_t bpp, uint32_t *out_fb_id);

/* Get connector info. */
int kms_get_connector(uint32_t connector_id, struct kms_connector *out);

/* Get CRTC info. */
int kms_get_crtc(uint32_t crtc_id, struct kms_crtc *out);

/* Get resources (connector/CRTC/encoder/FB IDs). */
int kms_get_resources(uint32_t *connector_ids, uint32_t *crtc_ids,
                      uint32_t *encoder_ids, uint32_t *fb_ids,
                      uint32_t *nconn, uint32_t *ncrtc,
                      uint32_t *nenc, uint32_t *nfb);
