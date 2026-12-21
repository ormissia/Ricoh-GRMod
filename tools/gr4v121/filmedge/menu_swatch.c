// SPDX-License-Identifier: GPL-2.0-only
/* Write the two printed edges of one exposure, at the sampler's pixel scale. */
#include "camera/vector_page.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *allocate(void *context, size_t size) {
    (void)context;
    return malloc(size);
}

static void release(void *context, void *data) {
    (void)context;
    free(data);
}

static int write_edges(Film135 *film, uint8_t *layer) {
    int top = film->top, bottom = top + film->source_height;
    size_t width = layer ? film->width : film->source_width;
    unsigned start = layer ? 0 : film->left;
    for (int row = 0; row < film->height; row += STRIP_HEIGHT) {
        int end = row + STRIP_HEIGHT < film->height ? row + STRIP_HEIGHT : film->height;
        if (row >= top && end <= bottom) continue;
        if (!film135_render(film, row)) return 0;
        for (int y = row; y < end; ++y) {
            if (y >= top && y < bottom) continue;
            uint8_t *pixels = film->rgb + 3 * ((size_t)(y - row) * film->width + start);
            /* Grain is below menu resolution. Keep the ink and its antialiasing;
               flatten the unprinted base so the bundled swatches compress well. */
            for (size_t x = 0; x < width; ++x) {
                uint8_t *p = pixels + 3 * x;
                int d = film_base_grain((unsigned)x + start, (unsigned)y);
                if (p[0] == FILM_BASE_R + d && p[1] == FILM_BASE_G + d && p[2] == FILM_BASE_B + d) {
                    p[0] = FILM_BASE_R;
                    p[1] = FILM_BASE_G;
                    p[2] = FILM_BASE_B;
                }
                if (layer) memcpy(layer + 4 * (y * width + x), p, 3);
            }
            if (!layer && fwrite(pixels, 3, width, stdout) != width) return 0;
        }
    }
    return 1;
}

static int write_layer(Film135 *film) {
    size_t count = (size_t)film->width * film->height;
    uint8_t *rgba = malloc(count * 4);
    if (!rgba) return 0;
    const uint8_t base[] = {FILM_BASE_R, FILM_BASE_G, FILM_BASE_B, 255};
    for (size_t i = 0; i < count; ++i) memcpy(rgba + 4*i, base, 4);
    for (int y = film->top; y < film->top + film->source_height; ++y)
        memset(rgba + 4*(y * film->width + film->left), 0, 4 * film->source_width);
    printf("%d %d %d %d\n", film->width, film->height, film->left, film->top);
    int ok = write_edges(film, rgba) && fwrite(rgba, 4, count, stdout) == count;
    free(rgba);
    return ok;
}

int main(int argc, char **argv) {
    int layer = argc == 5 && !strcmp(argv[4], "--layer");
    if (argc != 4 && !layer) return 1;
    FILE *in = fopen(argv[1], "rb");
    if (!in || fseek(in, 0, SEEK_END) != 0) return 1;
    long bytes = ftell(in);
    if (bytes < 76 || fseek(in, 0, SEEK_SET) != 0) return 1;
    uint8_t *page = malloc((size_t)bytes);
    if (!page || fread(page, 1, (size_t)bytes, in) != (size_t)bytes) return 1;
    fclose(in);
    Film135 film = {0};
    int ok = gr_film_open(&film, atoi(argv[2]), atoi(argv[3]), page, (size_t)bytes, 1,
                          (FilmMemory){NULL, allocate, release}) &&
             (layer ? write_layer(&film) : write_edges(&film, NULL));
    film135_destroy(&film);
    free(page);
    return ok ? 0 : 1;
}
