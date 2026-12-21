// SPDX-License-Identifier: GPL-2.0-only
#include "review_first.h"
#include "review_memory.h"
#include "review_screen.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The ordinary 1.21 image-memory manager creates these two classes. The full
   property contains native strings; a private record must use its real ctor. */
typedef struct {
    uint8_t valid, reserved01[3];
    uint32_t total, position;
    uint8_t medium, reserved0d;
    uint16_t directory, file;
    uint8_t type, reserved13[0x19];
    uint8_t ready[4], main[0x4c], screen[0x4c], thumb[0x4c], rest[0x518];
} Photo;
typedef Gr135PlaybackMemory Memory;
typedef struct {
    uintptr_t vtable;
    volatile uint8_t cancelled;
} Job;
typedef struct {
    uint32_t reserved;
    void *handle;
} Open;
_Static_assert(sizeof(Photo) == 0x62c && offsetof(Photo, ready) == 0x2c && offsetof(Photo, thumb) == 0xc8 &&
                   sizeof(Memory) == 32,
               "GR IV HDF 1.21 image data");

#define ROM(address, result, ...) ((result (*)(__VA_ARGS__))(uintptr_t)(address))
#define build_frame ROM(0x536c6f18, int, void *, void *, void *, uint32_t, void *)
#define read_job ROM(0x536c6810, int, void *, void *, void *)
#define read_open ROM(0x5370a244, int, void *, void *, uint32_t, void *, void *)
#define read_metadata ROM(0x53709fbc, int, void *, void *, int32_t, void *)
#define make_photo ROM(0x5370b818, void, void *, int)
#define drop_photo ROM(0x5370ba74, void, void *)
#define make_memory ROM(0x536c3a5c, void, void *)
#define drop_memory ROM(0x536c3b70, void, void *)
#define resize_memory ROM(0x536c3c58, void, void *, uint32_t, uint16_t)
#define image_bytes ROM(0x536c3ac8, uint8_t *, void *)
#define allocate ROM(0x53909154, void *, uint32_t)
#define deallocate ROM(0x53909190, void, void *)

static uint32_t key(const Photo *p) {
    return ((uint32_t)p->directory << 16) | p->file;
}
static int same(const Gr135FirstFrame *s, const Photo *p) {
    return s->medium == p->medium && s->file == key(p);
}
static uint16_t le16(const uint8_t *p) {
    return p[0] | ((uint16_t)p[1] << 8);
}
static int marked(Memory *m) {
    static const char prefix[] = "\xff\xd8" GR135_REVIEW_COMMENT;
    if (m->bytes < sizeof(prefix) - 1 + 8 || !m->backing)
        return 0;
    const uint8_t *b = image_bytes(m);
    if (!b || memcmp(b, prefix, sizeof(prefix) - 1))
        return 0;
    b += sizeof(prefix) - 1;
    return le16(b) && le16(b + 2) && le16(b + 4) >= le16(b) && le16(b + 6) >= le16(b + 2);
}

static int replace_frame(void *job, void *view, Photo *photo, unsigned layer, Memory *target) {
    Memory next;
    make_memory(&next);
    int fits = !build_frame(job, view, photo, layer, &next) && !((Job *)job)->cancelled &&
               next.backing && target->backing && next.bytes == target->bytes &&
               next.bytes && next.alignment == target->alignment && next.mode == target->mode &&
               !memcmp(next.geometry, target->geometry, sizeof(next.geometry));
    if (fits) {
        void *old = target->backing;
        target->backing = next.backing;
        next.backing = old;
    }
    drop_memory(&next);
    return fits;
}

int gr135_review_frame(Gr135FirstFrame *s, void *j, void *view, void *p0, uint32_t layer, void *dst) {
    Job *job = j;
    Photo *p = p0;
    if (!s || job->vtable != 0x53effa58u || (layer != 1 && layer != 2) || !dst || job->cancelled ||
        !p->valid || p->type > 5 || !p->ready[layer] || !p->file || !p->directory)
        return build_frame(job, view, p, layer, dst);
    void *empty = NULL;
    if (!__atomic_compare_exchange_n(&s->job, &empty, (void *)1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return build_frame(job, view, p, layer, dst);
    s->photo = p;
    s->medium = p->medium;
    s->file = key(p);
    s->screen_photo = NULL;
    s->screen_memory = NULL;
    s->preview_layer = layer;
    s->main_complete = 0;
    __atomic_store_n(&s->job, job, __ATOMIC_RELEASE);
    int result = build_frame(job, view, p, layer, dst);
    if (!result && !job->cancelled && same(s, p) && s->screen_photo) {
        Photo *full = s->screen_photo;
        int replaced = s->main_complete && full->ready[0] && replace_frame(job, view, full, 0, dst);
        if (!replaced && !job->cancelled && layer == 2 && s->screen_memory)
            replace_frame(job, view, full, 1, dst);
    }
    if (s->screen_memory) {
        drop_memory(s->screen_memory);
        deallocate(s->screen_memory);
    }
    if (s->screen_photo) {
        drop_photo(s->screen_photo);
        deallocate(s->screen_photo);
    }
    s->screen_memory = NULL;
    s->screen_photo = NULL;
    s->photo = NULL;
    __atomic_store_n(&s->job, NULL, __ATOMIC_RELEASE);
    return job->cancelled ? 2 : result;
}

int gr135_review_transfer(Gr135FirstFrame *s, void *j, void *p0, void *mem) {
    Memory *m = mem;
    Job *job = j;
    if (!s || __atomic_load_n(&s->job, __ATOMIC_ACQUIRE) != j || job->cancelled)
        return read_job(j, p0, m);
    if (m->layer == 1 && p0 == s->screen_photo && s->screen_memory && same(s, s->photo)) {
        Memory *src = s->screen_memory;
        if (m->backing)
            return 1;
        resize_memory(m, src->bytes, 16);
        if (!m->backing || m->bytes != src->bytes)
            return 1;
        memcpy(image_bytes(m), image_bytes(src), src->bytes);
        return 0;
    }
    if (m->layer != s->preview_layer || p0 != s->photo || !same(s, p0))
        return read_job(j, p0, m);
    __atomic_store_n(&s->requested_preview, m, __ATOMIC_RELEASE);
    int result = read_job(j, p0, m);
    __atomic_store_n(&s->requested_preview, NULL, __ATOMIC_RELEASE);
    return result;
}

int gr135_review_file_layer(Gr135FirstFrame *s, void *still, void *open, uint32_t layer, void *p0, void *mem) {
    const int ok = read_open(still, open, layer, p0, mem);
    if (!ok || !s || layer != s->preview_layer || __atomic_load_n(&s->requested_preview, __ATOMIC_ACQUIRE) != mem)
        return ok;
    Photo *photo = p0;
    Job *job = __atomic_load_n(&s->job, __ATOMIC_ACQUIRE);
    if (!job || job == (void *)1 || job->cancelled || p0 != s->photo || !same(s, photo) ||
        ((uint8_t *)still)[0x28] || (layer == 2 && !marked(mem)))
        return ok;
    /* With the normal per-read handle, MediaManager closes this open file as
       soon as this function returns. Never do an album "current file" lookup. */
    void *handle = ((Open *)open)->handle;
    if (!handle)
        return ok;
    Photo *fresh = allocate(sizeof(*fresh));
    if (!fresh)
        return ok;
    make_photo(fresh, 0);
    s->screen_photo = fresh;
    fresh->type = photo->type;
    fresh->valid = photo->valid;
    fresh->medium = photo->medium;
    fresh->file = photo->file;
    fresh->directory = photo->directory;
    fresh->total = photo->total;
    fresh->position = photo->position;
    uint8_t *flags = (uint8_t *)still + 0x10;
    uint8_t saved[3];
    memcpy(saved, flags, 3);
    __atomic_store_n(&s->probe_open, open, __ATOMIC_RELEASE);
    int loaded = read_metadata(still, open, -3, fresh);
    __atomic_store_n(&s->probe_open, NULL, __ATOMIC_RELEASE);
    if (!loaded || job->cancelled || ((Open *)open)->handle != handle || !same(s, photo)) {
        s->main_complete = 0;
    } else if (layer == 2 && fresh->ready[1]) {
        uint32_t n;
        memcpy(&n, fresh->screen + 0x28, sizeof(n));
        if (n >= 386 && n <= 0x10000u) {
            Memory *m = allocate(sizeof(*m));
            if (m) {
                make_memory(m);
                resize_memory(m, n, 16);
                m->layer = 1;
                if (m->backing && m->bytes == n && read_open(still, open, 1, fresh, m) &&
                    ((Open *)open)->handle == handle && !job->cancelled && same(s, photo))
                    s->screen_memory = m;
                else {
                    drop_memory(m);
                    deallocate(m);
                }
            }
        }
    }
    memcpy(flags, saved, 3);
    return ok;
}
