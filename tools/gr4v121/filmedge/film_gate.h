// SPDX-License-Identifier: GPL-2.0-only
#ifndef GR_FILM_GATE_H
#define GR_FILM_GATE_H

#define GR_FILM_GATE_SHIFT 20
#define GR_FILM_GATE_MASK (3u << GR_FILM_GATE_SHIFT)

enum {
    GR_FILM_GATE_SQUARE,
    GR_FILM_GATE_EARED,
    GR_FILM_GATE_SHOULDERED,
};

/* The film covers the middle of this aperture row between inset and width - inset. */
unsigned gr_film_gate_inset(unsigned gate, unsigned width, unsigned height, unsigned row);

#endif
