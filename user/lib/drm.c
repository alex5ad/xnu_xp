#include <drm.h>
#include <sys/syscall.h>
#include <sys/fcntl.h>
#include <stdlib.h>
#include <string.h>

#define FB_IOCTL_GET_INFO 0x4600UL

extern void *malloc(size_t n);
extern void free(void *p);
extern void *memset(void *d, int c, size_t n);
extern void *memcpy(void *d, const void *s, size_t n);

struct drm_device *drmOpen(void){
    int fd = open("/dev/fb0", O_RDWR, 0);
    if (fd < 0) return NULL;
    struct drm_device *dev = (struct drm_device *)malloc(sizeof(*dev));
    if (!dev){ close(fd); return NULL; }
    dev->fd = fd;
    return dev;
}

void drmClose(struct drm_device *dev){
    if (!dev) return;
    close(dev->fd);
    free(dev);
}

static int drm_ioctl(struct drm_device *dev, unsigned long req, void *arg){
    if (!dev) return -1;
    long r = syscall3(SYS_ioctl, dev->fd, req, (long)arg);
    return r < 0 ? -1 : 0;
}

int drmGetResources(struct drm_device *dev,
                    uint32_t **connectors, uint32_t *num_connectors,
                    uint32_t **crtcs, uint32_t *num_crtcs,
                    uint32_t **encoders, uint32_t *num_encoders,
                    uint32_t **fbs, uint32_t *num_fbs){
    if (!dev) return -1;

    struct drm_mode_card_res res;
    memset(&res, 0, sizeof(res));

    uint32_t conn_arr[DRM_MAX_CONNECTORS];
    uint32_t crtc_arr[DRM_MAX_CRTCS];
    uint32_t enc_arr[DRM_MAX_ENCODERS];
    uint32_t fb_arr[DRM_MAX_FBS];

    res.connector_id_ptr = (uint64_t)conn_arr;
    res.crtc_id_ptr = (uint64_t)crtc_arr;
    res.encoder_id_ptr = (uint64_t)enc_arr;
    res.fb_id_ptr = (uint64_t)fb_arr;

    int rc = drm_ioctl(dev, DRM_IOCTL_MODE_GETRESOURCES, &res);
    if (rc != 0) return -1;

    if (num_connectors) *num_connectors = res.count_connectors;
    if (num_crtcs) *num_crtcs = res.count_crtcs;
    if (num_encoders) *num_encoders = res.count_encoders;
    if (num_fbs) *num_fbs = res.count_fbs;

    if (connectors && res.count_connectors > 0){
        uint32_t *arr = (uint32_t *)malloc(res.count_connectors * 4);
        if (arr){
            memcpy(arr, conn_arr, res.count_connectors * 4);
            *connectors = arr;
        }
    }
    if (crtcs && res.count_crtcs > 0){
        uint32_t *arr = (uint32_t *)malloc(res.count_crtcs * 4);
        if (arr){
            memcpy(arr, crtc_arr, res.count_crtcs * 4);
            *crtcs = arr;
        }
    }
    if (encoders && res.count_encoders > 0){
        uint32_t *arr = (uint32_t *)malloc(res.count_encoders * 4);
        if (arr){
            memcpy(arr, enc_arr, res.count_encoders * 4);
            *encoders = arr;
        }
    }
    if (fbs && res.count_fbs > 0){
        uint32_t *arr = (uint32_t *)malloc(res.count_fbs * 4);
        if (arr){
            memcpy(arr, fb_arr, res.count_fbs * 4);
            *fbs = arr;
        }
    }
    return 0;
}

int drmGetConnector(struct drm_device *dev, uint32_t connector_id,
                    struct drm_mode_get_connector *connector){
    if (!dev || !connector) return -1;
    connector->connector_id = connector_id;
    return drm_ioctl(dev, DRM_IOCTL_MODE_GETCONNECTOR, connector);
}

int drmGetCrtc(struct drm_device *dev, uint32_t crtc_id,
               struct drm_mode_crtc *crtc){
    if (!dev || !crtc) return -1;
    crtc->crtc_id = crtc_id;
    return drm_ioctl(dev, DRM_IOCTL_MODE_GETCRTC, crtc);
}

int drmSetCrtc(struct drm_device *dev, uint32_t crtc_id, uint32_t fb_id,
               uint32_t x, uint32_t y,
               const struct drm_mode_modeinfo *mode){
    if (!dev) return -1;
    struct drm_mode_crtc cr;
    memset(&cr, 0, sizeof(cr));
    cr.crtc_id = crtc_id;
    cr.fb_id = fb_id;
    cr.x = x; cr.y = y;
    if (mode) cr.mode_info = *mode;
    return drm_ioctl(dev, DRM_IOCTL_MODE_SETCRTC, &cr);
}

int drmAddFB(struct drm_device *dev, uint64_t handle,
             uint32_t width, uint32_t height,
             uint32_t pitch, uint32_t bpp, uint32_t *out_fb_id){
    if (!dev || !out_fb_id) return -1;
    struct drm_mode_addfb addfb;
    memset(&addfb, 0, sizeof(addfb));
    addfb.handle = handle;
    addfb.width = width;
    addfb.height = height;
    addfb.pitch = pitch;
    addfb.bpp = bpp;
    addfb.depth = bpp;
    int rc = drm_ioctl(dev, DRM_IOCTL_MODE_ADDFB, &addfb);
    if (rc == 0) *out_fb_id = addfb.fb_id;
    return rc;
}

int drmPageFlip(struct drm_device *dev, uint32_t crtc_id,
                uint32_t fb_id, uint32_t flags){
    if (!dev) return -1;
    struct drm_mode_mode_cmd flip;
    memset(&flip, 0, sizeof(flip));
    flip.crtc_id = crtc_id;
    flip.fb_id = fb_id;
    flip.flags = flags;
    return drm_ioctl(dev, DRM_IOCTL_MODE_PAGE_FLIP, &flip);
}

int drmWaitVblank(struct drm_device *dev, uint32_t crtc_id,
                  uint32_t type, uint32_t sequence){
    if (!dev) return -1;
    struct drm_wait_vblank wv;
    memset(&wv, 0, sizeof(wv));
    wv.request.type = (type & 0xFF) | (crtc_id & 0xFF);
    wv.request.sequence = sequence;
    int rc = drm_ioctl(dev, DRM_IOCTL_WAIT_VBLANK, &wv);
    return rc;
}

uint64_t drmGetVblankCount(struct drm_device *dev, uint32_t crtc_id){
    if (!dev) return 0;
    struct drm_mode_crtc cr;
    memset(&cr, 0, sizeof(cr));
    cr.crtc_id = crtc_id;
    if (drm_ioctl(dev, DRM_IOCTL_MODE_GETCRTC, &cr) == 0){
        return cr.vblank_count;
    }
    return 0;
}
