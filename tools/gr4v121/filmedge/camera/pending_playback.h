// SPDX-License-Identifier: GPL-2.0-only
#ifndef GR135_PENDING_PLAYBACK_H
#define GR135_PENDING_PLAYBACK_H
#include "pending_review.h"

typedef struct {
    uint32_t generation, requested, photo;
    void *command;
    uint32_t command_generation;
    /* Accessed by the Playback task, except for the exact media lookup request. */
    uint32_t worker, shown, index_request, matched_file;
    uint8_t matched_medium;
    struct { uint32_t photo, key; } files[3];
} Gr135PendingPlayback;

void gr135_playback_button(Gr135PendingPlayback *play, const Gr135ReviewCache *cache);
void gr135_playback_cancel(Gr135PendingPlayback *play);
unsigned gr135_playback_marker(Gr135PendingPlayback *play, const Gr135ReviewCache *cache);
void gr135_playback_bind(Gr135PendingPlayback *play, uint8_t *command);
void gr135_playback_tag_init(Gr135PendingPlayback *play, uint32_t args[2]);
void gr135_playback_begin_init(Gr135PendingPlayback *play, uint32_t media, uint32_t options);
void gr135_playback_begin_single(Gr135PendingPlayback *play, void *command);
void gr135_playback_end_job(Gr135PendingPlayback *play);
void gr135_playback_present(Gr135PendingPlayback *play, Gr135ReviewCache *cache);
void gr135_playback_file(Gr135PendingPlayback *play, const Gr135ReviewCache *cache, uint32_t photo,
                        unsigned medium, uint32_t file);
int gr135_playback_enable(Gr135PendingPlayback *play, Gr135ReviewCache *cache);
void gr135_playback_index(Gr135PendingPlayback *play, const Gr135ReviewCache *cache, void *manager,
                         unsigned medium, uint32_t index, void *reply);
int gr135_playback_matches(const Gr135PendingPlayback *play, const Gr135ReviewCache *cache, const void *photo);
#endif
