// SPDX-License-Identifier: GPL-2.0-only
#include "pending_review.h"
#include <string.h>

/* Valid generations are even. The low bit retires a generation without making
   a later observer confuse it with the same address used by another recipe. */
static int try_lock(Gr135ReviewSlot *slot) {
    uint32_t idle = 0;
    return __atomic_compare_exchange_n(&slot->busy, &idle, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

static void clear(Gr135ReviewSlot *slot) {
    if (slot->pixels) {
        slot->release(slot->pool, slot->pixels);
        slot->pixels = NULL;
    }
    slot->shot = 0;
}

uint32_t gr135_review_latest(const Gr135ReviewCache *cache) {
    uint32_t latest = __atomic_load_n(&cache->latest, __ATOMIC_ACQUIRE);
    return latest & 1 ? 0 : latest;
}

uint32_t gr135_review_sequence(const Gr135ReviewCache *cache) {
    return __atomic_load_n(&cache->latest, __ATOMIC_ACQUIRE) & ~1u;
}

void gr135_review_drop(Gr135ReviewCache *cache, Gr135ReviewSlot *slot) {
    uint32_t shot = slot->shot;
    if (shot != gr135_review_latest(cache))
        clear(slot);
    __atomic_store_n(&slot->busy, 0, __ATOMIC_RELEASE);
    /* Retirement may have skipped this lease just before it was unlocked. */
    if (shot && shot != gr135_review_latest(cache) && try_lock(slot)) {
        if (slot->shot != gr135_review_latest(cache))
            clear(slot);
        __atomic_store_n(&slot->busy, 0, __ATOMIC_RELEASE);
    }
}

static void sweep(Gr135ReviewCache *cache) {
    for (unsigned i = 0; i < sizeof(cache->slots) / sizeof(cache->slots[0]); ++i) {
        Gr135ReviewSlot *slot = &cache->slots[i];
        if (try_lock(slot))
            gr135_review_drop(cache, slot);
    }
}

uint32_t gr135_review_accept(Gr135ReviewCache *cache) {
    uint32_t old = __atomic_load_n(&cache->latest, __ATOMIC_RELAXED), next;
    do {
        next = (old & ~1u) + 2;
        if (!next) next = 2;
    } while (!__atomic_compare_exchange_n(&cache->latest, &old, next, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED));
    sweep(cache);
    return next;
}

void gr135_review_retire(Gr135ReviewCache *cache, uint32_t shot) {
    if (shot && __atomic_compare_exchange_n(&cache->latest, &shot, shot | 1u, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        sweep(cache);
}

static unsigned source_offset(const GrFrame422 *frame, FilmRect area, unsigned orientation,
                              unsigned x, unsigned y) {
    unsigned sx = x, sy = y;
    switch (orientation) {
    case 1: sx = area.width - 1 - y; sy = x; break;
    case 2: sx = area.width - 1 - x; sy = area.height - 1 - y; break;
    case 3: sx = y; sy = area.height - 1 - x; break;
    }
    return (area.y + sy) * frame->stride + area.x + sx;
}

/* The native slideshow and single-picture compositor consume interleaved 4:2:0. */
static void screen420(uint8_t *pixels, const GrFrame422 *frame, FilmRect active, unsigned orientation) {
    const unsigned width = GR_REVIEW_WIDTH, height = GR_REVIEW_HEIGHT, y_bytes = width * height;
    uint8_t *chroma = pixels + y_bytes;
    if (!orientation) {
        for (unsigned y = 0; y < height; ++y)
            memcpy(pixels + y * width, frame->y + y * frame->stride, width);
        for (unsigned y = 0; y < height; y += 2) {
            const uint8_t *first = frame->cbcr + y * frame->stride;
            const uint8_t *second = first + frame->stride;
            for (unsigned x = 0; x < width; ++x)
                chroma[(y / 2) * width + x] = (first[x] + second[x] + 1) / 2;
        }
        return;
    }

    unsigned source_w = orientation & 1 ? active.height : active.width;
    unsigned source_h = orientation & 1 ? active.width : active.height;
    unsigned w = width, h = height;
    if (w * source_h > h * source_w)
        w = (h * source_w + source_h / 2) / source_h;
    else
        h = (w * source_h + source_w / 2) / source_w;
    /* Chroma pairs must never straddle the edge of a rotated preview. */
    w &= ~1u;
    h &= ~1u;
    unsigned left = ((width - w) / 2) & ~1u, top = ((height - h) / 2) & ~1u;
    memset(pixels, 0, y_bytes);
    memset(chroma, 128, y_bytes / 2);
    if (!w || !h)
        return;
    uint32_t step_x = (source_w << 16) / w, step_y = (source_h << 16) / h;
    for (unsigned y = 0, py = step_y / 2; y < h; y += 2, py += 2 * step_y) {
        uint8_t *y0 = pixels + (top + y) * width + left;
        uint8_t *y1 = y0 + width;
        uint8_t *uv = chroma + ((top + y) / 2) * width + left;
        for (unsigned x = 0, px = step_x / 2; x < w; x += 2, px += 2 * step_x) {
            unsigned a = source_offset(frame, active, orientation, px >> 16, py >> 16);
            unsigned b = source_offset(frame, active, orientation, (px + step_x) >> 16, py >> 16);
            unsigned c = source_offset(frame, active, orientation, px >> 16, (py + step_y) >> 16);
            unsigned d = source_offset(frame, active, orientation, (px + step_x) >> 16, (py + step_y) >> 16);
            y0[x] = frame->y[a]; y0[x + 1] = frame->y[b];
            y1[x] = frame->y[c]; y1[x + 1] = frame->y[d];
            a &= ~1u; b &= ~1u; c &= ~1u; d &= ~1u;
            for (unsigned channel = 0; channel < 2; ++channel)
                uv[x + channel] = (frame->cbcr[a + channel] + frame->cbcr[b + channel] +
                                   frame->cbcr[c + channel] + frame->cbcr[d + channel] + 2) / 4;
        }
    }
}

void gr135_review_publish(Gr135ReviewCache *cache, uint32_t shot, const GrFrame422 *frame, FilmRect active,
                          unsigned orientation, void *pool, void *(*allocate)(void *, uint32_t, uint32_t),
                          void (*release)(void *, void *)) {
    if (!shot || shot != gr135_review_latest(cache))
        return;
    for (unsigned i = 0; i < sizeof(cache->slots) / sizeof(cache->slots[0]); ++i) {
        Gr135ReviewSlot *slot = &cache->slots[i];
        if (!try_lock(slot))
            continue;
        if (slot->shot != shot && shot == gr135_review_latest(cache)) {
            clear(slot);
            uint8_t *pixels = pool ? allocate(pool, GR_REVIEW_BYTES, 0) : NULL;
            if (pixels && !((uintptr_t)pixels & 63u)) {
                screen420(pixels, frame, active, orientation);
                slot->pixels = pixels;
                slot->pool = pool;
                slot->release = release;
                slot->shot = shot;
            } else if (pixels) {
                release(pool, pixels);
            }
        }
        int ready = slot->shot == shot;
        gr135_review_drop(cache, slot);
        if (!ready)
            gr135_review_retire(cache, shot);
        return;
    }
    gr135_review_retire(cache, shot);
}

Gr135ReviewSlot *gr135_review_take(Gr135ReviewCache *cache, uint32_t shot) {
    if (!shot || shot != gr135_review_latest(cache))
        return NULL;
    for (unsigned i = 0; i < sizeof(cache->slots) / sizeof(cache->slots[0]); ++i) {
        Gr135ReviewSlot *slot = &cache->slots[i];
        if (!try_lock(slot))
            continue;
        if (slot->shot == shot && shot == gr135_review_latest(cache))
            return slot;
        gr135_review_drop(cache, slot);
    }
    return NULL;
}
