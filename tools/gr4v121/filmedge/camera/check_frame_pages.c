// SPDX-License-Identifier: GPL-2.0-only
#include "frame422.h"
#include "vector_page.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *allocate(void *user, size_t n) { (void)user; return malloc(n); }
static void release(void *user, void *p) { (void)user; free(p); }

static GrFrame422 frame(unsigned w, unsigned h) {
    size_t n = (w + 12u) * h;
    uint8_t *data = malloc(n * 2);
    assert(data);
    memset(data, 0x9f, n * 2);
    return (GrFrame422){.y = data, .cbcr = data + n, .y_bytes = n, .cbcr_bytes = n,
                        .width = w, .height = h, .stride = w + 12};
}

static void check(const uint8_t *data, size_t bytes, unsigned w, unsigned h, unsigned number) {
    unsigned gauge = data[4] | ((unsigned)data[5] << 8);
    unsigned across = gauge == 135 ? 24 : 56, film_mm = gauge == 135 ? 35 : 61;
    unsigned b = 2 * ((h * (film_mm - across) + 2 * across) / (4 * across));
    int width, height;
    assert(gr_film_measure(data, bytes, w, h, &width, &height));
    assert(width == (int)(w + 2*b) && height == (int)(h + 2*b));
    Film135 film = {0};
    assert(gr_film_open(&film, w, h, data, bytes, number, (FilmMemory){NULL, allocate, release}));
    assert((unsigned)film.left == b && (unsigned)film.top == b);
    GrFrame422 src = frame(w,h), dst = frame(width,height);
    for (unsigned y = 0; y < h; ++y) {
        for (unsigned x = 0; x < w; ++x) {
            src.y[y * src.stride + x] = (uint8_t)(x+19*y);
            src.cbcr[y * src.stride + x] = (uint8_t)(7*x+5*y);
        }
    }
    assert(gr135_frame422(&film, &src, &dst));
    for (unsigned y = 0; y < dst.height; ++y) {
        const uint8_t *lum = dst.y + y*dst.stride, *ch = dst.cbcr + y*dst.stride;
        if (y >= b && y < b+h) {
            assert(!memcmp(lum+b, src.y+(y-b)*src.stride,w));
            assert(!memcmp(ch+b, src.cbcr+(y-b)*src.stride,w));
        }
        for (unsigned x = 0; x < b; ++x) {
            assert(lum[x] == 0 && lum[b+w+x] == 0);
            assert(ch[x] == 128 && ch[b+w+x] == 128);
        }
        for (unsigned x = dst.width; x < dst.stride; ++x) assert(lum[x] == 0x9f && ch[x] == 0x9f);
    }
    free(src.y);
    free(dst.y);
    film135_destroy(&film);
}

int main(int argc, char **argv) {
    assert(argc > 1);
    for (int i = 1; i < argc; ++i) {
        FILE *file = fopen(argv[i], "rb");
        assert(file && fseek(file, 0, SEEK_END) == 0);
        long length = ftell(file);
        assert(length > 76 && fseek(file, 0, SEEK_SET) == 0);
        uint8_t *data = malloc((size_t)length);
        assert(data && fread(data, 1, (size_t)length, file) == (size_t)length);
        fclose(file);
        unsigned last = data[10] | ((unsigned)data[11] << 8);
        check(data, (size_t)length, 1690,624,1);
        check(data, (size_t)length, 6186, 412,last);
        check(data, (size_t)length, 1134, 1134,last);
        check(data, (size_t)length, 6192, 2272,last);
        check(data, (size_t)length, 246, 29,2);
        free(data);
    }
    puts("Film canvas, source planes, black side rails and row guards passed.");
}
