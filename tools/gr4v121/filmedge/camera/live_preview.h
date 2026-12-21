// SPDX-License-Identifier: GPL-2.0-only
#ifndef GR_BORDER_LIVE_PREVIEW_H
#define GR_BORDER_LIVE_PREVIEW_H

#include <stdint.h>
#include "../film_gate.h"

typedef struct {
    uint32_t *pixels;
    unsigned photo_width, photo_height, stride;
    unsigned selection, orientation;
    uint32_t apex[3];
    unsigned has_exposure;
    unsigned gate;
} GrLiveBorder;

typedef struct {
    unsigned x, y, width, height;
} GrLiveRect;

/* The video input remains stock. These fields describe the LCD destination only. */
typedef struct {
    unsigned x, y, source_width, source_height;
    unsigned horizontal_num, horizontal_den, vertical_num, vertical_den;
} GrLivePlane;

typedef struct {
    uint32_t request;
    GrLiveRect native, viewport, aperture, frame;
    unsigned inverse_x, inverse_y;
    GrLivePlane plane;
} GrLiveFit;

typedef struct {
    GrLivePlane original;
    unsigned screen_width, screen_height;
    unsigned selection, orientation;
    unsigned aspect_width, aspect_height;
    GrLiveFit *result;
    const GrLiveFit *previous;
    unsigned gate;
} GrLiveRequest;

#define GR_LIVE_SELECTION 0x1ffu
#define GR_LIVE_ASPECT_SHIFT 9
#define GR_LIVE_ORIENTATION_SHIFT 17
#define GR_LIVE_ADJ 0x80000u

#endif
