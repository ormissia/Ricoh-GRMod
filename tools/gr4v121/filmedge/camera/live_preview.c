// SPDX-License-Identifier: GPL-2.0-only
#include "capture_input.h"
#include "vector_page.h"
#include <string.h>

static unsigned rounded(unsigned value, unsigned rate, unsigned divisor) {
    return (value * rate + divisor / 2) / divisor;
}

static unsigned minimum(unsigned a, unsigned b) {
    return a < b ? a : b;
}

typedef struct { unsigned num, den, pixels; } LcdScale;
typedef struct { unsigned start, end; } LcdSpan;

/* The LCD scaler has five bits for each factor. Count only complete output pairs. */
static LcdScale lcd_scale(unsigned target, unsigned source) {
    LcdScale best = {0};
    unsigned error = UINT32_MAX;
    for (unsigned den = 1; den <= 31; ++den) {
        unsigned num = minimum(rounded(target, den, source), 31);
        if (!num) continue;
        unsigned pixels = (source * num / den) & ~1u;
        unsigned delta = target > pixels ? target - pixels : pixels - target;
        if (delta < error) {
            best = (LcdScale){num, den, pixels};
            error = delta;
        }
    }
    return best;
}

/* The sensor crop and LCD output both use complete pairs. Round inward on each grid. */
static LcdSpan lcd_crop(unsigned offset, unsigned length, unsigned native, unsigned source, LcdScale scale) {
    unsigned pair = 2 * native;
    unsigned first = (offset * source + pair - 1) / pair;
    unsigned last = (offset + length) * source / pair;
    return (LcdSpan){2 * ((first * scale.num + scale.den - 1) / scale.den), 2 * (last * scale.num / scale.den)};
}

static int layout(Gr135ShotPlan *result, const GrLiveRequest *r, Gr135Bytes stock, unsigned w, unsigned h) {
    return gr135_border_layout(result, r->selection, stock, w, h, r->orientation);
}

/* Center where possible while keeping the part of the plane hidden by the matte on-screen. */
static int frame_origin(int screen, int frame, int plane, int shift, int *at) {
    int limit = screen - frame, last = screen - plane + shift;
    int lo = shift > 0 ? (shift + 1) & ~1 : 0;
    int hi = (limit < last ? limit : last) & ~1;
    if (hi < lo) return 0;
    int centered = (limit / 2) & ~1;
    *at = centered < lo ? lo : centered > hi ? hi : centered;
    return 1;
}

static int place_frame(const GrLiveRequest *r, Gr135Bytes stock, const GrLivePlane *source, GrLiveRect native, GrLiveRect crop,
                       LcdScale h, LcdScale v) {
    if (!h.pixels || !v.pixels)
        return 0;
    LcdSpan columns = lcd_crop(crop.x - native.x, crop.width, native.width, source->source_width, h);
    LcdSpan rows = lcd_crop(crop.y - native.y, crop.height, native.height, source->source_height, v);
    if (columns.end <= columns.start || rows.end <= rows.start)
        return 0;
    unsigned w = columns.end - columns.start, t = rows.end - rows.start;
    unsigned cross_x = w * crop.height, cross_y = t * crop.width;
    unsigned error = cross_x > cross_y ? cross_x - cross_y : cross_y - cross_x;
    Gr135ShotPlan composed;
    if (!layout(&composed, r, stock, w, t))
        return 0;
    /* A frame that fills an axis can keep the scaler's small aspect error. */
    int full = composed.width == r->screen_width || composed.height == r->screen_height;
    if (error > 2 * (crop.width + crop.height) && (!full || error > cross_x / 50))
        return 0;

    int shift_x = (int)columns.start - composed.photo.x, shift_y = (int)rows.start - composed.photo.y;
    int left, top;
    if (!frame_origin(r->screen_width, composed.width, h.pixels, shift_x, &left) ||
        !frame_origin(r->screen_height, composed.height, v.pixels, shift_y, &top))
        return 0;

    GrLivePlane plane = {left - shift_x, top - shift_y, source->source_width, source->source_height,
                         h.num, h.den, v.num, v.den};
    *r->result = (GrLiveFit){
        .native = crop, .viewport = {plane.x, plane.y, h.pixels, v.pixels},
        .aperture = {left + composed.photo.x, top + composed.photo.y, w, t},
        .frame = {left, top, composed.width, composed.height},
        .inverse_x = (crop.width << 16) / w, .inverse_y = (crop.height << 16) / t,
        .plane = plane,
    };
    return 1;
}

int gr135_fit_live(const GrLiveRequest *r, Gr135Bytes stock) {
    GrLivePlane plane = r->original;
    /* Main LCD size and position registers discard the low bit of each axis. */
    plane.x &= ~1u;
    plane.y &= ~1u;
    plane.source_width &= ~1u;
    plane.source_height &= ~1u;
    GrLiveRect native = {plane.x, plane.y, rounded(plane.source_width, plane.horizontal_num, plane.horizontal_den),
                                          rounded(plane.source_height, plane.vertical_num, plane.vertical_den)};
    if (!native.width || !native.height || !r->aspect_width || !r->aspect_height)
        return 0;
    /* The LCD can still supply the full video plane while the ratio picker shades the crop. */
    GrLiveRect crop = native;
    if (native.width * r->aspect_height > native.height * r->aspect_width) {
        crop.width = rounded(native.height, r->aspect_width, r->aspect_height);
        crop.x += (native.width - crop.width) / 2;
    } else {
        crop.height = rounded(native.width, r->aspect_height, r->aspect_width);
        crop.y += (native.height - crop.height) / 2;
    }
    const GrLiveFit *previous = r->previous;
    if (previous && previous->native.x == crop.x && previous->native.y == crop.y &&
        previous->native.width == crop.width && previous->native.height == crop.height) {
        /* AF can change the source raster while leaving the native crop unchanged. */
        LcdScale h = lcd_scale(previous->viewport.width, plane.source_width);
        LcdScale v = lcd_scale(previous->viewport.height, plane.source_height);
        if (h.pixels == previous->viewport.width && v.pixels == previous->viewport.height &&
            place_frame(r, stock, &plane, native, crop, h, v))
            return 1;
    }

    Gr135ShotPlan composed;
    if (!layout(&composed, r, stock, crop.width & ~1u, crop.height))
        return 0;
    unsigned scale = minimum((r->screen_width << 12) / composed.width,
                             (r->screen_height << 12) / composed.height);
    unsigned longer_side = native.width > native.height ? native.width : native.height;
    unsigned step = 4096 / longer_side;
    if (!step) step = 1;
    step = minimum(step, 16);
    while (scale >= 1024) {
        LcdScale h = lcd_scale(rounded(native.width, scale, 4096), plane.source_width);
        LcdScale v = lcd_scale(rounded(native.height, scale, 4096), plane.source_height);
        if (place_frame(r, stock, &plane, native, crop, h, v))
            return 1;
        scale -= step;
    }
    return 0;
}

static int raster_band(Film135 *film, int top, uint32_t *pixels) {
    int bottom = top + film->top, width = film->width;
    for (int y = top; y < bottom; y += STRIP_HEIGHT) {
        if (!film135_render(film, y)) return 0;
        const uint8_t *rgb = film->rgb;
        unsigned count = minimum(STRIP_HEIGHT, bottom - y) * width;
        for (unsigned x = 0; x < count; ++x, rgb += 3)
            *pixels++ = 0xff000000u | gr_osd_rgb(rgb[0], rgb[1], rgb[2]);
    }
    return 1;
}

static uint32_t *raster_film(const Gr135ShotPlan *layout, FilmMemory memory) {
    Film135 film = {0};
    uint32_t *bands = NULL;
    if (gr_film_open(&film, layout->source_width, layout->source_height,
                     layout->stock.data, layout->stock.bytes, 1, memory)) {
        unsigned samples = film.top * film.width;
        bands = memory.alloc(memory.user, 2 * samples * sizeof(*bands));
        if (bands && (!raster_band(&film, 0, bands) ||
                      !raster_band(&film, film.height - film.top, bands + samples))) {
            memory.release(memory.user, bands);
            bands = NULL;
        }
    }
    film135_destroy(&film);
    return bands;
}

static void draw_film(const GrLiveBorder *live, const Gr135ShotPlan *layout, const uint32_t *bands) {
    const uint32_t edge = 0xff000000u | gr_osd_rgb(FILM_BASE_R, FILM_BASE_G, FILM_BASE_B);
    unsigned band = layout->photo.y, side = layout->photo.x, width = layout->width;
    for (unsigned y = 0; y < layout->height; ++y) {
        uint32_t *row = live->pixels + y * live->stride;
        unsigned bottom = layout->height - band;
        if (y < band || y >= bottom) {
            if (bands)
                memcpy(row, bands + (y < band ? y : band + y - bottom) * width, width * sizeof(*row));
            else
                for (unsigned x = 0; x < width; ++x) row[x] = edge;
            continue;
        }
        for (unsigned x = 0; x < side; ++x) {
            row[x] = edge;
            row[width - 1 - x] = edge;
        }
    }
}

void gr135_draw_live(const GrLiveBorder *live, Gr135Bytes stock, const GrExposureTables *tables,
                     GrLiveFilmCache *cache, FilmMemory memory) {
    if (live->selection >= GR_BORDER_SELECTION) {
        unsigned style = live->selection - GR_BORDER_SELECTION;
        GrBorderLayout layout;
        if (!gr_border_layout(style, live->orientation, live->photo_width, live->photo_height, &layout))
            return;
        GrBorderExposure exposure = {0};
        if (live->has_exposure)
            exposure = gr135_apex_exposure(live->apex, tables);
        gr_border_osd(style, &layout, &exposure, live->pixels, live->stride);
        return;
    }
    Gr135ShotPlan layout;
    if (!gr135_border_layout(&layout, live->selection, stock, live->photo_width, live->photo_height, 0))
        return;
    /* Repaint from cached LCD pixels until the stock or aperture changes. */
    if (cache && (cache->selection != live->selection || cache->photo_width != live->photo_width ||
                  cache->photo_height != live->photo_height)) {
        if (cache->bands) memory.release(memory.user, cache->bands);
        *cache = (GrLiveFilmCache){raster_film(&layout, memory), live->selection, live->photo_width, live->photo_height};
    }
    draw_film(live, &layout, cache ? cache->bands : NULL);
}
