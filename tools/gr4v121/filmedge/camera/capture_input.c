// SPDX-License-Identifier: GPL-2.0-only
#include "capture_input.h"
#include "pending_review.h"
#include "review_screen.h"
#include "vector_page.h"
#include <string.h>

#if UINTPTR_MAX == UINT32_MAX
_Static_assert(offsetof(Gr135JpegWorkspace, bytes) == 0x10, "native JPEG workspace");
_Static_assert(offsetof(Gr135StoreImage, bytes) == 0x28 && offsetof(Gr135StoreImage, stream) == 0x34,
               "native Store jpeg record");
_Static_assert(sizeof(Gr135JpegPicture) == 0x20 && offsetof(Gr135JpegPicture, width) == 0x10, "native picture");
_Static_assert(sizeof(Gr135JpegOutput) == 0x18 && offsetof(Gr135JpegOutput, actual) == 0xc, "native output");
_Static_assert(offsetof(Gr135JpegConfig, shot) == 0x34 && offsetof(Gr135JpegConfig, process_settings) == 0x38 &&
                   offsetof(Gr135JpegConfig, pictures) == 0x3c && offsetof(Gr135JpegConfig, outputs) == 0x4c &&
                   sizeof(Gr135JpegConfig) == 0x5c,
               "native JPEG config prefix");
_Static_assert(offsetof(Gr135JpegArgs, config) == 8, "native JPEG arguments");
#endif

static int disjoint(const uint8_t *a, size_t an, const uint8_t *b, size_t bn) {
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    return x <= y ? an <= y - x : bn <= x - y;
}

static int native_view(const Gr135JpegPicture *p, GrFrame422 *v) {
    if (!p || p->format != 1 || !p->y || !p->cbcr || p->cr || !p->width || (p->width & 1) || !p->height ||
        p->width > p->stride || p->height > p->full_height)
        return 0;
    uint32_t span = (uint32_t)(p->height - 1) * p->stride + p->width;
    if (span > UINTPTR_MAX - (uintptr_t)p->y || span > UINTPTR_MAX - (uintptr_t)p->cbcr ||
        !disjoint(p->y, span, p->cbcr, span))
        return 0;
    *v = (GrFrame422){p->y, p->cbcr, span, span, p->width, p->height, p->stride};
    return 1;
}

static int different_views(const GrFrame422 *a, const GrFrame422 *b) {
    return disjoint(a->y, a->y_bytes, b->y, b->y_bytes) && disjoint(a->y, a->y_bytes, b->cbcr, b->cbcr_bytes) &&
           disjoint(a->cbcr, a->cbcr_bytes, b->y, b->y_bytes) &&
           disjoint(a->cbcr, a->cbcr_bytes, b->cbcr, b->cbcr_bytes);
}

static int inputs(const Gr135JpegConfig *cfg, GrFrame422 views[3]) {
    for (int i = 0; i < 3; ++i)
        if (!native_view(cfg->pictures[i], views + i))
            return 0;
    /* Fitted images are written into full archival preview canvases on this capture path. */
    if (views[1].width != 720 || views[1].height != 480 || views[2].width != 160 || views[2].height != 120)
        return 0;
    if (!different_views(views, views + 1) || !different_views(views, views + 2) ||
        !different_views(views + 1, views + 2))
        return 0;
    const Gr135JpegPicture *aux = cfg->pictures[3];
    if (aux && (aux->y || aux->cbcr || aux->cr)) {
        GrFrame422 view;
        if (!cfg->outputs[3] || !native_view(aux, &view) || !different_views(&view, views + 1) ||
            !different_views(&view, views + 2))
            return 0;
    }
    return 1;
}

static int output_partition(const Gr135JpegConfig *cfg, const Gr135ShotPlan *p) {
    if (!p->jpeg_base || !p->jpeg_bytes || p->jpeg_bytes > UINTPTR_MAX - (uintptr_t)p->jpeg_base ||
        !p->original_target || p->original_target > p->original_capacity || p->original_capacity > p->capacity ||
        p->original_target > p->target)
        return 0;
    uintptr_t base = (uintptr_t)p->jpeg_base, previous = base;
    for (int i = 0; i < 4; ++i) {
        const Gr135JpegOutput *o = cfg->outputs[i];
        if (i == 3 && !o)
            o = p->reserved_aux;
        if (!o || !o->data || !o->target || o->target > o->capacity || o->actual)
            return 0;
        uintptr_t start = (uintptr_t)o->data;
        if ((start & 63) || start < previous || start - base > p->jpeg_bytes ||
            o->capacity > p->jpeg_bytes - (start - base))
            return 0;
        previous = start + o->capacity;
    }
    if (!p->workspace || !p->workspace->data || !p->workspace->bytes)
        return 0;
    uintptr_t scratch = (uintptr_t)p->workspace->data;
    if ((scratch & 63) || scratch < previous || scratch - base > p->jpeg_bytes ||
        p->workspace->bytes > p->jpeg_bytes - (scratch - base))
        return 0;
    return cfg->outputs[0]->target == p->target && cfg->outputs[0]->capacity == p->capacity;
}

static void sync_bytes(const Gr135CaptureServices *s, const void *address, uint32_t size) {
    uintptr_t start = (uintptr_t)address;
    uintptr_t aligned = start & ~(uintptr_t)63;
    uint32_t length = (uint32_t)(start - aligned) + size;
    s->sync(aligned, (length + 63u) & ~63u);
}

static void sync_frame(const Gr135CaptureServices *s, const GrFrame422 *v) {
    sync_bytes(s, v->y, (uint32_t)v->y_bytes);
    sync_bytes(s, v->cbcr, (uint32_t)v->cbcr_bytes);
}

/* The native JPEG may omit SOI for the writer. Its tables and scan precede an exact EOI. */
static int completed(const Gr135CaptureServices *s, const Gr135JpegOutput *o, Gr135Bytes reserved, unsigned w,
                     unsigned h) {
    unsigned n = o->actual;
    if (o->data != reserved.data || o->capacity != reserved.bytes || n < 16 || n > reserved.bytes)
        return 0;
    const uint8_t *data = o->data;
    unsigned limit = n < 4096 ? n : 4096;
    sync_bytes(s, data, limit);
    if (n > limit)
        sync_bytes(s, data + n - 2, 2);
    if (data[n - 2] != 255 || data[n - 1] != 217)
        return 0;
    unsigned at = data[0] == 255 && data[1] == 216 ? 2 : 0;
    int found = 0;
    while (at + 4 <= limit && data[at] == 255) {
        unsigned marker = data[at + 1], len = data[at + 2] * 256u + data[at + 3];
        if (len < 2 || len > limit - at - 2)
            return 0;
        if (marker == 0xc0 || marker == 0xc1 || marker == 0xc2) {
            if (len < 8 || data[at + 4] != 8 || data[at + 5] * 256u + data[at + 6] != h ||
                data[at + 7] * 256u + data[at + 8] != w)
                return 0;
            found = 1;
        }
        if (marker == 0xda)
            return found;
        at += len + 2;
    }
    return 0;
}

/* IFD1 contains this exact compressed thumbnail even when playback skips APP7. */
static void identify_framed_thumbnail(const Gr135CaptureServices *s, Gr135JpegOutput *thumb,
                                      const Gr135ShotPlan *p) {
    static const uint8_t header[] = GR135_REVIEW_COMMENT;
    enum { prefix = sizeof(header) - 1, added = prefix + 8 };
    uint8_t *jpeg = thumb->data;
    uint32_t n = thumb->actual;
    if (jpeg[0] != 0xff || jpeg[1] != 0xd8 || thumb->capacity - n < added)
        return;
    sync_bytes(s, jpeg, n + added);
    memmove(jpeg + 2 + added, jpeg + 2, n - 2);
    memcpy(jpeg + 2, header, prefix);
    const uint16_t dims[] = {p->source_width, p->source_height, p->width, p->height};
    for (unsigned i = 0; i < 4; ++i) {
        jpeg[2 + prefix + 2 * i] = (uint8_t)dims[i];
        jpeg[3 + prefix + 2 * i] = (uint8_t)(dims[i] >> 8);
    }
    sync_bytes(s, jpeg, n + added);
    thumb->actual = n + added;
}

static void fill_picture(Gr135JpegPicture *p, GrFrame422 *v, uint8_t *base, unsigned w, unsigned h) {
    unsigned stride = (w + 63) & ~63u;
    size_t plane = (size_t)stride * h;
    p->y = base;
    p->cbcr = base + plane;
    p->cr = NULL;
    p->width = (uint16_t)w;
    p->height = p->full_height = (uint16_t)h;
    p->stride = (uint16_t)stride;
    p->x = p->y_origin = 0;
    *v = (GrFrame422){p->y, p->cbcr, plane, plane, w, h, stride};
    for (unsigned y = 0; y < h && stride != w; ++y) {
        size_t off = (size_t)y * stride + w;
        memset(p->y + off, 0, stride - w);
        memset(p->cbcr + off, 128, stride - w);
    }
}

static void publish_preview(const Gr135CaptureServices *s, GrFrame422 *owned, const GrFrame422 *temporary) {
    sync_frame(s, owned);
    for (unsigned y = 0; y < owned->height; ++y) {
        size_t from = (size_t)y * temporary->stride, to = (size_t)y * owned->stride;
        memcpy(owned->y + to, temporary->y + from, owned->width);
        memcpy(owned->cbcr + to, temporary->cbcr + from, owned->width);
    }
    sync_frame(s, owned);
}

/* Compose the first playback frame from this shot's cropped pixels before sizing the full canvas. */
static int publish_review_preview(const Gr135CaptureServices *s, const Gr135ShotPlan *p,
                                  const GrFrame422 *source, void *pool) {
    unsigned limit_x = p->orientation & 1 ? GR_REVIEW_HEIGHT : GR_REVIEW_WIDTH;
    unsigned limit_y = p->orientation & 1 ? GR_REVIEW_WIDTH : GR_REVIEW_HEIGHT;
    unsigned sx = (limit_x << 16) / p->width, sy = (limit_y << 16) / p->height;
    unsigned scale = sx < sy ? sx : sy;
    unsigned w = (source->width * scale >> 16) & ~1u;
    unsigned h = (source->height * scale >> 16) & ~1u;
    if (!w || !h) return 0;

    GrBorderLayout border;
    Film135 film = {0};
    int sized = p->gr_style ? gr_border_layout(p->gr_style, p->orientation, w, h, &border)
                           : gr_film_open(&film, w, h, p->stock.data, p->stock.bytes, p->frame, s->raster_memory);
    int published = 0;
    if (sized) {
        unsigned width = p->gr_style ? border.width : film.width;
        unsigned height = p->gr_style ? border.height : film.height;
        unsigned source_plane = w * h, framed_plane = width * height;
        uint8_t *buffer = s->allocate(pool, 2 * (source_plane + framed_plane), 0);
        if (buffer) {
            GrFrame422 reduced = {buffer, buffer + source_plane, source_plane, source_plane, w, h, w};
            uint8_t *canvas = buffer + 2 * source_plane;
            GrFrame422 framed = {canvas, canvas + framed_plane, framed_plane, framed_plane, width, height, width};
            if (gr422_resize(source, &reduced) &&
                (p->gr_style ? gr_border_draw(p->gr_style, &border, &p->exposure, &reduced, &framed)
                             : gr135_frame422(&film, &reduced, &framed)))
                published = s->preview_ready(s->restore_context, &framed, (FilmRect){0, 0, width, height});
            s->release(pool, buffer);
        }
    }
    film135_destroy(&film);
    return published;
}

uintptr_t gr135_capture_encode(const Gr135CaptureServices *s, const Gr135ShotPlan *p, void *encoder,
                               const Gr135JpegArgs *args, Gr135EncodedPhoto *result) {
    Gr135JpegConfig *cfg = args->config;
    *result = (Gr135EncodedPhoto){0};
    if (!p || !p->shot || cfg->shot != p->shot)
        return s->execute(encoder, args);
    if (!output_partition(cfg, p)) {
        Gr135ShotPlan original = *p;
        original.target = original.original_target;
        original.capacity = original.original_capacity;
        if (p->recipe && p->jpeg_base && p->original_required && p->original_required <= p->jpeg_bytes &&
            s->restore_original_layout &&
            s->restore_original_layout(s->restore_context, p->recipe, p->shot, p->jpeg_base) &&
            output_partition(cfg, &original))
            return s->execute(encoder, args);
        __atomic_store_n(&result->state, GR135_NATIVE_LAYOUT_UNAVAILABLE, __ATOMIC_RELEASE);
        return 0;
    }
    GrFrame422 source[3], fresh[3];
    Gr135JpegPicture pictures[3];
    FilmRect active[3];
    Film135 film = {0};
    void *pool = NULL;
    uint8_t *base = NULL;
    int ready = 0, review_ready = 0;
    GrBorderLayout border = {p->width, p->height, p->orientation, p->photo, p->artwork};
    if (inputs(cfg, source) && source[0].width == p->source_width && source[0].height == p->source_height &&
        p->width <= (UINT16_MAX & ~63u) && (p->gr_style || p->frame)) {
        pool = s->image_pool();
        if (pool && s->preview_ready) {
            sync_frame(s, source);
            review_ready = publish_review_preview(s, p, source, pool);
        }
    }
    if (pool && (p->gr_style || (gr_film_open(&film, source[0].width, source[0].height, p->stock.data,
                                             p->stock.bytes, p->frame, s->raster_memory) &&
                                film.width == p->width && film.height == p->height))) {
        unsigned w[3] = {p->width, source[1].width, source[2].width};
        unsigned h[3] = {p->height, source[1].height, source[2].height};
        const uint64_t total = 2ull * ((w[0] + 63) & ~63u) * h[0] + 2u * (768u * 480u + 192u * 120u);
        if (total <= UINT32_MAX)
            base = s->allocate(pool, (uint32_t)total, 0);
        if (base && !((uintptr_t)base & 63)) {
            uint8_t *next = base;
            for (int i = 0; i < 3; ++i) {
                pictures[i] = *cfg->pictures[i];
                fill_picture(pictures + i, fresh + i, next, w[i], h[i]);
                next += fresh[i].y_bytes + fresh[i].cbcr_bytes;
            }
            active[0] = (FilmRect){0, 0, p->width, p->height};
            if (!s->preview_ready)
                sync_frame(s, source);
            int drawn = p->gr_style ? gr_border_draw(p->gr_style, &border, &p->exposure, source, fresh)
                                    : gr135_frame422(&film, source, fresh);
            ready = drawn && gr135_preview422(fresh, fresh + 1, active + 1) &&
                    gr135_preview422(fresh, fresh + 2, active + 2);
            if (ready) {
                if (!review_ready && s->preview_ready)
                    s->preview_ready(s->restore_context, fresh + 1, active[1]);
                sync_bytes(s, base, (uint32_t)total);
            }
        }
    }
    film135_destroy(&film);
    if (!ready) {
        if (base)
            s->release(pool, base);
        /* The native image still uses its own compressibility target if preparation failed. */
        Gr135JpegOutput *o = cfg->outputs[0];
        if (o && o->target == p->target && o->capacity == p->capacity && p->original_target &&
            p->original_target <= p->original_capacity && p->original_target <= o->target &&
            p->original_capacity <= o->capacity) {
            o->target = p->original_target;
            o->capacity = p->original_capacity;
        }
        return s->execute(encoder, args);
    }
    Gr135JpegConfig local = *cfg;
    Gr135JpegArgs call = *args;
    call.config = &local;
    Gr135Bytes reserved[3];
    for (int i = 0; i < 3; ++i) {
        local.pictures[i] = pictures + i;
        reserved[i] = (Gr135Bytes){local.outputs[i]->data, local.outputs[i]->capacity};
    }
    __atomic_store_n(&result->submitting, &local, __ATOMIC_RELEASE);
    uintptr_t native_result = s->execute(encoder, &call);
    __atomic_store_n(&result->submitting, NULL, __ATOMIC_RELEASE);
    int complete = 1;
    for (int i = 0; i < 3; ++i)
        complete &= completed(s, local.outputs[i], reserved[i], pictures[i].width, pictures[i].height);
    if (complete) {
        identify_framed_thumbnail(s, local.outputs[2], p);
        for (int i = 1; i < 3; ++i)
            publish_preview(s, source + i, fresh + i);
        for (int i = 0; i < 3; ++i) {
            FilmRect r = active[i];
            result->streams[i] = (Gr135Bytes){local.outputs[i]->data, local.outputs[i]->actual};
            result->images[i] =
                (Gr135ImageGeometry){pictures[i].width, pictures[i].height, r.x, r.y, r.width, r.height};
        }
        result->shot = cfg->shot;
        __atomic_store_n(&result->state, GR135_FRAMED, __ATOMIC_RELEASE);
    } else {
        __atomic_store_n(&result->state, GR135_NATIVE_INCOMPLETE, __ATOMIC_RELEASE);
    }
    s->release(pool, base);
    return native_result;
}

int gr135_store_image(const Gr135EncodedPhoto *photo, const void *shot, unsigned slot, Gr135StoreImage *record) {
    if (__atomic_load_n(&photo->state, __ATOMIC_ACQUIRE) != GR135_FRAMED || photo->shot != shot || slot >= 3 ||
        record->stream != photo->streams[slot].data || record->bytes != photo->streams[slot].bytes)
        return 0;
    record->image = photo->images[slot];
    return 1;
}
