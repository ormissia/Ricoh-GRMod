// SPDX-License-Identifier: GPL-2.0-only
#ifndef GR135_FRAME422_H
#define GR135_FRAME422_H
#include <stddef.h>
#include <stdint.h>
#include "../film135.h"

/* Both byte bounds start at the first visible sample of each plane. */
typedef struct {
    uint8_t *y, *cbcr;
    size_t y_bytes, cbcr_bytes;
    unsigned width, height, stride;
} GrFrame422;

typedef struct {
    uint8_t y, cb, cr;
} GrColor422;

GrColor422 gr422_color(unsigned r, unsigned g, unsigned b);
/* Copy the stored photo into its rectangle, filling the remaining pixels with a solid matte. */
int gr422_matte(const GrFrame422 *source, GrFrame422 *destination, FilmRect photo, GrColor422 color);

/* The caller owns disjoint image planes and publishes the destination only on success. */
int gr135_frame422(Film135 *film, const GrFrame422 *source, GrFrame422 *destination, unsigned gate);
int gr422_resize(const GrFrame422 *source, GrFrame422 *destination);
int gr135_previews422(const GrFrame422 *framed, GrFrame422 destinations[2], FilmRect active[2]);
#endif
