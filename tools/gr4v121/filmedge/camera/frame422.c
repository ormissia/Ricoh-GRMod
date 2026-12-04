// SPDX-License-Identifier: GPL-2.0-only
#include "frame422.h"
#include <string.h>

static int valid_frame(const GrFrame422 *frame) {
    if (!frame || !frame->y || !frame->cbcr || !frame->width || (frame->width & 1) || !frame->height ||
        frame->stride < frame->width)
        return 0;
    uint64_t last = (uint64_t)(frame->height - 1) * frame->stride + frame->width;
    return last <= frame->y_bytes && last <= frame->cbcr_bytes;
}

static void rgb_ycc(const uint8_t *p, int *y, int *cb, int *cr) {
    int r = p[0], g = p[1], b = p[2];
    *y = (19595 * r + 38470 * g + 7471 * b + 32768) >> 16;
    *cb = (-11059 * r - 21709 * g + 32768 * b + 8421375) >> 16;
    *cr = (32768 * r - 27439 * g - 5329 * b + 8421375) >> 16;
}

static void film_pixels(const uint8_t *rgb, uint8_t *y, uint8_t *cbcr, unsigned width) {
    for (unsigned x = 0; x < width; x += 2, rgb += 6) {
        int y0, cb0, cr0, y1, cb1, cr1;
        rgb_ycc(rgb, &y0, &cb0, &cr0);
        rgb_ycc(rgb + 3, &y1, &cb1, &cr1);
        int bias = (x >> 1) & 1;
        y[x] = (uint8_t)y0;
        y[x + 1] = (uint8_t)y1;
        cbcr[x] = (uint8_t)((cb0 + cb1 + bias) >> 1);
        cbcr[x + 1] = (uint8_t)((cr0 + cr1 + bias) >> 1);
    }
}

static void side_pixels(uint8_t *y, uint8_t *cbcr, unsigned from, unsigned to, unsigned row) {
    const uint8_t base[] = {FILM_BASE_R, FILM_BASE_G, FILM_BASE_B};
    int luma, cb, cr;
    rgb_ycc(base, &luma, &cb, &cr);
    /* The grain adds equally to R, G and B, so the base chroma is constant. */
    for (unsigned x = from; x < to; x += 2) {
        y[x] = (uint8_t)(luma + film_base_grain(x, row));
        y[x + 1] = (uint8_t)(luma + film_base_grain(x + 1, row));
        cbcr[x] = (uint8_t)cb;
        cbcr[x + 1] = (uint8_t)cr;
    }
}

int gr135_frame422(Film135 *film, const GrFrame422 *src, GrFrame422 *dst) {
    if (!film || !film->rgb || !valid_frame(src) || !valid_frame(dst) ||
        src->width != (unsigned)film->source_width || src->height != (unsigned)film->source_height ||
        dst->width != (unsigned)film->width || dst->height != (unsigned)film->height ||
        film->left <= 0 || (film->left & 1) || film->top <= 0 ||
        dst->width - src->width != 2u * film->left || dst->height - src->height != 2u * film->top)
        return 0;
    unsigned left = (unsigned)film->left, top = (unsigned)film->top;
    unsigned right = left + src->width, bottom = top + src->height;
    for (unsigned start = 0; start < dst->height; start += STRIP_HEIGHT) {
        unsigned end = start + STRIP_HEIGHT;
        if (end > dst->height) end = dst->height;
        if ((start < top || end > bottom) && !film135_render(film, (int)start)) return 0;
        for (unsigned row = start; row < end; ++row) {
            uint8_t *y = dst->y + (size_t)row * dst->stride, *c = dst->cbcr + (size_t)row * dst->stride;
            if (row >= top && row < bottom) {
                size_t offset = (size_t)(row - top) * src->stride;
                side_pixels(y, c, 0, left, row);
                memcpy(y + left, src->y + offset, src->width);
                memcpy(c + left, src->cbcr + offset, src->width);
                side_pixels(y, c, right, dst->width, row);
            } else {
                const uint8_t *rgb = film->rgb + 3 * (size_t)(row - start) * dst->width;
                film_pixels(rgb, y, c, dst->width);
            }
        }
    }
    return 1;
}

static unsigned position_q8(int64_t center_q16, unsigned count) {
    if (center_q16 < 0)
        return 0;
    uint64_t last = (uint64_t)(count - 1) << 8;
    uint64_t q8 = (uint64_t)center_q16 >> 8;
    return (unsigned)(q8 < last ? q8 : last);
}

static unsigned sample(const uint8_t *a, const uint8_t *b, unsigned qx, unsigned fy, unsigned width,
                       unsigned step) {
    unsigned x0 = qx >> 8, x1 = x0 + (x0 + 1 < width), fx = qx & 255;
    unsigned first = a[x0 * step] * (256 - fx) + a[x1 * step] * fx;
    unsigned second = b[x0 * step] * (256 - fx) + b[x1 * step] * fx;
    return (first * (256 - fy) + second * fy + 32768) >> 16;
}

int gr135_preview422(const GrFrame422 *src, GrFrame422 *dst, FilmRect *active) {
    if (!valid_frame(src) || !valid_frame(dst) || !active || src->width > 65535 || src->height > 65535 ||
        dst->width > 65535 || dst->height > 65535)
        return 0;
    unsigned w = dst->width, h = dst->height;
    if ((uint64_t)w * src->height > (uint64_t)h * src->width)
        w = ((uint64_t)h * src->width + src->height / 2) / src->height;
    else
        h = ((uint64_t)w * src->height + src->width / 2) / src->width;
    if (!w || !h)
        return 0;
    unsigned left = (dst->width - w) / 2, top = (dst->height - h) / 2;
    *active = (FilmRect){(int)left, (int)top, (int)w, (int)h};
    const int64_t dx = ((int64_t)src->width << 16) / w;
    const int64_t dy = ((int64_t)src->height << 16) / h;
    int64_t sy = dy / 2 - 32768;
    for (unsigned row = 0; row < dst->height; ++row) {
        uint8_t *y = dst->y + (size_t)row * dst->stride;
        uint8_t *c = dst->cbcr + (size_t)row * dst->stride;
        memset(y, 0, dst->width);
        memset(c, 128, dst->width);
        if (row < top || row >= top + h)
            continue;
        unsigned qy = position_q8(sy, src->height), y0 = qy >> 8;
        unsigned y1 = y0 + (y0 + 1 < src->height), fy = qy & 255;
        const uint8_t *ya = src->y + (size_t)y0 * src->stride, *yb = src->y + (size_t)y1 * src->stride;
        const uint8_t *ca = src->cbcr + (size_t)y0 * src->stride, *cb = src->cbcr + (size_t)y1 * src->stride;
        int64_t sx = dx / 2 - 32768;
        for (unsigned x = left; x < left + w; ++x, sx += dx)
            y[x] = (uint8_t)sample(ya, yb, position_q8(sx, src->width), fy, src->width, 1);
        /* Chroma is at the pair center. Mix neutral padding into a split boundary pair. */
        for (unsigned x = left & ~1u; x < left + w; x += 2) {
            int64_t relative = (int64_t)x - left;
            unsigned partial = x < left || x + 1 >= left + w;
            int64_t source_x = (relative + 1) * dx - 32768;
            if (partial)
                source_x += x < left ? dx / 2 : -(dx / 2);
            unsigned qx = position_q8((source_x - 32768) / 2, src->width / 2);
            for (unsigned channel = 0; channel < 2; ++channel) {
                unsigned color = sample(ca + channel, cb + channel, qx, fy, src->width / 2, 2);
                c[x + channel] = (uint8_t)(partial ? (color + 129) / 2 : color);
            }
        }
        sy += dy;
    }
    return 1;
}
