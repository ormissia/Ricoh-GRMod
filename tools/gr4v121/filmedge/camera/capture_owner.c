// SPDX-License-Identifier: GPL-2.0-only
#include "capture_owner.h"
#include <string.h>

/* An empty compressed stream is copied with the photo, including after the recipe is freed. */
static const uint8_t failed_primary_stream;

static Gr135CaptureOwner *find(Gr135Bridge *b, const void *shot) {
    if (!b || !shot)
        return NULL;
    for (size_t i = 0; i < sizeof(b->photos) / sizeof(b->photos[0]); ++i)
        if (__atomic_load_n(&b->photos[i].shooting_info, __ATOMIC_ACQUIRE) == shot)
            return b->photos + i;
    return NULL;
}
static Gr135CaptureOwner *reserve(Gr135Bridge *b, const void *shot) {
    for (size_t i = 0; i < sizeof(b->photos) / sizeof(b->photos[0]); ++i) {
        const void *empty = NULL;
        const void *reserved = (const void *)((uintptr_t)shot | 1u);
        if (__atomic_compare_exchange_n(&b->photos[i].shooting_info, &empty, reserved, 0, __ATOMIC_ACQ_REL,
                                        __ATOMIC_RELAXED))
            return b->photos + i;
    }
    return NULL;
}
/* The original BE Prepare owns an aligned ShootingInfo until RecipeBrowser returns the attachment.
   The slot's tagged key reserves it; readers only accept the untagged, fully initialized key. */
static uint32_t make_plan(Gr135ShotPlan *out, const Gr135NativeBudget *n, void *recipe, const void *shot,
                          unsigned selection, Gr135Bytes bank, uint32_t original) {
    *out = (Gr135ShotPlan){.recipe = recipe};
    /* ShootingInfo carries the effective JPEG size (L/M/S/XS), including the 35/50 mm crop limit. */
    if (!selection || ((const uint8_t *)shot)[0x7e0] > 3)
        return original;
    uint16_t w = 0, h = 0;
    n->source_dimensions(shot, &w, &h);
    if (!w || !h || (w & 1) || w > 6192 || h > 4128)
        return original;
    Gr135ShotPlan proposal;
    if (!gr135_plan_border(&proposal, shot, selection, bank, w, h))
        return original;
    uintptr_t calc = 0;
    n->init_calculator(&calc);
    proposal.original_target = n->ordinary_target(&calc, shot);
    proposal.original_capacity = n->ordinary_maximum(&calc, shot);
    proposal.target = n->target_for_dimensions(&calc, 0, proposal.width, proposal.height);
    proposal.capacity = n->maximum_for_dimensions(&calc, 0, proposal.width, proposal.height);
    n->destroy_calculator(&calc);
    if (!proposal.original_target || proposal.original_target > proposal.original_capacity ||
        proposal.original_capacity > original || proposal.target < proposal.original_target ||
        proposal.target > proposal.capacity || proposal.capacity < proposal.original_capacity)
        return original;
    uint32_t extra = proposal.capacity - proposal.original_capacity;
    if (extra > UINT32_MAX - original)
        return original;
    proposal.recipe = recipe;
    proposal.original_required = original;
    proposal.jpeg_bytes = original + extra;
    proposal.workspace = (const Gr135JpegWorkspace *)((const uint8_t *)recipe + 0x194);
    proposal.reserved_aux = (const Gr135JpegOutput *)((const uint8_t *)recipe + 0x178);
    *out = proposal;
    return proposal.jpeg_bytes;
}
uint32_t gr135_capture_budget(Gr135Bridge *b, const Gr135NativeBudget *n, void *recipe, unsigned selection,
                              Gr135Bytes bank) {
    uint32_t original = n->ordinary_total(recipe);
    const void *shot = n->recipe_shot(recipe);
    if (!b || !shot || ((uintptr_t)shot & 3u) || !original)
        return original;
    Gr135CaptureOwner *o = find(b, shot);
    if (o)
        return o->plan.recipe == recipe ? o->requested_bytes : original;
    uint32_t review_shot = gr135_review_accept(&b->review);
    o = reserve(b, shot);
    if (!o) {
        gr135_review_retire(&b->review, review_shot);
        return original;
    }
    o->encoded = (Gr135EncodedPhoto){0};
    o->native = n;
    o->use_original_layout = 0;
    o->pending_counter = NULL;
    o->review_shot = review_shot;
    o->requested_bytes = make_plan(&o->plan, n, recipe, shot, selection, bank, original);
    if (!o->plan.shot)
        gr135_review_retire(&b->review, review_shot);
    __atomic_store_n(&o->shooting_info, shot, __ATOMIC_RELEASE);
    return o->requested_bytes;
}
static Gr135CaptureOwner *projected(Gr135Bridge *b, const void *shot, void *recipe) {
    Gr135CaptureOwner *o = find(b, shot);
    return o && o->plan.shot == shot && o->plan.recipe == recipe && !o->use_original_layout ? o : NULL;
}
uint32_t gr135_capture_review_shot(Gr135Bridge *b, const void *shot) {
    Gr135CaptureOwner *o = find(b, shot);
    return o && __atomic_load_n(&o->encoded.state, __ATOMIC_ACQUIRE) == GR135_FRAMED ? o->review_shot : 0;
}
uint32_t gr135_capture_maximum(Gr135Bridge *b, const Gr135NativeBudget *n, void *calc, const void *shot,
                               void *recipe) {
    Gr135CaptureOwner *o = projected(b, shot, recipe);
    return o ? o->plan.capacity : n->ordinary_maximum(calc, shot);
}
uint32_t gr135_capture_target(Gr135Bridge *b, const Gr135NativeBudget *n, void *calc, const void *shot,
                              void *recipe) {
    Gr135CaptureOwner *o = projected(b, shot, recipe);
    return o ? o->plan.target : n->ordinary_target(calc, shot);
}
Gr135CaptureOwner *gr135_capture_owner(Gr135Bridge *b, const Gr135JpegConfig *cfg) {
    if (!cfg)
        return NULL;
    Gr135CaptureOwner *o = find(b, cfg->shot);
    if (!o || o->plan.shot != cfg->shot || o->use_original_layout)
        return NULL;
    const uint8_t *r = (const uint8_t *)o->plan.recipe;
    for (unsigned i = 0; i < 4; ++i) {
        const void *output = r + 0x130 + i * 0x18;
        if (cfg->outputs[i] != output && (i < 3 || cfg->outputs[i]))
            return NULL;
    }
    const Gr135NativeBudget *n = o->native;
    o->plan.jpeg_base = n->recipe_base(r, 4);
    o->plan.jpeg_bytes = n->recipe_size(r, 4);
    return o;
}
Gr135Submission *gr135_capture_submission(Gr135Bridge *b, const Gr135JpegConfig *cfg) {
    Gr135CaptureOwner *o = b && cfg ? find(b, cfg->shot) : NULL;
    if (!o)
        return NULL;
    Gr135Submission *pending = __atomic_load_n(&o->encoded.submitting, __ATOMIC_ACQUIRE);
    return pending && &pending->config == cfg ? pending : NULL;
}

int gr135_capture_restore(Gr135Bridge *b, const Gr135NativeBudget *n, void *recipe, const void *shot,
                          const uint8_t *base) {
    Gr135CaptureOwner *o = projected(b, shot, recipe);
    if (!o || !base || n->recipe_base(recipe, 4) != base || o->plan.original_required > n->recipe_size(recipe, 4))
        return 0;
    o->use_original_layout = 1;
    n->ordinary_partition(recipe, base);
    return 1;
}
int gr135_capture_store(Gr135Bridge *b, const void *shot, unsigned slot, Gr135StoreImage *record) {
    Gr135CaptureOwner *o = find(b, shot);
    if (!o || !record || slot >= 3)
        return 0;
    Gr135EncodeState state = __atomic_load_n(&o->encoded.state, __ATOMIC_ACQUIRE);
    if (o->plan.shot == shot && (state == GR135_NATIVE_INCOMPLETE || state == GR135_NATIVE_LAYOUT_UNAVAILABLE)) {
        record->bytes = 0;
        record->fields[0] = 0; /* StoreImageInformation compressed data available. */
        record->stream = slot == 0 ? &failed_primary_stream : NULL;
        return 1;
    }
    return gr135_store_image(&o->encoded, shot, slot, record);
}
int gr135_capture_failed_batch(const void *photo_packet) {
    const uint8_t *packet = photo_packet;
    if (!packet)
        return 0;
    for (size_t medium = 0; medium < 3; ++medium) {
        if (!packet[medium])
            continue;
        const Gr135StoreImage *primary = (const Gr135StoreImage *)(packet + 0x18 + medium * 0x5cc);
        if (!primary->bytes && primary->stream == &failed_primary_stream)
            return 1;
    }
    return 0;
}
void gr135_capture_release(Gr135Bridge *b, const void *shot) {
    Gr135CaptureOwner *o = find(b, shot);
    if (o) {
        /* A finished preview owns its pixels through the queued file write. */
        if (__atomic_load_n(&o->encoded.state, __ATOMIC_ACQUIRE) != GR135_FRAMED)
            gr135_review_retire(&b->review, o->review_shot);
        /* Reuse a failed exposure only if no later photo has taken a number. */
        if (o->pending_counter) {
            uint32_t after = o->exposure + 1;
            __atomic_compare_exchange_n(o->pending_counter, &after, o->exposure, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
        }
        __atomic_store_n(&o->shooting_info, NULL, __ATOMIC_RELEASE);
    }
}
