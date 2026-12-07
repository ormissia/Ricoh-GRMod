// SPDX-License-Identifier: GPL-2.0-only
#ifndef GR135_REVIEW_FIRST_H
#define GR135_REVIEW_FIRST_H
#include <stdint.h>

typedef struct {
    void *job, *photo, *requested_preview, *screen_photo, *screen_memory;
    void *probe_open;
    uint32_t file;
    uint8_t medium, preview_layer, main_complete;
} Gr135FirstFrame;

int gr135_review_frame(Gr135FirstFrame *, void *job, void *view, void *photo, uint32_t layer, void *target);
int gr135_review_transfer(Gr135FirstFrame *, void *job, void *photo, void *compressed);
int gr135_review_file_layer(Gr135FirstFrame *, void *still, void *open, uint32_t layer, void *photo,
                            void *compressed);
#endif
