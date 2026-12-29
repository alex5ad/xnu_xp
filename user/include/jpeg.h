#pragma once
#include <stddef.h>
#include <stdint.h>

struct jpeg_image {
    int width;
    int height;
    int components;
    unsigned char *pixels;
};

int jpeg_decode(const unsigned char *data, size_t len, struct jpeg_image *out);
void jpeg_free(struct jpeg_image *img);
