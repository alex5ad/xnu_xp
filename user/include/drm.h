#pragma once
#include <stddef.h>
#include <stdint.h>

/* ============================================================
 * Userspace DRM library header.
 * Matches the kernel's virtual KMS/DRM ioctl ABI.
 * ============================================================ */

/* DRM ioctl command numbers (must match kernel kms.h). */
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

/* Maximum counts (must match kernel). */
#define DRM_MAX_CONNECTORS   4
#define DRM_MAX_CRTCS        4
#define DRM_MAX_ENCODERS     4
#define DRM_MAX_MODES        16
#define DRM_MAX_FBS          16

struct drm_mode_modeinfo {
    uint32_t clock;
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
    uint32_t vrefresh;
    uint32_t flags;
    uint32_t type;
    char     name[32];
};

struct drm_mode_card_res {
    uint64_t fb_id_ptr;
    uint64_t crtc_id_ptr;
    uint64_t connector_id_ptr;
    uint64_t encoder_id_ptr;
    uint32_t count_fbs;
    uint32_t count_crtcs;
    uint32_t count_connectors;
    uint32_t count_encoders;
    uint32_t min_width;
    uint32_t min_height;
    uint32_t max_width;
    uint32_t max_height;
};

struct drm_mode_get_connector {
    uint64_t encoders_ptr;
    uint64_t modes_ptr;
    uint64_t props_ptr;
    uint64_t prop_values_ptr;
    uint32_t count_modes;
    uint32_t count_props;
    uint32_t count_encoders;
    uint32_t count_valid_modes;
    uint32_t encoder_id;
    uint32_t connector_id;
    uint32_t connector_type;
    uint32_t connector_type_id;
    uint32_t connection;
    uint32_t mm_width;
    uint32_t mm_height;
    uint32_t subpixel;
};

struct drm_mode_crtc {
    uint64_t set_connectors_ptr;
    uint64_t mode;           /* userspace pointer to mode info */
    uint32_t crtc_id;
    uint32_t set_connectors_count;
    uint32_t x;
    uint32_t y;
    uint32_t gamma_size;
    uint32_t mode_valid;
    uint32_t fb_id;
    uint32_t pad;
    uint64_t vblank_count;
    struct drm_mode_modeinfo mode_info;
};

struct drm_mode_addfb {
    uint64_t handle;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t bpp;
    uint32_t depth;
    uint32_t fb_id;
    uint32_t pad;
};

struct drm_mode_mode_cmd {
    uint32_t crtc_id;
    uint32_t fb_id;
    uint32_t flags;
    uint32_t pad;
};

struct drm_wait_vblank_request {
    uint32_t type;
    uint32_t sequence;
    uint32_t signal;
};

struct drm_wait_vblank_reply {
    uint32_t type;
    uint32_t sequence;
    uint32_t pad;
};

struct drm_wait_vblank {
    struct drm_wait_vblank_request request;
    struct drm_wait_vblank_reply reply;
};

/* ---------------------------------------------------------------- drm device handle */
struct drm_device {
    int fd;                  /* open fd to /dev/dri/card0 or /dev/fb0 */
};

/* Open the DRM device. Returns a drm_device handle or NULL. */
struct drm_device *drmOpen(void);

/* Close a drm device handle. */
void drmClose(struct drm_device *dev);

/* Get available resources (connectors, CRTCs, encoders, framebuffers). */
int drmGetResources(struct drm_device *dev,
                    uint32_t **connectors, uint32_t *num_connectors,
                    uint32_t **crtcs, uint32_t *num_crtcs,
                    uint32_t **encoders, uint32_t *num_encoders,
                    uint32_t **fbs, uint32_t *num_fbs);

/* Get connector information. */
int drmGetConnector(struct drm_device *dev, uint32_t connector_id,
                    struct drm_mode_get_connector *connector);

/* Get CRTC information. */
int drmGetCrtc(struct drm_device *dev, uint32_t crtc_id,
               struct drm_mode_crtc *crtc);

/* Set CRTC mode and framebuffer. */
int drmSetCrtc(struct drm_device *dev, uint32_t crtc_id, uint32_t fb_id,
               uint32_t x, uint32_t y,
               const struct drm_mode_modeinfo *mode);

/* Add a framebuffer backed by userspace memory. */
int drmAddFB(struct drm_device *dev, uint64_t handle,
             uint32_t width, uint32_t height,
             uint32_t pitch, uint32_t bpp, uint32_t *out_fb_id);

/* Page flip: switch CRTC to scan out a different framebuffer. */
int drmPageFlip(struct drm_device *dev, uint32_t crtc_id,
                uint32_t fb_id, uint32_t flags);

/* Wait for vblank on a CRTC. Blocks until target sequence reached. */
int drmWaitVblank(struct drm_device *dev, uint32_t crtc_id,
                  uint32_t type, uint32_t sequence);

/* Get the current vblank count for a CRTC. */
uint64_t drmGetVblankCount(struct drm_device *dev, uint32_t crtc_id);
