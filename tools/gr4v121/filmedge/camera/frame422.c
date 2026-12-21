// SPDX-License-Identifier: GPL-2.0-only
#include "frame422.h"
#include "../film_gate.h"
#include <string.h>

typedef struct { unsigned x, y; } GatePoint;
#include "film_gate_geometry.inc"

unsigned gr_film_gate_inset(unsigned gate, unsigned width, unsigned height, unsigned row) {
    if (gate == GR_FILM_GATE_SQUARE || width < 6 || height < 2 || row >= height)
        return 0;
    const GatePoint *points;
    unsigned count;
    if (gate == GR_FILM_GATE_EARED) {
        points = eared;
        count = sizeof(eared) / sizeof(*eared);
        if (row > height - 1 - row) row = height - 1 - row;
    } else if (gate == GR_FILM_GATE_SHOULDERED) {
        points = shouldered;
        count = sizeof(shouldered) / sizeof(*shouldered);
    } else {
        return 0;
    }
    unsigned short_edge = width < height ? width : height;
    unsigned center = (2 * row + 1) * GATE_SCALE, scale = 2 * short_edge;
    unsigned max_depth = points[count - 1].y;
    if (row && center >= scale * max_depth) return 0;
    unsigned depth = center / scale, half_depth = max_depth / 2;
    if (!row && depth > half_depth) depth = half_depth;
    for (unsigned i = 1; i < count; ++i) {
        GatePoint to = points[i];
        if (depth >= to.y) continue;
        GatePoint from = points[i - 1];
        unsigned x = from.x + (to.x - from.x) * (depth - from.y) / (to.y - from.y);
        unsigned inset = 2 * ((x * short_edge + GATE_SCALE) / (2 * GATE_SCALE));
        if (inset < 2) inset = 2;
        return 2 * inset < width ? inset : 0;
    }
    return 0;
}

static int valid_frame(const GrFrame422 *frame) {
    if (!frame || !frame->y || !frame->cbcr || !frame->width || (frame->width & 1) || !frame->height ||
        frame->stride < frame->width)
        return 0;
    uint64_t last = (uint64_t)(frame->height - 1) * frame->stride + frame->width;
    return last <= frame->y_bytes && last <= frame->cbcr_bytes;
}

GrColor422 gr422_color(unsigned red, unsigned green, unsigned blue) {
    int r = red, g = green, b = blue;
    return (GrColor422){
        (19595 * r + 38470 * g + 7471 * b + 32768) >> 16,
        (-11059 * r - 21709 * g + 32768 * b + 8421375) >> 16,
        (32768 * r - 27439 * g - 5329 * b + 8421375) >> 16,
    };
}

static void solid(uint8_t *y, uint8_t *c, unsigned n, GrColor422 color) {
    memset(y, color.y, n);
    if (color.cb == color.cr) {
        memset(c, color.cb, n);
    } else {
        for (unsigned x = 0; x < n; x += 2) {
            c[x] = color.cb;
            c[x + 1] = color.cr;
        }
    }
}

int gr422_matte(const GrFrame422 *src, GrFrame422 *dst, FilmRect photo, GrColor422 color) {
    if (!valid_frame(src) || !valid_frame(dst) || photo.x < 0 || photo.y < 0 || (photo.x & 1) ||
        photo.width != (int)src->width || photo.height != (int)src->height ||
        (unsigned)photo.x + src->width > dst->width || (unsigned)photo.y + src->height > dst->height)
        return 0;
    unsigned left = photo.x, top = photo.y, right = left + src->width;
    for (unsigned row = 0; row < dst->height; ++row) {
        uint8_t *y = dst->y + (size_t)row * dst->stride, *c = dst->cbcr + (size_t)row * dst->stride;
        if (row < top || row >= top + src->height) {
            solid(y, c, dst->width, color);
        } else {
            size_t off = (size_t)(row - top) * src->stride;
            solid(y, c, left, color);
            memcpy(y + left, src->y + off, src->width);
            memcpy(c + left, src->cbcr + off, src->width);
            solid(y + right, c + right, dst->width - right, color);
        }
    }
    return 1;
}

static void film_pixels(const uint8_t *rgb, uint8_t *y, uint8_t *cbcr, unsigned width) {
    for (unsigned x = 0; x < width; x += 2, rgb += 6) {
        GrColor422 a = gr422_color(rgb[0], rgb[1], rgb[2]);
        GrColor422 b = gr422_color(rgb[3], rgb[4], rgb[5]);
        int bias = (x >> 1) & 1;
        y[x] = a.y;
        y[x + 1] = b.y;
        cbcr[x] = (uint8_t)((a.cb + b.cb + bias) >> 1);
        cbcr[x + 1] = (uint8_t)((a.cr + b.cr + bias) >> 1);
    }
}

static void side_pixels(uint8_t *y, uint8_t *cbcr, unsigned from, unsigned to, unsigned row) {
    GrColor422 color = gr422_color(FILM_BASE_R, FILM_BASE_G, FILM_BASE_B);
    /* The grain adds equally to R, G and B, so the base chroma is constant. */
    for (unsigned x = from; x < to; x += 2) {
        y[x] = (uint8_t)(color.y + film_base_grain(x, row));
        y[x + 1] = (uint8_t)(color.y + film_base_grain(x + 1, row));
        cbcr[x] = color.cb;
        cbcr[x + 1] = color.cr;
    }
}

int gr135_frame422(Film135 *film, const GrFrame422 *src, GrFrame422 *dst, unsigned gate) {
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
                unsigned photo_row = row - top;
                size_t offset = (size_t)photo_row * src->stride;
                side_pixels(y, c, 0, left, row);
                unsigned inset = gr_film_gate_inset(gate, src->width, src->height, photo_row);
                if (inset) {
                    memcpy(y + left, src->y + offset, inset);
                    memcpy(c + left, src->cbcr + offset, inset);
                    side_pixels(y, c, left + inset, right - inset, row);
                    memcpy(y + right - inset, src->y + offset + src->width - inset, inset);
                    memcpy(c + right - inset, src->cbcr + offset + src->width - inset, inset);
                } else {
                    memcpy(y + left, src->y + offset, src->width);
                    memcpy(c + left, src->cbcr + offset, src->width);
                }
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

static void resample422(const GrFrame422 *src, GrFrame422 *dst, unsigned left, unsigned top,
                        unsigned w, unsigned h) {
    const int64_t dx = ((int64_t)src->width << 16) / w;
    const int64_t dy = ((int64_t)src->height << 16) / h;
    int64_t sy = dy / 2 - 32768;
    int padded = w != dst->width || h != dst->height;
    for (unsigned row = 0; row < dst->height; ++row) {
        uint8_t *y = dst->y + (size_t)row * dst->stride;
        uint8_t *c = dst->cbcr + (size_t)row * dst->stride;
        if (padded) {
            memset(y, 0, dst->width);
            memset(c, 128, dst->width);
        }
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
}

static int resize_views(const GrFrame422 *src, const GrFrame422 *dst) {
    return valid_frame(src) && valid_frame(dst) && src->width <= 65535 && src->height <= 65535 &&
           dst->width <= 65535 && dst->height <= 65535;
}

int gr422_resize(const GrFrame422 *src, GrFrame422 *dst) {
    if (!resize_views(src, dst)) return 0;
    resample422(src, dst, 0, 0, dst->width, dst->height);
    return 1;
}

static int preview_area(const GrFrame422 *src, const GrFrame422 *dst, FilmRect *active) {
    if (!resize_views(src, dst)) return 0;
    unsigned w = dst->width, h = dst->height;
    if ((uint64_t)w * src->height > (uint64_t)h * src->width)
        w = ((uint64_t)h * src->width + src->height / 2) / src->height;
    else
        h = ((uint64_t)w * src->height + src->width / 2) / src->width;
    if (!w || !h) return 0;
    unsigned left = (dst->width - w) / 2, top = (dst->height - h) / 2;
    *active = (FilmRect){(int)left, (int)top, (int)w, (int)h};
    return 1;
}

/* Both native buffers must be usable before overwriting either one. */
int gr135_previews422(const GrFrame422 *src, GrFrame422 dst[2], FilmRect active[2]) {
    if (!preview_area(src, dst, active) || !preview_area(src, dst + 1, active + 1)) return 0;
    for (unsigned i = 0; i < 2; ++i)
        resample422(src, dst + i, active[i].x, active[i].y, active[i].width, active[i].height);
    return 1;
}
