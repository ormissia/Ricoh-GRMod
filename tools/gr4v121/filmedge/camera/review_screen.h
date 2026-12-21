// SPDX-License-Identifier: GPL-2.0-only
#ifndef GR135_REVIEW_SCREEN_H
#define GR135_REVIEW_SCREEN_H
#include "review_first.h"

/* The four little-endian 16-bit values after this IFD1 JPEG comment prefix
   are the source width and height followed by the framed width and height. */
#define GR135_REVIEW_COMMENT "\xff\xfe\x00\x14" "GR135SCR/1"

void gr135_review_screen(void *reader, Gr135FirstFrame *probe);
#endif
