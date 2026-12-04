// SPDX-License-Identifier: GPL-2.0-only
#include "vector_page.h"
#include <limits.h>
#include <string.h>

static unsigned u16(const uint8_t *p) { return p[0] | ((unsigned)p[1] << 8); }
static uint32_t u32(const uint8_t *p) { return u16(p) | ((uint32_t)u16(p + 2) << 16); }

typedef struct {
    const uint8_t *p, *end;
} PackedReader;

static const uint8_t *take(PackedReader *reader, size_t size) {
    if (size > (size_t)(reader->end - reader->p)) return NULL;
    const uint8_t *start = reader->p;
    reader->p += size;
    return start;
}

enum { STOCK_HEADER = 76, OUTLINE_BATCH = 48 };

static int stock_layout(Film135 *film, const uint8_t *data, size_t size, int w, int h) {
    if (!data || size < STOCK_HEADER || memcmp(data, "GFE1", 4)) return 0;
    unsigned gauge = u16(data + 4);
    return (gauge == 135 || gauge == 120) && u16(data + 10) &&
           film135_page_layout(film, data + 12, w, h);
}

int gr_film_measure(const uint8_t *stock, size_t bytes, int w, int h, int *ow, int *oh) {
    Film135 film = {0};
    if (!ow || !oh || !stock_layout(&film, stock, bytes, w, h)) return 0;
    *ow = film.width;
    *oh = film.height;
    return 1;
}

typedef struct {
    Film135 *film;
    const uint8_t **shapes;
    unsigned shape_count;
    int32_t widest;
    int64_t lo, hi;
    unsigned color, count, points, contours;
    FilmShape batch[OUTLINE_BATCH];
} FilmTrack;

static int flush_batch(FilmTrack *track) {
    if (track->count && !film135_append_shapes(track->film, track->color, track->batch,
                                               track->count, track->contours, track->points)) return 0;
    track->count = track->contours = track->points = 0;
    return 1;
}

static int place_instances(FilmTrack *track, const uint8_t *data, unsigned count, int64_t origin) {
    for (unsigned i = 0; i < count; ++i, data += 10) {
        unsigned id = u16(data);
        if (id >= track->shape_count) return 0;
        const uint8_t *shape = track->shapes[id];
        int64_t x = origin + (int32_t)u32(data + 2);
        if (x > track->hi || x + (int32_t)u32(shape + 4) < track->lo) continue;
        if (x < INT32_MIN || x > INT32_MAX) return 0;
        unsigned contours = u16(shape), points = u16(shape + 2);
        if ((track->count == OUTLINE_BATCH || points + track->points > 32767) && !flush_batch(track)) return 0;
        track->batch[track->count++] = (FilmShape){shape + 8, (int32_t)x, (int32_t)u32(data + 6),
                                                   (uint16_t)contours, (uint16_t)points};
        track->points += points; track->contours += contours;
    }
    return 1;
}

static int render_track(FilmTrack *track, PackedReader *reader, unsigned frame) {
    const uint8_t *header = take(reader, 18);
    if (!header) return 0;
    track->color = u32(header);
    int32_t period = (int32_t)u32(header + 4);
    int anchor = (int16_t)u16(header + 8), first = (int16_t)u16(header + 10);
    unsigned cells = u16(header + 12), variants = u16(header + 14), common_count = u16(header + 16);
    if (period <= 0 || !cells || !variants) return 0;
    const uint8_t *common = take(reader, 10u * common_count);
    const uint8_t *indices = take(reader, 2u * cells);
    if (!common || !indices || (size_t)(reader->end - reader->p) < 2u * variants) return 0;
    FilmMemory mem = track->film->memory;
    const uint8_t **variant = mem.alloc(mem.user, variants * sizeof(*variant));
    if (!variant) return 0;
    int ok = 0;
    for (unsigned i = 0; i < variants; ++i) {
        variant[i] = take(reader, 2);
        if (!variant[i] || !take(reader, 10u * u16(variant[i]))) goto done;
    }
    /* Frame numbering selects an imprint independently of its physical pitch.
       Fixed stripes and holes keep the same physical cell for every exposure. */
    if (anchor) first -= (int)frame - anchor;
    for (unsigned i = 0; i < cells; ++i) {
        unsigned choice = u16(indices + 2u * i);
        if (choice >= variants) goto done;
        int64_t x = ((int64_t)first + i) * period;
        if (x > track->hi || x + period + track->widest < track->lo) continue;
        const uint8_t *selected = variant[choice];
        if (!place_instances(track, common, common_count, x) ||
            !place_instances(track, selected + 2, u16(selected), x)) goto done;
    }
    ok = flush_batch(track);
done:
    mem.release(mem.user, variant);
    return ok;
}

int gr_film_open(Film135 *film, int w, int h, const uint8_t *stock, size_t bytes,
                 unsigned frame, FilmMemory memory) {
    if (!film || !stock_layout(film, stock, bytes, w, h) ||
        !frame || frame > u16(stock + 10)) return 0;
    film->memory = memory;
    unsigned shape_count = u16(stock + 6), track_count = u16(stock + 8);
    PackedReader reader = {stock + STOCK_HEADER, stock + bytes};
    if ((size_t)(reader.end - reader.p) < 8u * shape_count) return 0;
    const uint8_t **shapes = NULL;
    if (shape_count) {
        shapes = memory.alloc(memory.user, shape_count * sizeof(*shapes));
        if (!shapes) return 0;
    }
    int ok = 0;
    FilmTrack track = {.film = film, .shapes = shapes, .shape_count = shape_count};
    int32_t along = (int32_t)u32(stock + 12), across = (int32_t)u32(stock + 16);
    /* Both side columns are black along their entire height. Only instantiate
       contours touching the film span above or below the photograph. */
    int64_t span = ((int64_t)w * across + h - 1) / h;
    track.lo = ((int64_t)along - span) / 2 - 2;
    track.hi = ((int64_t)along + span) / 2 + 2;
    for (unsigned i = 0; i < shape_count; ++i) {
        const uint8_t *shape = take(&reader, 8);
        if (!shape) goto done;
        unsigned contours = u16(shape), points = u16(shape + 2);
        int32_t width = (int32_t)u32(shape + 4);
        if (!contours || contours > points || points > 32767 || width < 0 ||
            !take(&reader, 2u * contours + 9u * points)) goto done;
        shapes[i] = shape;
        if (width > track.widest) track.widest = width;
    }
    for (unsigned i = 0; i < track_count; ++i)
        if (!render_track(&track, &reader, frame)) goto done;
    ok = reader.p == reader.end && film135_open_strips(film);
done:
    if (shapes) memory.release(memory.user, shapes);
    if (!ok) film135_destroy(film);
    return ok;
}
