// SPDX-License-Identifier: GPL-2.0-only
#ifndef GR135_VECTOR_PAGE_H
#define GR135_VECTOR_PAGE_H
#include "../film135.h"
#include <stdint.h>

int gr_film_measure(const uint8_t *stock, size_t bytes, int width, int height,
                    int *canvas_width, int *canvas_height);
int gr_film_open(Film135 *film, int width, int height, const uint8_t *stock, size_t bytes,
                 unsigned frame, FilmMemory memory);

#endif
