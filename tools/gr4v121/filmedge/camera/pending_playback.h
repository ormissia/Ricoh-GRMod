// SPDX-License-Identifier: GPL-2.0-only
#ifndef GR135_PENDING_PLAYBACK_H
#define GR135_PENDING_PLAYBACK_H
#include "pending_review.h"

typedef struct {
    uint32_t generation, requested, photo;
    void *command;
    uint32_t command_generation;
    /* The UI reads worker/shown atomically and Media consumes index_request. */
    uint32_t worker, shown, index_request, matched_file;
    uint8_t matched_medium;
    struct { uint32_t photo, key; const void *store_image; } files[3];
    uint32_t written_photo, retry, deferred, index_generation;
    uint8_t media, options, index_retries, index_wait;
    uint32_t preview_retry;
} Gr135PendingPlayback;

void gr135_playback_button(Gr135PendingPlayback *play, const Gr135ReviewCache *cache);
void gr135_playback_cancel(Gr135PendingPlayback *play);
unsigned gr135_playback_marker(Gr135PendingPlayback *play, const Gr135ReviewCache *cache);
void gr135_playback_bind(Gr135PendingPlayback *play, uint8_t *command);
void gr135_playback_tag_init(Gr135PendingPlayback *play, uint32_t args[2]);
void gr135_playback_initialize(Gr135PendingPlayback *play, Gr135ReviewCache *cache, void *controller,
                              uint32_t media, uint32_t options);
void gr135_playback_single(Gr135PendingPlayback *play, Gr135ReviewCache *cache, void *controller, void *command);
unsigned gr135_playback_tick(Gr135PendingPlayback *play, const Gr135ReviewCache *cache);
int gr135_playback_deferred(const Gr135PendingPlayback *play, const Gr135ReviewCache *cache);
void gr135_playback_resume_album(Gr135PendingPlayback *play, void *controller);
void gr135_playback_close(Gr135PendingPlayback *play);
void gr135_playback_file(Gr135PendingPlayback *play, const Gr135ReviewCache *cache, uint32_t photo,
                        const void *store_image);
void gr135_playback_finish_file(Gr135PendingPlayback *play, Gr135ReviewCache *cache, const void *store_image,
                               unsigned written);
int gr135_playback_enable(Gr135PendingPlayback *play, Gr135ReviewCache *cache);
int gr135_playback_retry_index(Gr135PendingPlayback *play, Gr135ReviewCache *cache);
int gr135_playback_skip_followup(const Gr135PendingPlayback *play, const Gr135ReviewCache *cache);
void gr135_playback_index(Gr135PendingPlayback *play, const Gr135ReviewCache *cache, void *manager,
                         unsigned medium, uint32_t index, void *reply);
int gr135_playback_matches(const Gr135PendingPlayback *play, const Gr135ReviewCache *cache, const void *photo);
int gr135_playback_commit(const Gr135PendingPlayback *play, Gr135ReviewCache *cache, void *screen,
                          unsigned layer, unsigned viewport, unsigned flags);
#endif
