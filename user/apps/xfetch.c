#include <sys/syscall.h>
#include <jpeg.h>

struct fb_info_user {
    unsigned long base;
    unsigned long size;
    unsigned width;
    unsigned height;
    unsigned stride;
    unsigned bpp;
};
#define FB_IOCTL_GET_INFO 0x4600UL

struct uts { char sysname[65]; char nodename[65]; char release[65]; char version[65]; char machine[65]; char domain[65]; };

extern unsigned char _binary_assets_logos_logo_primary_jpeg_start[];
extern unsigned char _binary_assets_logos_logo_primary_jpeg_end[];
extern unsigned long _binary_assets_logos_logo_primary_jpeg_size;

#define ANSI_RESET   "\033[0m"
#define ANSI_BOLD    "\033[1m"

static int sysinfo_ram_mb(unsigned long *out){
    int fd = open("/proc/meminfo", O_RDONLY, 0);
    if (fd < 0) return -1;
    char buf[512];
    long n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = 0;
    char *p = buf;
    while (*p){
        if (strncmp(p, "MemTotal:", 9) == 0){
            p += 9;
            while (*p == ' ') p++;
            unsigned long kb = 0;
            while (*p >= '0' && *p <= '9'){ kb = kb * 10 + (*p - '0'); p++; }
            *out = kb / 1024;
            return 0;
        }
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    return -1;
}

static int sysinfo_uptime(unsigned long *out_sec){
    int fd = open("/proc/uptime", O_RDONLY, 0);
    if (fd < 0) return -1;
    char buf[64];
    long n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = 0;
    unsigned long sec = 0;
    char *p = buf;
    while (*p >= '0' && *p <= '9'){ sec = sec * 10 + (*p - '0'); p++; }
    *out_sec = sec;
    return 0;
}

static void draw_fb_banner(void){
    int fd = open("/dev/fb0", O_RDWR, 0);
    if (fd < 0) return;
    struct fb_info_user info;
    memset(&info, 0, sizeof(info));
    if (syscall3(SYS_ioctl, fd, FB_IOCTL_GET_INFO, (long)&info) < 0){ close(fd); return; }
    if (!info.width || !info.height || !info.size){ close(fd); return; }

    unsigned int *line = (unsigned int *)malloc(info.stride * 4);
    if (!line){ close(fd); return; }

    unsigned banner_h = 64; if (banner_h > info.height) banner_h = info.height;
    for (unsigned y = 0; y < banner_h; y++){
        for (unsigned x = 0; x < info.width; x++){
            unsigned r = (x * 255) / info.width;
            unsigned g = (y * 255) / banner_h;
            unsigned b = 128;
            line[x] = (r << 16) | (g << 8) | b;
        }
        for (unsigned x = info.width; x < info.stride; x++) line[x] = 0;
        lseek(fd, (long)y * (long)info.stride * 4, 0);
        write(fd, line, info.stride * 4);
    }
    free(line);
    close(fd);
    printf("\n[xfetch] framebuffer banner drawn (%ux%u)\n", info.width, info.height);
}

int main(void){
    /* Decode the logo JPEG embedded in this binary */
    size_t logo_len = (size_t)&_binary_assets_logos_logo_primary_jpeg_size;
    struct jpeg_image img;
    if (jpeg_decode(_binary_assets_logos_logo_primary_jpeg_start, logo_len, &img) != 0){
        printf("[xfetch] failed to decode embedded logo JPEG\n");
        return 1;
    }

    printf(ANSI_BOLD "========================================\n" ANSI_RESET);
    printf(ANSI_BOLD "            xnu_xp  system info          \n" ANSI_RESET);
    printf(ANSI_BOLD "========================================\n" ANSI_RESET);
    printf("\n");

    /* Render logo as 2x1 pixel blocks (half-height) using ANSI 24-bit color */
    int logo_w = img.width / 2;  if (logo_w < 1) logo_w = 1;
    int logo_h = img.height / 2; if (logo_h < 1) logo_h = 1;
    int comps = img.components; if (comps < 1) comps = 1; if (comps > 3) comps = 3;

    /* Print logo on left, info on right */
    int info_rows = 8;
    int render_h = logo_h; if (render_h > info_rows) render_h = info_rows;

    for (int row = 0; row < render_h; row++){
        /* Logo line */
        for (int col = 0; col < logo_w; col++){
            int src_y = row * 2;
            int src_x = col * 2;
            size_t idx = (size_t)(src_y * img.width + src_x) * comps;
            unsigned char r = img.pixels[idx];
            unsigned char g = comps > 1 ? img.pixels[idx+1] : r;
            unsigned char b = comps > 2 ? img.pixels[idx+2] : r;
            printf("\033[48;2;%u;%u;%um  \033[0m", r, g, b);
        }
        printf("  ");

        /* Info line */
        switch (row){
            case 0: {
                struct uts u;
                if (syscall1(SYS_uname, (long)&u) == 0)
                    printf(ANSI_BOLD "OS:" ANSI_RESET " %s %s %s (%s)", u.sysname, u.release, u.version, u.machine);
                else printf(ANSI_BOLD "OS:" ANSI_RESET " xnu_xp");
                break;
            }
            case 1: {
                printf(ANSI_BOLD "Host:" ANSI_RESET);
                struct uts u;
                if (syscall1(SYS_uname, (long)&u) == 0) printf(" %s", u.nodename);
                else printf(" xnu_xp");
                break;
            }
            case 2: {
                unsigned long ram = 0;
                if (sysinfo_ram_mb(&ram) == 0)
                    printf(ANSI_BOLD "Memory:" ANSI_RESET " %lu MB", ram);
                else printf(ANSI_BOLD "Memory:" ANSI_RESET " n/a");
                break;
            }
            case 3: {
                unsigned long up = 0;
                if (sysinfo_uptime(&up) == 0){
                    unsigned long h = up / 3600, m = (up % 3600) / 60, s = up % 60;
                    printf(ANSI_BOLD "Uptime:" ANSI_RESET " %lu:%02lu:%02lu", h, m, s);
                } else printf(ANSI_BOLD "Uptime:" ANSI_RESET " n/a");
                break;
            }
            case 4: printf(ANSI_BOLD "Shell:" ANSI_RESET " /bin/sh"); break;
            case 5: printf(ANSI_BOLD "Terminal:" ANSI_RESET " serial / fbcon"); break;
            case 6: printf(ANSI_BOLD "Packages:" ANSI_RESET " 0 (pkg extractor)"); break;
            case 7: printf(ANSI_BOLD "WM:" ANSI_RESET " none (fbcon)"); break;
        }
        printf("\n");
    }

    /* If logo is taller than info rows, print remaining logo lines */
    for (int row = render_h; row < logo_h; row++){
        for (int col = 0; col < logo_w; col++){
            int src_y = row * 2;
            int src_x = col * 2;
            size_t idx = (size_t)(src_y * img.width + src_x) * comps;
            unsigned char r = img.pixels[idx];
            unsigned char g = comps > 1 ? img.pixels[idx+1] : r;
            unsigned char b = comps > 2 ? img.pixels[idx+2] : r;
            printf("\033[48;2;%u;%u;%um  \033[0m", r, g, b);
        }
        printf("\n");
    }

    printf("\n");
    draw_fb_banner();

    printf(ANSI_BOLD "========================================\n" ANSI_RESET);
    printf(" xfetch: xnu_xp system information tool (logo: xpos)\n");
    printf(ANSI_BOLD "========================================\n" ANSI_RESET);

    jpeg_free(&img);
    return 0;
}
