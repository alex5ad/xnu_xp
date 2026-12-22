#include <sys/syscall.h>

struct fb_info_user {
    unsigned long base;
    unsigned long size;
    unsigned width;
    unsigned height;
    unsigned stride;
    unsigned bpp;
};
#define FB_IOCTL_GET_INFO 0x4600UL

static void put_px(unsigned int *fb, unsigned stride, unsigned x, unsigned y, unsigned c) {
    fb[y * stride + x] = c;
}

int main(void) {
    int fd = open("/dev/fb0", O_RDWR, 0);
    if (fd < 0) { printf("fbtest: open /dev/fb0 failed\n"); return 1; }
    struct fb_info_user info; memset(&info, 0, sizeof(info));
    if (syscall3(SYS_ioctl, fd, FB_IOCTL_GET_INFO, (long)&info) < 0) { printf("fbtest: ioctl failed\n"); close(fd); return 1; }
    if (!info.width || !info.height || !info.stride) { printf("fbtest: no fb\n"); close(fd); return 1; }
    printf("fbtest: drawing %ux%u\n", info.width, info.height);

    /* draw color bars (RGBX) */
    unsigned colors[8] = {0x00FF0000,0x0000FF00,0x000000FF,0x00FFFFFF,0x00FFFF00,0x0000FFFF,0x00FF00FF,0x00000000};
    unsigned bar = info.width / 8; if (!bar) bar = 1;
    /* draw line by line to keep stack small */
    unsigned int *line = (unsigned int *)malloc(info.stride * 4);
    if (!line) { printf("fbtest: no mem\n"); close(fd); return 1; }
    for (unsigned y = 0; y < info.height; y++) {
        for (unsigned x = 0; x < info.width; x++) {
            unsigned idx = x / bar; if (idx > 7) idx = 7;
            unsigned c = colors[idx];
            /* top half bright, bottom half darker */
            if (y > info.height/2) c = ((c >> 1) & 0x7F7F7F7F);
            line[x] = c;
        }
        /* pad stride */
        for (unsigned x = info.width; x < info.stride; x++) line[x] = 0;
        lseek(fd, (long)y * (long)info.stride * 4, 0);
        write(fd, line, info.stride * 4);
    }
    free(line);
    printf("fbtest: done\n");
    close(fd);
    return 0;
}
