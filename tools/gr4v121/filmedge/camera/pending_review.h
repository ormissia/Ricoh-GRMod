// SPDX-License-Identifier: GPL-2.0-only
#ifndef GR135_PENDING_REVIEW_H
#define GR135_PENDING_REVIEW_H
#include "frame422.h"

enum { GR_REVIEW_WIDTH = 720, GR_REVIEW_HEIGHT = 480, GR_REVIEW_BYTES = 720 * 480 * 3 / 2 };

typedef struct {
    uint32_t busy, shot;
    uint8_t *pixels;
    void *pool;
    void (*release)(void *, void *);
} Gr135ReviewSlot;

typedef struct {
    uint32_t latest;
    Gr135ReviewSlot slots[2];
} Gr135ReviewCache;

uint32_t gr135_review_accept(Gr135ReviewCache *cache);
void gr135_review_retire(Gr135ReviewCache *cache, uint32_t shot);
uint32_t gr135_review_latest(const Gr135ReviewCache *cache);
uint32_t gr135_review_sequence(const Gr135ReviewCache *cache);
void gr135_review_publish(Gr135ReviewCache *cache, uint32_t shot, const GrFrame422 *frame, FilmRect active,
                          unsigned orientation, void *pool, void *(*allocate)(void *, uint32_t, uint32_t),
                          void (*release)(void *, void *));
/* The reader owns the pixels until it drops the lease, even if capture accepts a new photo. */
Gr135ReviewSlot *gr135_review_take(Gr135ReviewCache *cache, uint32_t shot);
void gr135_review_drop(Gr135ReviewCache *cache, Gr135ReviewSlot *slot);
#endif
