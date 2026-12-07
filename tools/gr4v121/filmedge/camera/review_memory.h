// SPDX-License-Identifier: GPL-2.0-only
#ifndef GR135_REVIEW_MEMORY_H
#define GR135_REVIEW_MEMORY_H
#include <stdint.h>

/* GR IV HDF 1.21 Playback image memory. The backing is owned by the caller. */
typedef struct {
    void *backing;
    uint32_t bytes;
    uint16_t alignment, padding;
    uint32_t geometry[4];
    uint8_t layer, mode, ready, spare;
} Gr135PlaybackMemory;
#endif
