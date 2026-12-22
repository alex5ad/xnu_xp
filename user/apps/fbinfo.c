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

int main(void) {
    int fd = open("/dev/fb0", O_RDWR, 0);
    if (fd < 0) { printf("fbinfo: open /dev/fb0 failed\n"); return 1; }
    struct fb_info_user info;
    memset(&info, 0, sizeof(info));
    long r = syscall3(SYS_ioctl, fd, FB_IOCTL_GET_INFO, (long)&info);
    if (r < 0) { printf("fbinfo: ioctl failed %ld\n", r); close(fd); return 1; }
    printf("fb0: %ux%u stride=%u bpp=%u size=%u base=0x%x\n",
           info.width, info.height, info.stride, info.bpp, (unsigned)info.size, (unsigned)info.base);
    close(fd);
    return 0;
}
