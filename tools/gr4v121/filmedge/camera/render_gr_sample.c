// SPDX-License-Identifier: GPL-2.0-only
/* Render a host RGB fixture through the same Y/C 4:2:2 compositor as the camera. */
#include "gr_border.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t byte(int value) { return value < 0 ? 0 : value > 255 ? 255 : value; }

static int read_picture(GrFrame422 *src) {
    for (size_t px = 0; px < src->y_bytes; px += 2) {
        uint8_t rgb[6];
        if (fread(rgb, 1, sizeof(rgb), stdin) != sizeof(rgb)) return 0;
        GrColor422 a = gr422_color(rgb[0],rgb[1],rgb[2]), b = gr422_color(rgb[3],rgb[4],rgb[5]);
        src->y[px] = a.y; src->y[px+1] = b.y;
        src->cbcr[px] = (a.cb+b.cb+1)/2; src->cbcr[px+1] = (a.cr+b.cr+1)/2;
    }
    return 1;
}

static void write_picture(const GrFrame422 *dst) {
    printf("P6\n%u %u\n255\n", dst->width, dst->height);
    for (size_t px = 0; px < dst->y_bytes; ++px) {
        int y = dst->y[px], cb = dst->cbcr[px & ~1u]-128, cr = dst->cbcr[px | 1u]-128;
        uint8_t rgb[] = {byte(y + ((91881*cr+32768)>>16)),
                         byte(y - ((22554*cb+46802*cr+32768)>>16)),
                         byte(y + ((116130*cb+32768)>>16))};
        fwrite(rgb, 1, sizeof(rgb), stdout);
    }
}

int main(int argc, char **argv) {
    if (argc != 5) return 1;
    int layer = !strcmp(argv[4], "--layer");
    unsigned style = atoi(argv[1]), width = atoi(argv[2]), height = atoi(argv[3]), orientation = layer ? 0 : atoi(argv[4]);
    GrBorderLayout layout;
    if (!gr_border_layout(style, orientation, width, height, &layout)) return 1;
    size_t n = (size_t)width*height, m = (size_t)layout.width*layout.height;
    const GrBorderExposure exposure = {28,1,400,200};
    if (layer) {
        uint32_t *pixels = calloc(m, sizeof(*pixels));
        if (!pixels) return 1;
        gr_border_osd(style, &layout, &exposure, pixels, layout.width);
        printf("%u %u %d %d\n", layout.width, layout.height, layout.photo.x, layout.photo.y);
        int ok = fwrite(pixels, 4, m, stdout) == m;
        free(pixels);
        return !ok;
    }
    uint8_t *input = malloc(2*n), *output = malloc(2*m);
    if (!input || !output) return 1;
    GrFrame422 src = {input,input+n,n,n,width,height,width};
    GrFrame422 dst = {output,output+m,m,m,layout.width,layout.height,layout.width};
    int ok = read_picture(&src) && gr_border_draw(style,&layout,&exposure,&src,&dst);
    if (ok) write_picture(&dst);
    free(input);
    free(output);
    return !ok;
}
