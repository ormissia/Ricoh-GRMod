// SPDX-License-Identifier: GPL-2.0-only
#ifndef GR_BORDER_H
#define GR_BORDER_H

#include "frame422.h"
#include "gr_border_ids.h"

typedef struct {
    unsigned width, height, orientation;
    FilmRect photo;
    FilmRect artwork; /* Part of the stored photo covered by an overlay, if any. */
} GrBorderLayout;

typedef struct {
    unsigned aperture_tenths, shutter_num, shutter_den, iso;
} GrBorderExposure;

/* Orientation uses the camera's 0, left, down, right order. All geometry is in stored pixels. */
int gr_border_layout(unsigned style, unsigned orientation, unsigned width, unsigned height, GrBorderLayout *layout);
int gr_border_draw(unsigned style, const GrBorderLayout *layout, const GrBorderExposure *exposure,
                   const GrFrame422 *source, GrFrame422 *destination);
/* Render into an OSD frame with the LCD video plane visible through the photo aperture. */
void gr_border_osd(unsigned style, const GrBorderLayout *layout,
                   const GrBorderExposure *exposure, uint32_t *pixels, unsigned stride);

/* LCD format 5 stores red, green, blue and alpha in byte order. */
static inline uint32_t gr_osd_rgb(unsigned red, unsigned green, unsigned blue) {
    return red | (green << 8) | (blue << 16);
}

#endif
