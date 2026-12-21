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
typedef struct { LcdScale scale; LcdSpan span; } LcdAxis;

/* Largest even output at or below the limit with five-bit LCD factors. */
static LcdScale lcd_scale(unsigned limit, unsigned source) {
    LcdScale best = {0};
    for (unsigned den = 1; den <= 31; ++den) {
        unsigned num = minimum(((limit + 2) * den - 1) / source, 31);
        unsigned pixels = (source * num / den) & ~1u;
        if (pixels > best.pixels) {
            best = (LcdScale){num, den, pixels};
            if (pixels == limit) break;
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

/* Normal and AF rasters use different scaler steps. Intersect their available
   output sizes, then keep only the crop covered by both sensor grids. */
static LcdAxis fit_axis(unsigned limit, unsigned source, unsigned peer, unsigned native,
                        unsigned offset, unsigned length) {
    LcdScale a = lcd_scale(limit, source);
    LcdScale b = a;
    if (source != peer && peer) {
        b = lcd_scale(a.pixels, peer);
        while (a.pixels != b.pixels) {
            a = lcd_scale(b.pixels, source);
            b = lcd_scale(a.pixels, peer);
        }
    }
    LcdSpan span = lcd_crop(offset, length, native, source, a);
    if (source != peer && peer && length != native) {
        LcdSpan other = lcd_crop(offset, length, native, peer, b);
        if (other.start > span.start) span.start = other.start;
        span.end = minimum(span.end, other.end);
    }
    return (LcdAxis){a, span};
}

static int layout(Gr135ShotPlan *result, const GrLiveRequest *r, Gr135Bytes stock, unsigned w, unsigned h) {
    return gr135_border_layout(result, r->selection | (r->gate << GR_FILM_GATE_SHIFT), stock, w, h, r->orientation);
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

static int place_frame(const GrLiveRequest *r, Gr135Bytes stock, const GrLivePlane *source, GrLiveRect crop,
                       LcdAxis x, LcdAxis y) {
    LcdScale h = x.scale, v = y.scale;
    LcdSpan columns = x.span, rows = y.span;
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
    /* The normal and AF pipelines project through 5/8 vs 5/7 horizontally
       and 1/1 vs 15/14 vertically. A partial last line rounds inward on AF. */
    unsigned other_w = plane.source_width, other_h = plane.source_height;
    if (plane.horizontal_num == 5 && (plane.horizontal_den == 7 || plane.horizontal_den == 8))
        other_w = rounded(native.width, 15 - plane.horizontal_den, 5) & ~1u;
    if (plane.vertical_num == 15 && plane.vertical_den == 14) {
        native.height = (native.height + 1) & ~1u;
        other_h = native.height;
    } else if (plane.vertical_num == plane.vertical_den) {
        other_h = (native.height * 14 / 15) & ~1u;
    }

    /* The LCD can still supply the full video plane while the ratio picker shades the crop. */
    GrLiveRect crop = native;
    if (native.width * r->aspect_height > native.height * r->aspect_width) {
        crop.width = rounded(native.height, r->aspect_width, r->aspect_height);
        crop.x += (native.width - crop.width) / 2;
    } else {
        crop.height = rounded(native.width, r->aspect_height, r->aspect_width);
        crop.y += (native.height - crop.height) / 2;
    }

    Gr135ShotPlan composed;
    if (!layout(&composed, r, stock, crop.width & ~1u, crop.height))
        return 0;
    unsigned max_x = (r->screen_width << 12) / composed.width;
    unsigned max_y = (r->screen_height << 12) / composed.height;
    unsigned scale = minimum(max_x, max_y);
    /* Include the next even step for rounding of the matte, and allow a
       shaded axis to use its full plane when inward rounding consumes rows. */
    unsigned w = minimum(r->screen_width, rounded(native.width, scale, 4096) + 2) & ~1u;
    unsigned h = minimum(r->screen_height, rounded(native.height, scale, 4096) + 2) & ~1u;
    if (crop.height < native.height && max_y > max_x) h = r->screen_height;
    if (crop.width < native.width && max_x > max_y) w = r->screen_width;
    const GrLiveFit *prev = r->previous;
    if (prev && prev->native.width == crop.width && prev->native.height == crop.height) {
        w = prev->viewport.width;
        h = prev->viewport.height;
    }
    LcdAxis x = {0}, y = {0};
    while (w >= native.width / 4 && h >= native.height / 4 && w && h) {
        if (w != x.scale.pixels)
            x = fit_axis(w, plane.source_width, other_w, native.width, crop.x - native.x, crop.width);
        if (h != y.scale.pixels)
            y = fit_axis(h, plane.source_height, other_h, native.height, crop.y - native.y, crop.height);
        if (place_frame(r, stock, &plane, crop, x, y)) return 1;
        w = x.scale.pixels;
        h = y.scale.pixels;
        if (!w || !h) break;
        if (w * native.height > h * native.width || (w * native.height == h * native.width && max_x < max_y)) w -= 2;
        else h -= 2;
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
        unsigned inset = gr_film_gate_inset(layout->gate, layout->photo.width, layout->photo.height, y - band);
        if (inset)
            for (unsigned x = side + inset; x < width - side - inset; ++x) row[x] = edge;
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
    unsigned choice = live->selection | (live->gate << GR_FILM_GATE_SHIFT);
    if (!gr135_border_layout(&layout, choice, stock, live->photo_width, live->photo_height, 0))
        return;
    /* Repaint from cached LCD pixels until the stock or aperture changes. */
    if (cache && (cache->selection != live->selection || cache->photo_width != live->photo_width ||
                  cache->photo_height != live->photo_height)) {
        if (cache->bands) memory.release(memory.user, cache->bands);
        *cache = (GrLiveFilmCache){raster_film(&layout, memory), live->selection, live->photo_width, live->photo_height};
    }
    draw_film(live, &layout, cache ? cache->bands : NULL);
}
