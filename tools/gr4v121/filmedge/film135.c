#include "film135.h"
#include <math.h>
#include <stdint.h>
#include <string.h>

struct FilmOutline {
    FT_Outline outline;
    int y0, y1;
    unsigned char color[3];
};

static unsigned u16(const uint8_t *p) {
    return p[0] | ((unsigned)p[1] << 8);
}

static uint32_t u32(const uint8_t *p) {
    return u16(p) | ((uint32_t)u16(p + 2) << 16);
}

int film135_page_layout(Film135 *f, unsigned gauge, const uint8_t data[32], int width, int height) {
    double along = (int32_t)u32(data) / 10000.0, across = (int32_t)u32(data + 4) / 10000.0;
    double film_mm = (int32_t)u32(data + 8) / 10000.0;
    if (width < 2 || (width & 1) || width > 32767 || height <= 0 || height > 65535 ||
        along <= 0 || across <= 0 || film_mm <= across) return 0;
    double scale = height / across;
    double top_mm = (film_mm - across) / 2;
    double top = top_mm * scale;
    if (height + 2 * top > 65533) return 0;
    f->top = 2 * (int)lround(top / 2);
    if (!f->top) return 0;
    /* Scale the 135 side from the rendered top border, using SpektraLab's 0.75–0.95 mm midpoint. */
    double side = gauge == 135 ? f->top * 0.85 / top_mm : f->top;
    if (side < 2) side = 2;
    if (width + 2 * side > 32765) return 0;
    f->left = 2 * (int)lround(side / 2);
    f->width = width + 2 * f->left;
    f->height = height + 2 * f->top;
    f->source_width = width; f->source_height = height;
    f->pixels_per_mm = scale;
    f->origin_x = f->left + (width - along * scale) * 0.5;
    f->film_y = 0.5 * (f->height - film_mm * scale);
    return 1;
}

static int reserve_paths(Film135 *f, unsigned capacity) {
    FilmOutline *paths = f->memory.alloc(f->memory.user, capacity * sizeof(*paths));
    if (!paths) return 0;
    if (f->paths) {
        memcpy(paths, f->paths, f->path_count * sizeof(*paths));
        f->memory.release(f->memory.user, f->paths);
    }
    f->paths = paths;
    f->path_capacity = capacity;
    return 1;
}

int film135_append_shapes(Film135 *f, uint32_t color, const FilmShape *shapes, unsigned count,
                          unsigned contours, unsigned points) {
    if (!contours || contours > points || points > 32767) return 0;
    if (f->path_count == f->path_capacity &&
        !reserve_paths(f, f->path_count ? f->path_count * 2 : 16)) return 0;
    FilmOutline *path = &f->paths[f->path_count++];
    *path = (FilmOutline){0};
    path->color[0] = color >> 16; path->color[1] = color >> 8; path->color[2] = color;
    FT_Outline *o = &path->outline;
    o->n_contours = (short)contours; o->n_points = (short)points;
    o->points = f->memory.alloc(f->memory.user, points * sizeof(*o->points) + contours * sizeof(short) + points);
    if (!o->points) return 0;
    o->contours = (void *)(o->points + points);
    o->tags = (void *)(o->contours + contours);
    unsigned ci = 0, pi = 0;
    FT_Pos ymin = 0, ymax = 0;
    for (unsigned i = 0; i < count; ++i) {
        const FilmShape *shape = &shapes[i];
        if (!shape->contours || ci + shape->contours > contours || pi + shape->points > points) return 0;
        const uint8_t *vertex = shape->vertices;
        int last = -1;
        for (unsigned k = 0; k < shape->contours; ++k, vertex += 2) {
            int end = (int)u16(vertex);
            if (end <= last || end >= shape->points) return 0;
            o->contours[ci++] = (short)(pi + end);
            last = end;
        }
        if (last != shape->points - 1) return 0;
        for (unsigned k = 0; k < shape->points; ++k, ++pi, vertex += 9) {
            double x = ((double)shape->dx + (int32_t)u32(vertex)) / 10000.0;
            double y = ((double)shape->dy + (int32_t)u32(vertex + 4)) / 10000.0;
            double px = (f->origin_x + x * f->pixels_per_mm) * 64;
            double py = (f->film_y + y * f->pixels_per_mm) * 64;
            if (px < INT32_MIN || px > INT32_MAX || py < INT32_MIN || py > INT32_MAX) return 0;
            FT_Vector point = {lround(px), lround(py)};
            if (!pi || point.y < ymin) ymin = point.y;
            if (!pi || point.y > ymax) ymax = point.y;
            o->points[pi] = point;
            unsigned tag = vertex[8];
            if (tag > 2) return 0;
            o->tags[pi] = (char)tag;
        }
    }
    path->y0 = (int)floor(ymin / 64.0); path->y1 = (int)ceil(ymax / 64.0);
    return ci == contours && pi == points;
}

int film135_open_strips(Film135 *f) {
    if (!film_raster_open(&f->raster, f->memory)) return 0;
    size_t pixels = (size_t)f->width * STRIP_HEIGHT;
    f->rgb = f->memory.alloc(f->memory.user, pixels * 3);
    return f->rgb != NULL;
}

void film135_destroy(Film135 *f) {
    if (f->paths) {
        for (unsigned i = 0; i < f->path_count; ++i)
            if (f->paths[i].outline.points) f->memory.release(f->memory.user, f->paths[i].outline.points);
        f->memory.release(f->memory.user, f->paths);
    }
    if (f->rgb) f->memory.release(f->memory.user, f->rgb);
    if (f->raster) film_raster_close(f->raster);
    f->paths = NULL; f->rgb = NULL; f->raster = NULL;
    f->path_count = f->path_capacity = 0;
}

static void base_run(unsigned char *pixel, int from, int to, int y) {
    for (int x = from; x < to; ++x, pixel += 3) {
        int delta = film_base_grain(x, y);
        pixel[0] = (unsigned char)(FILM_BASE_R + delta);
        pixel[1] = (unsigned char)(FILM_BASE_G + delta);
        pixel[2] = (unsigned char)(FILM_BASE_B + delta);
    }
}

typedef struct {
    Film135 *film;
    int y0;
    const unsigned char *color;
} StripPaint;

static void spans(int y, int count, const FT_Span *runs, void *user) {
    StripPaint *paint = user;
    unsigned char *row = paint->film->rgb + (size_t)(y - paint->y0) * paint->film->width * 3;
    for (int i = 0; i < count; ++i) {
        unsigned char *p = row + runs[i].x * 3;
        unsigned a = runs[i].coverage;
        if (a == 255) {
            for (unsigned j = 0; j < runs[i].len; ++j, p += 3) memcpy(p, paint->color, 3);
        } else {
            for (unsigned j = 0; j < runs[i].len; ++j, p += 3)
                for (int c = 0; c < 3; ++c)
                    p[c] = (unsigned char)((p[c] * (255 - a) + paint->color[c] * a + 127) / 255);
        }
    }
}

static int paint_band(Film135 *f, int first_row, FT_BBox clip) {
    for (int y = (int)clip.yMin; y < clip.yMax; ++y) {
        unsigned char *row = f->rgb + 3 * ((size_t)(y - first_row) * f->width + clip.xMin);
        base_run(row, (int)clip.xMin, (int)clip.xMax, y);
    }
    StripPaint paint = {f, first_row, NULL};
    FT_Raster_Params params = {0};
    params.flags = FT_RASTER_FLAG_AA | FT_RASTER_FLAG_DIRECT | FT_RASTER_FLAG_CLIP;
    params.clip_box = clip;
    params.gray_spans = spans; params.user = &paint;
    for (unsigned i = 0; i < f->path_count; ++i) {
        FilmOutline *path = &f->paths[i];
        if (path->y0 >= clip.yMax || path->y1 <= clip.yMin) continue;
        paint.color = path->color;
        if (!film_raster_paint(f->raster, &path->outline, &params)) return 0;
    }
    return 1;
}

int film135_render(Film135 *f, int y) {
    int bottom = f->top + f->source_height;
    int end = y + STRIP_HEIGHT;
    if (end > f->height) end = f->height;
    if (y < f->top && !paint_band(f, y, (FT_BBox){0, y, f->width, end < f->top ? end : f->top})) return 0;
    if (end > bottom && !paint_band(f, y, (FT_BBox){0, y > bottom ? y : bottom, f->width, end})) return 0;
    return 1;
}
