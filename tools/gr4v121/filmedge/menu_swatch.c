// SPDX-License-Identifier: GPL-2.0-only
/* Write the two printed edges of one exposure, at the sampler's pixel scale. */
#include "camera/vector_page.h"
#include <stdio.h>
#include <stdlib.h>

static void *allocate(void *context, size_t size) {
    (void)context;
    return malloc(size);
}

static void release(void *context, void *data) {
    (void)context;
    free(data);
}

static int write_edges(Film135 *film) {
    int top = film->top, bottom = top + film->source_height;
    size_t width = (size_t)film->source_width;
    for (int row = 0; row < film->height; row += STRIP_HEIGHT) {
        int end = row + STRIP_HEIGHT < film->height ? row + STRIP_HEIGHT : film->height;
        if (row >= top && end <= bottom) continue;
        if (!film135_render(film, row)) return 0;
        for (int y = row; y < end; ++y) {
            if (y >= top && y < bottom) continue;
            uint8_t *pixels = film->rgb + 3 * ((size_t)(y - row) * film->width + film->left);
            /* Grain is below menu resolution. Keep the ink and its antialiasing;
               flatten the unprinted base so the bundled swatches compress well. */
            for (size_t x = 0; x < width; ++x) {
                uint8_t *p = pixels + 3 * x;
                int d = film_base_grain((unsigned)x + film->left, (unsigned)y);
                if (p[0] == FILM_BASE_R + d && p[1] == FILM_BASE_G + d && p[2] == FILM_BASE_B + d) {
                    p[0] = FILM_BASE_R;
                    p[1] = FILM_BASE_G;
                    p[2] = FILM_BASE_B;
                }
            }
            if (fwrite(pixels, 3, width, stdout) != width) return 0;
        }
    }
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 4) return 1;
    FILE *in = fopen(argv[1], "rb");
    if (!in || fseek(in, 0, SEEK_END) != 0) return 1;
    long bytes = ftell(in);
    if (bytes < 76 || fseek(in, 0, SEEK_SET) != 0) return 1;
    uint8_t *page = malloc((size_t)bytes);
    if (!page || fread(page, 1, (size_t)bytes, in) != (size_t)bytes) return 1;
    fclose(in);
    Film135 film = {0};
    int ok = gr_film_open(&film, atoi(argv[2]), atoi(argv[3]), page, (size_t)bytes, 1,
                          (FilmMemory){NULL, allocate, release}) && write_edges(&film);
    film135_destroy(&film);
    free(page);
    return ok ? 0 : 1;
}
