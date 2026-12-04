// SPDX-License-Identifier: GPL-2.0-only
#ifndef GR_FILM135_H
#define GR_FILM135_H
#include <stddef.h>
#include <stdint.h>
#include <ft2build.h>
#include FT_FREETYPE_H

enum { STRIP_HEIGHT = 32 };
typedef struct {
    void *user;
    void *(*alloc)(void *user, size_t bytes);
    void (*release)(void *user, void *ptr);
} FilmMemory;

typedef struct FilmOutline FilmOutline;
typedef struct { int x, y, width, height; } FilmRect;
typedef struct {
    int width, height, left, top, source_width, source_height;
    double pixels_per_mm, origin_x, film_y;
    unsigned char *rgb;
    void *raster;
    FilmMemory memory;
    FilmOutline *paths;
    unsigned path_count, path_capacity;
} Film135;

/* A complete original outline, translated in units of 0.0001 mm. Its contour
   ends and x/y/tag points are packed little-endian in the stock resource. */
typedef struct {
    const uint8_t *vertices;
    int32_t dx, dy;
    uint16_t contours, points;
} FilmShape;

int film135_page_layout(Film135 *f, const uint8_t geometry[32], int width, int height);
int film135_append_shapes(Film135 *f, uint32_t color, const FilmShape *shapes, unsigned count,
                          unsigned contours, unsigned points);
int film135_open_strips(Film135 *f);

int film135_render(Film135 *film, int y);
void film135_destroy(Film135 *film);
int film_raster_open(void **raster, FilmMemory memory);
int film_raster_paint(void *raster, FT_Outline *outline, FT_Raster_Params *params);
void film_raster_close(void *raster);
#endif
