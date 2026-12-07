// SPDX-License-Identifier: GPL-2.0-only
#include "pending_playback.h"
#include "review_memory.h"
#include <stddef.h>

#define ROM(address, result, ...) ((result (*)(__VA_ARGS__))(uintptr_t)(address))
#define app ROM(0x53240cac, void *, void)
#define app_queue ROM(0x53240e20, const uint32_t *, void *)
#define playback ROM(0x536ba5e8, void *, void)
#define screen_manager ROM(0x536ba770, void *, void *)
#define still_process ROM(0x536ba8b0, void *, void *)
#define media_transport ROM(0x536ba860, void *, void *)
#define screen_size ROM(0x536c28b0, void, uint32_t *, void *, unsigned)
#define screen_acquire ROM(0x536c29f8, int, void *, unsigned)
#define screen_work_owned ROM(0x536c2b04, int, void *)
#define screen_release_work ROM(0x536c2b14, int, void *)
#define describe_source ROM(0x536bbc30, void, const Gr135PlaybackMemory *, void *)
#define describe_target ROM(0x536c2cc8, void, void *, void *, unsigned)
#define screen_copy ROM(0x536e2ac8, void, void *, const void *, void *, unsigned)
#define screen_present ROM(0x536c33a4, int, void *, unsigned, unsigned, unsigned)
#define delay ROM(0x5390a920, int, unsigned)
#define enable_playback ROM(0x536c6680, int, void)
#define image_manager ROM(0x536c34fc, void *, void)
#define reset_images ROM(0x536c3800, void, void *)
#define media_manager ROM(0x537009ec, uint8_t *, void)
#define find_file ROM(0x53701108, int, void *, const void *, uint32_t *, uint32_t *)
#define select_index ROM(0x53701868, void, void *, unsigned, uint32_t, void *)
#define request_index ROM(0x536ebcb4, int, void *, uint32_t)
#define media_reply ROM(0x53700440, void, void *, unsigned, unsigned)

enum { STARTUP_MARKER = 0xa7, LOOK_UP_CAPTURE = UINT32_MAX - 1 };
_Static_assert(sizeof(Gr135PlaybackMemory) == 32, "single playback image memory");

static uint32_t requested(const Gr135PendingPlayback *play) {
    return __atomic_load_n(&play->requested, __ATOMIC_ACQUIRE);
}

static uint32_t wanted(const Gr135PendingPlayback *play, const Gr135ReviewCache *cache, uint32_t generation) {
    if (!generation || requested(play) != generation)
        return 0;
    uint32_t photo = __atomic_load_n(&play->photo, __ATOMIC_RELAXED);
    return photo == gr135_review_sequence(cache) && requested(play) == generation ? photo : 0;
}

void gr135_playback_cancel(Gr135PendingPlayback *play) {
    __atomic_store_n(&play->requested, 0, __ATOMIC_RELEASE);
}

void gr135_playback_button(Gr135PendingPlayback *play, const Gr135ReviewCache *cache) {
    gr135_playback_cancel(play);
    uint32_t photo = gr135_review_latest(cache);
    if (!photo)
        return;
    const uint32_t *queue = app_queue(app());
    if (!queue || (*queue != 0x08000000u && *queue != 0x0800000du))
        return;
    if (!++play->generation) ++play->generation;
    __atomic_store_n(&play->photo, photo, __ATOMIC_RELAXED);
    __atomic_store_n(&play->requested, play->generation, __ATOMIC_RELEASE);
}

unsigned gr135_playback_marker(Gr135PendingPlayback *play, const Gr135ReviewCache *cache) {
    return wanted(play, cache, requested(play)) ? STARTUP_MARKER : 0;
}

void gr135_playback_bind(Gr135PendingPlayback *play, uint8_t *command) {
    if (command[0xf] != STARTUP_MARKER)
        return;
    command[0xf] = 0;
    __atomic_store_n(&play->command, NULL, __ATOMIC_RELEASE);
    __atomic_store_n(&play->command_generation, requested(play), __ATOMIC_RELAXED);
    __atomic_store_n(&play->command, command, __ATOMIC_RELEASE);
}

void gr135_playback_tag_init(Gr135PendingPlayback *play, uint32_t args[2]) {
    uint32_t generation = requested(play);
    if (generation) {
        args[0] = (generation << 8) | (args[0] & 255);
        args[1] = ((generation >> 24) << 8) | (args[1] & 255);
    }
}

void gr135_playback_begin_init(Gr135PendingPlayback *play, uint32_t media, uint32_t options) {
    play->worker = (media >> 8) | ((options >> 8) << 24);
}

void gr135_playback_begin_single(Gr135PendingPlayback *play, void *command) {
    play->worker = 0;
    if (__atomic_load_n(&play->command, __ATOMIC_ACQUIRE) == command) {
        uint32_t generation = __atomic_load_n(&play->command_generation, __ATOMIC_RELAXED);
        if (__atomic_compare_exchange_n(&play->command, &command, NULL, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            play->worker = generation;
    }
}

void gr135_playback_end_job(Gr135PendingPlayback *play) {
    play->worker = 0;
    play->matched_file = 0;
}

static int present(Gr135PendingPlayback *play, Gr135ReviewCache *cache, Gr135ReviewSlot *lease) {
    void *screen = screen_manager(playback());
    uint32_t size[2];
    screen_size(size, screen, 0);
    if (size[0] != GR_REVIEW_WIDTH || size[1] != GR_REVIEW_HEIGHT || !screen_acquire(screen, 1))
        return 0;
    Gr135PlaybackMemory image = { .backing = lease->pixels, .bytes = GR_REVIEW_BYTES, .alignment = 16,
                                  .geometry = { GR_REVIEW_WIDTH, GR_REVIEW_HEIGHT, GR_REVIEW_WIDTH, GR_REVIEW_HEIGHT },
                                  .mode = 4 };
    uint32_t source[8] = {1}, target[8] = {0};
    describe_source(&image, source);
    describe_target(target, screen, 0);
    if (!target[1] || !target[2] || ((target[0] & 255) != 1 && (target[0] & 255) != 2)) {
        screen_release_work(screen);
        return 0;
    }
    screen_copy(still_process(playback()), source, target, 0);
    if (wanted(play, cache, play->worker) == lease->shot && lease->shot == gr135_review_latest(cache) &&
        screen_present(screen, 0, 0, 0))
        return 1;
    if (screen_work_owned(screen)) screen_release_work(screen);
    return 0;
}

void gr135_playback_present(Gr135PendingPlayback *play, Gr135ReviewCache *cache) {
    uint32_t photo = wanted(play, cache, play->worker);
    if (!photo || play->shown == play->worker)
        return;
    /* A Play press can race composition. Only wait for the capture named by that press. */
    for (unsigned i = 0; i <= 250; ++i) {
        if (wanted(play, cache, play->worker) != photo || photo != gr135_review_latest(cache))
            return;
        Gr135ReviewSlot *lease = gr135_review_take(cache, photo);
        if (lease) {
            if (present(play, cache, lease)) play->shown = play->worker;
            gr135_review_drop(cache, lease);
            return;
        }
        if (!delay(10))
            return;
    }
}

void gr135_playback_file(Gr135PendingPlayback *play, const Gr135ReviewCache *cache, uint32_t photo,
                        unsigned medium, uint32_t file) {
    if (!photo || photo != gr135_review_sequence(cache) || medium >= sizeof(play->files) / sizeof(play->files[0]))
        return;
    __atomic_store_n(&play->files[medium].photo, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&play->files[medium].key, file, __ATOMIC_RELAXED);
    __atomic_store_n(&play->files[medium].photo, photo, __ATOMIC_RELEASE);
}

static uint32_t file_for(const Gr135PendingPlayback *play, unsigned medium, uint32_t photo) {
    if (!photo || medium >= sizeof(play->files) / sizeof(play->files[0]) ||
        __atomic_load_n(&play->files[medium].photo, __ATOMIC_ACQUIRE) != photo)
        return 0;
    uint32_t key = __atomic_load_n(&play->files[medium].key, __ATOMIC_RELAXED);
    return __atomic_load_n(&play->files[medium].photo, __ATOMIC_ACQUIRE) == photo ? key : 0;
}

typedef struct { uint8_t medium, reserved; uint16_t directory, file; } FileKey;

static uint32_t dcf(const FileKey *key) {
    return (uint32_t)key->directory << 16 | key->file;
}

int gr135_playback_enable(Gr135PendingPlayback *play, Gr135ReviewCache *cache) {
    if (!play || !play->worker)
        return enable_playback();
    uint32_t photo = wanted(play, cache, play->worker);
    if (!photo)
        return 0;
    gr135_playback_present(play, cache);
    if (wanted(play, cache, play->worker) != photo)
        return 0;
    int enabled = enable_playback();
    /* Look up and select by DCF on the Media task, which owns the mutable album. */
    uint8_t *manager = media_manager();
    unsigned medium = manager[5];
    for (unsigned i = 0; i <= 60; ++i) {
        if (wanted(play, cache, play->worker) != photo)
            return 0;
        uint32_t key = file_for(play, medium, photo);
        if (key) {
            __atomic_store_n(&play->index_request, play->worker, __ATOMIC_RELEASE);
            int result = request_index(media_transport(playback()), LOOK_UP_CAPTURE);
            __atomic_store_n(&play->index_request, 0, __ATOMIC_RELEASE);
            const FileKey *current = (const FileKey *)(manager + 6);
            if (!result && current->medium == medium && dcf(current) == key &&
                wanted(play, cache, play->worker) == photo) {
                /* The selector changes the album key. Discard the previous photo's
                   cached metadata and compressed layers before the native load. */
                reset_images(image_manager());
                play->matched_medium = medium;
                play->matched_file = key;
                return 1;
            }
        } else if (photo != gr135_review_latest(cache)) {
            return play->shown != play->worker && enabled;
        }
        if (!delay(50))
            break;
    }
    /* Let the regular controller retry while this photo's file is still pending. */
    return 0;
}

void gr135_playback_index(Gr135PendingPlayback *play, const Gr135ReviewCache *cache, void *manager,
                         unsigned medium, uint32_t index, void *reply) {
    if (index != LOOK_UP_CAPTURE) {
        select_index(manager, medium, index, reply);
        return;
    }
    uint32_t generation = play ? __atomic_load_n(&play->index_request, __ATOMIC_ACQUIRE) : 0;
    if (!generation) {
        media_reply(reply, 1, 0);
        return;
    }
    uint32_t photo = wanted(play, cache, generation);
    uint32_t key = file_for(play, medium, photo), total;
    FileKey exact = { medium, 0, key >> 16, key };
    if (key && exact.directory && exact.file && find_file(manager, &exact, &index, &total) && index < total &&
        wanted(play, cache, generation) == photo) {
        select_index(manager, medium, index, reply);
        return;
    }
    media_reply(reply, 1, 0);
}

int gr135_playback_matches(const Gr135PendingPlayback *play, const Gr135ReviewCache *cache, const void *photo) {
    if (play->worker && !wanted(play, cache, play->worker))
        return 0;
    if (!play->matched_file)
        return 1;
    if (!photo)
        return 0;
    const FileKey *key = (const FileKey *)((const uint8_t *)photo + 0xc);
    return key->medium == play->matched_medium && dcf(key) == play->matched_file;
}
