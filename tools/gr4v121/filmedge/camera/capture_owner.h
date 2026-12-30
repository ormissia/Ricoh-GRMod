// SPDX-License-Identifier: GPL-2.0-only
#ifndef GR135_CAPTURE_OWNER_H
#define GR135_CAPTURE_OWNER_H
#include "capture_input.h"
#include "pending_review.h"

typedef struct Gr135NativeBudget Gr135NativeBudget;

typedef struct {
    Gr135ShotPlan plan;
    Gr135EncodedPhoto encoded;
    const void *volatile shooting_info;
    const Gr135NativeBudget *native;
    uint32_t requested_bytes, review_shot;
    uint32_t *pending_counter, exposure;
    uint8_t use_original_layout;
} Gr135CaptureOwner;

/* RecipeBrowser permits 100 live ShootingInfo attachments, released by photo. */
typedef struct {
    Gr135CaptureOwner photos[100];
    Gr135ReviewCache review;
} Gr135Bridge;

struct Gr135NativeBudget {
    uint32_t (*ordinary_total)(void *recipe);
    uint32_t (*ordinary_target)(void *calculator, const void *shot);
    uint32_t (*ordinary_maximum)(void *calculator, const void *shot);
    uint32_t (*target_for_dimensions)(void *calculator, uint32_t quality, uint32_t w, uint32_t h);
    uint32_t (*maximum_for_dimensions)(void *calculator, uint32_t quality, uint32_t w, uint32_t h);
    void (*init_calculator)(void *calculator);
    void (*destroy_calculator)(void *calculator);
    void (*source_dimensions)(const void *shot, uint16_t *w, uint16_t *h);
    const void *(*recipe_shot)(const void *recipe);
    const uint8_t *(*recipe_base)(const void *recipe, unsigned kind);
    uint32_t (*recipe_size)(const void *recipe, unsigned kind);
    void (*ordinary_partition)(void *recipe, const uint8_t *base);
};

uint32_t gr135_capture_budget(Gr135Bridge *b, const Gr135NativeBudget *native, void *recipe, unsigned selection,
                              Gr135Bytes bank);
uint32_t gr135_capture_maximum(Gr135Bridge *b, const Gr135NativeBudget *native, void *calculator,
                               const void *shot, void *recipe);
uint32_t gr135_capture_target(Gr135Bridge *b, const Gr135NativeBudget *native, void *calculator, const void *shot,
                              void *recipe);
Gr135CaptureOwner *gr135_capture_owner(Gr135Bridge *b, const Gr135JpegConfig *cfg);
Gr135Submission *gr135_capture_submission(Gr135Bridge *b, const Gr135JpegConfig *cfg);
uint32_t gr135_capture_review_shot(Gr135Bridge *b, const void *shot);
int gr135_capture_restore(Gr135Bridge *b, const Gr135NativeBudget *native, void *recipe, const void *shot,
                          const uint8_t *base);
int gr135_capture_store(Gr135Bridge *b, const void *shot, unsigned slot, Gr135StoreImage *record);
int gr135_capture_failed_batch(const void *photo_packet);
void gr135_capture_release(Gr135Bridge *b, const void *shot);
#endif
