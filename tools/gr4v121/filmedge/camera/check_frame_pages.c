// SPDX-License-Identifier: GPL-2.0-only
#include "frame422.h"
#include "vector_page.h"
#include "../film_gate.h"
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

static void check_corners(const uint8_t *data, size_t bytes, unsigned number,
                          const GrFrame422 *dst, unsigned side, unsigned top) {
    /* A wider aperture puts all four original corners inside its uninterrupted film strips. */
    unsigned h = dst->height - 2*top;
    Film135 wide = {0};
    assert(gr_film_open(&wide, dst->width, h, data, bytes, number, (FilmMemory){NULL, allocate, release}));
    GrFrame422 src = frame(dst->width, h), ref = frame(wide.width, wide.height);
    assert(gr135_frame422(&wide, &src, &ref, GR_FILM_GATE_SQUARE));
    for (unsigned corner = 0; corner < 4; ++corner) {
        unsigned x0 = corner & 1 ? dst->width - side : 0, y0 = corner & 2 ? dst->height - top : 0;
        unsigned contrast = 0, error = 0;
        for (unsigned y = y0; y < y0 + top; ++y) {
            for (unsigned x = x0; x < x0 + side; ++x) {
                size_t actual = (size_t)y * dst->stride + x, expected = (size_t)y * ref.stride + side + x;
                int dy = abs(dst->y[actual] - ref.y[expected]), dc = abs(dst->cbcr[actual] - ref.cbcr[expected]);
                /* The grain shifts by up to four luma levels and 4:2:2 rounding by one. */
                error += (dy > 4 ? dy - 4 : 0) + (dc > 1 ? dc - 1 : 0);
                contrast += abs(ref.y[expected] - 12);
            }
        }
        /* Different canvas widths can slightly change contour antialiasing. */
        assert(error <= contrast / 32);
    }
    free(src.y);
    free(ref.y);
    film135_destroy(&wide);
}

static void check_size(const uint8_t *data, size_t bytes, int w, int h, int expected_w, int expected_h) {
    int width, height;
    assert(gr_film_measure(data, bytes, w, h, &width, &height));
    assert(width == expected_w && height == expected_h);
}

static void check_gates(Film135 *film, const GrFrame422 *src, GrFrame422 *dst) {
    unsigned w = src->width, h = src->height;
    unsigned eared = gr_film_gate_inset(GR_FILM_GATE_EARED, w, h, 0);
    unsigned shouldered = gr_film_gate_inset(GR_FILM_GATE_SHOULDERED, w, h, 0);
    assert(eared && shouldered > eared);
    assert(gr_film_gate_inset(GR_FILM_GATE_EARED, w, h, h - 1) == eared);
    assert(!gr_film_gate_inset(GR_FILM_GATE_SHOULDERED, w, h, h - 1));
    for (unsigned gate = GR_FILM_GATE_EARED; gate <= GR_FILM_GATE_SHOULDERED; ++gate) {
        assert(gr135_frame422(film, src, dst, gate));
        for (unsigned y = 0; y < h; ++y) {
            unsigned inset = gr_film_gate_inset(gate, w, h, y);
            assert(!(inset & 1));
            size_t from = y * src->stride, to = (y + film->top) * dst->stride + film->left;
            for (unsigned x = 0; x < w; ++x) {
                if (inset && x >= inset && x < w - inset) {
                    unsigned actual_x = film->left + x, actual_y = film->top + y;
                    assert(dst->y[to + x] == 12 + film_base_grain(actual_x, actual_y));
                    assert(dst->cbcr[to + x] == (x & 1 ? 130 : 126));
                } else {
                    assert(dst->y[to + x] == src->y[from + x]);
                    assert(dst->cbcr[to + x] == src->cbcr[from + x]);
                }
            }
        }
    }
}

static void check(const uint8_t *data, size_t bytes, unsigned w, unsigned h, unsigned number, int compare_corners) {
    unsigned gauge = data[4] | ((unsigned)data[5] << 8);
    unsigned across = gauge == 135 ? 24 : 56, film_mm = gauge == 135 ? 35 : 61;
    unsigned top = 2 * ((h * (film_mm - across) + 2 * across) / (4 * across));
    unsigned side = top;
    if (gauge == 135) {
        /* The side is 0.85 / 5.5 of the already rounded top edge, rounded to even pixels. */
        side = 2 * ((17*top + 110) / 220);
        if (!side) side = 2;
    }
    check_size(data, bytes, w, h, w + 2*side, h + 2*top);
    Film135 film = {0};
    assert(gr_film_open(&film, w, h, data, bytes, number, (FilmMemory){NULL, allocate, release}));
    assert((unsigned)film.left == side && (unsigned)film.top == top);
    GrFrame422 src = frame(w,h), dst = frame(w + 2*side,h + 2*top);
    for (unsigned y = 0; y < h; ++y) {
        for (unsigned x = 0; x < w; ++x) {
            src.y[y * src.stride + x] = (uint8_t)(x+19*y);
            src.cbcr[y * src.stride + x] = (uint8_t)(7*x+5*y);
        }
    }
    assert(gr135_frame422(&film, &src, &dst, GR_FILM_GATE_SQUARE));
    for (unsigned y = 0; y < dst.height; ++y) {
        const uint8_t *lum = dst.y + y*dst.stride, *ch = dst.cbcr + y*dst.stride;
        if (y >= top && y < top+h) {
            assert(!memcmp(lum+side, src.y+(y-top)*src.stride,w));
            assert(!memcmp(ch+side, src.cbcr+(y-top)*src.stride,w));
            for (unsigned x = 0; x < side; ++x) {
                /* RGB (14, 11, 9) with the strip's neutral grain. */
                unsigned chroma = x & 1 ? 130 : 126;
                assert(lum[x] == 12 + film_base_grain(x, y));
                assert(lum[side+w+x] == 12 + film_base_grain(side+w+x, y));
                assert(ch[x] == chroma && ch[side+w+x] == chroma);
            }
        }
        for (unsigned x = dst.width; x < dst.stride; ++x) assert(lum[x] == 0x9f && ch[x] == 0x9f);
    }
    if (compare_corners) {
        check_corners(data, bytes, number, &dst, side, top);
        check_gates(&film, &src, &dst);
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
        if (data[4] == 135) {
            check_size(data, (size_t)length, 6192, 2272, 6352, 3312);
            check_size(data, (size_t)length, 6192, 2288, 6352, 3336);
            check_size(data, (size_t)length, 6192, 4128, 6484, 6020);
        }
        check(data, (size_t)length, 1690, 624, 1, 1);
        check(data, (size_t)length, 6186, 412, last, 0);
        check(data, (size_t)length, 1134, 1134, last, 0);
        check(data, (size_t)length, 6192, 2272, last, 0);
        check(data, (size_t)length, 246, 27, 2, 0);
        free(data);
    }
    puts("Film canvas, source planes, full-width strips, side base color, gate mask and row guards passed.");
}
