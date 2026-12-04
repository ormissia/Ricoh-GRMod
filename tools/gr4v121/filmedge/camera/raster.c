// SPDX-License-Identifier: GPL-2.0-only
#include <ft2build.h>
#include FT_OUTLINE_H

/* The embedded image has no loader to relocate FreeType's callback tables.
   Materialize each function address relative to the current PC, on the stack. */
static inline __attribute__((always_inline)) FT_Error
decompose_gray(FT_Outline *outline, const FT_Outline_Funcs *funcs, void *user) {
    volatile FT_Outline_Funcs local;
    local.move_to = funcs->move_to;
    local.line_to = funcs->line_to;
    local.conic_to = funcs->conic_to;
    local.cubic_to = funcs->cubic_to;
    local.shift = funcs->shift;
    local.delta = funcs->delta;
    return FT_Outline_Decompose(outline, (const FT_Outline_Funcs *)&local, user);
}

#define FT_Outline_Decompose decompose_gray
#include "ftgrays.c"
#undef FT_Outline_Decompose

#include "../film135.h"
#include <string.h>

typedef struct {
    struct FT_MemoryRec_ ft;
    FilmMemory mem;
    FT_Raster engine;
    void *cells;
    size_t capacity;
    int drawing;
} Raster;

static void *alloc(FT_Memory ft, long len) {
    Raster *r = ft->user;
    size_t size = (size_t)len;
    if (!r->drawing)
        return r->mem.alloc(r->mem.user, size);
    /* Reuse the largest FreeType cell array across all strips in this shot. */
    if (size > r->capacity) {
        void *p = r->mem.alloc(r->mem.user, size);
        if (!p)
            return NULL;
        if (r->cells)
            r->mem.release(r->mem.user, r->cells);
        r->cells = p;
        r->capacity = size;
    }
    return r->cells;
}
static void release(FT_Memory ft, void *p) {
    Raster *r = ft->user;
    if (p != r->cells)
        r->mem.release(r->mem.user, p);
}

int film_raster_open(void **result, FilmMemory memory) {
    Raster *r = memory.alloc(memory.user, sizeof(*r));
    if (!r)
        return 0;
    memset(r, 0, sizeof(*r));
    r->mem = memory;
    r->ft.user = r;
    r->ft.alloc = alloc;
    r->ft.free = release;
    if (ft_grays_raster.raster_new(&r->ft, &r->engine)) {
        memory.release(memory.user, r);
        return 0;
    }
    *result = r;
    return 1;
}
int film_raster_paint(void *raster, FT_Outline *outline, FT_Raster_Params *params) {
    Raster *r = raster;
    params->source = outline;
    r->drawing = 1;
    FT_BBox bounds, original = params->clip_box;
    FT_Outline_Get_CBox(outline, &bounds);
    FT_Pos first = bounds.xMin >> 6, last = (bounds.xMax + 63) >> 6;
    if (first < original.xMin)
        first = original.xMin;
    if (last > original.xMax)
        last = original.xMax;
    /* The raster allocates cells in proportion to clip width. Rendering each
       span once in a 512-pixel window bounds that allocation on wide frames. */
    int ok = 1;
    for (FT_Pos x = first; ok && x < last; x += 512) {
        params->clip_box.xMin = x;
        params->clip_box.xMax = x + 512 < last ? x + 512 : last;
        ok = !ft_grays_raster.raster_render(r->engine, params);
    }
    params->clip_box = original;
    r->drawing = 0;
    return ok;
}
void film_raster_close(void *raster) {
    Raster *r = raster;
    ft_grays_raster.raster_done(r->engine);
    if (r->cells)
        r->mem.release(r->mem.user, r->cells);
    r->mem.release(r->mem.user, r);
}
