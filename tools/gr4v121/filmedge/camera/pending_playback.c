// SPDX-License-Identifier: GPL-2.0-only
#include "pending_playback.h"
#include "review_memory.h"
#include <stddef.h>

#define ROM(address, result, ...) ((result (*)(__VA_ARGS__))(uintptr_t)(address))
#define app ROM(0x53240cac, void *, void)
#define app_queue ROM(0x53240e20, const uint32_t *, void *)
#define app_post ROM(0x5325eb24, void, const void *, unsigned, uint32_t, void *)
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
#define display_manager ROM(0x539223ac, void **, void)
#define display_output ROM(0x53922584, unsigned, void *)
#define display_ready ROM(0x539228fc, int, void *, unsigned, unsigned, unsigned)
#define initialize_album ROM(0x536bc47c, void, void *, unsigned, unsigned)
#define load_single ROM(0x536c0658, void, void *, void *)
#define drop_single ROM(0x536c04ac, void, void *, void *)
#define enable_playback ROM(0x536c6680, int, void)
#define image_manager ROM(0x536c34fc, void *, void)
#define reset_images ROM(0x536c3800, void, void *)
#define media_manager ROM(0x537009ec, uint8_t *, void)
#define find_file ROM(0x53701108, int, void *, const void *, uint32_t *, uint32_t *)
#define select_index ROM(0x53701868, void, void *, unsigned, uint32_t, void *)
#define request_index ROM(0x536ebcb4, int, void *, uint32_t)
#define media_reply ROM(0x53700440, void, void *, unsigned, unsigned)

enum { STARTUP_MARKER = 0xa7, LOOK_UP_CAPTURE = UINT32_MAX - 1, EV_CALLBACK = 0x17d };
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

static int cancelled(const Gr135PendingPlayback *play, const Gr135ReviewCache *cache) {
    return play && play->worker && !wanted(play, cache, play->worker);
}

void gr135_playback_cancel(Gr135PendingPlayback *play) {
    __atomic_store_n(&play->requested, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&play->retry, 0, __ATOMIC_RELEASE);
}

static void on_preview(Gr135PendingPlayback *play, unsigned event, uint32_t generation);

void gr135_playback_button(Gr135PendingPlayback *play, Gr135ReviewCache *cache) {
    gr135_playback_cancel(play);
    uint32_t photo = gr135_review_latest(cache);
    if (!photo)
        return;
    const uint32_t *queue = app_queue(app());
    switch (queue ? *queue : 0) {
    case 0x08000000u:
    case 0x08000002u:
    case 0x08000003u:
    case 0x0800000du:
    case 0x08000010u:
    case 0x08000011u:
        break;
    default:
        return;
    }
    if (!++play->generation) ++play->generation;
    __atomic_store_n(&play->photo, photo, __ATOMIC_RELAXED);
    __atomic_store_n(&play->requested, play->generation, __ATOMIC_RELEASE);
    /* Show the cached frame now when the display accepts it; the UI timer retries otherwise. */
    on_preview(play, EV_CALLBACK, play->generation);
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

static uint32_t take_command(Gr135PendingPlayback *play, void *command) {
    if (command && __atomic_load_n(&play->command, __ATOMIC_ACQUIRE) == command) {
        uint32_t generation = __atomic_load_n(&play->command_generation, __ATOMIC_RELAXED);
        if (__atomic_compare_exchange_n(&play->command, &command, NULL, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            return generation;
    }
    return 0;
}

static int can_present(const uint8_t *screen) {
    void *display = display_manager()[1];
    return display_ready(display, display_output(display), screen[0], 3);
}

static int present(Gr135PendingPlayback *play, Gr135ReviewCache *cache, uint32_t generation,
                   Gr135ReviewSlot *lease, int waiting_index) {
    void *screen = screen_manager(playback());
    /* Native submit can wait for direct draw for half a second. Let the existing UI timer retry. */
    if (screen_work_owned(screen) || !can_present(screen))
        return 0;
    uint32_t size[2];
    screen_size(size, screen, 0);
    if (!size[0] || !size[1] || !screen_acquire(screen, 1))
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
    unsigned fit = size[0] != GR_REVIEW_WIDTH || size[1] != GR_REVIEW_HEIGHT;
    screen_copy(still_process(playback()), source, target, fit);
    if (can_present(screen) && wanted(play, cache, generation) == lease->shot && lease->shot == gr135_review_latest(cache) &&
        (waiting_index || lease->shot != __atomic_load_n(&play->written_photo, __ATOMIC_ACQUIRE)) &&
        screen_present(screen, 0, 0, 0))
        return 1;
    if (screen_work_owned(screen)) screen_release_work(screen);
    return 0;
}

static void try_preview(Gr135PendingPlayback *play, Gr135ReviewCache *cache, uint32_t generation, uint32_t photo,
                        int waiting_index) {
    if (!photo || __atomic_load_n(&play->shown, __ATOMIC_ACQUIRE) == generation)
        return;
    Gr135ReviewSlot *lease = gr135_review_take(cache, photo);
    if (!lease)
        return;
    if (present(play, cache, generation, lease, waiting_index))
        __atomic_store_n(&play->shown, generation, __ATOMIC_RELEASE);
    gr135_review_drop(cache, lease);
}

static int awaiting_file(const Gr135PendingPlayback *play, const Gr135ReviewCache *cache, uint32_t photo) {
    return photo && photo == gr135_review_latest(cache) &&
           photo != __atomic_load_n(&play->written_photo, __ATOMIC_ACQUIRE);
}

static void on_preview(Gr135PendingPlayback *play, unsigned event, uint32_t generation) {
    uint32_t photo = wanted(play, play->cache, generation);
    if (event == EV_CALLBACK && awaiting_file(play, play->cache, photo))
        try_preview(play, play->cache, generation, photo, 0);
}

void gr135_playback_init(Gr135PendingPlayback *play, Gr135ReviewCache *cache) {
    play->vtable = &play->on_preview;
    play->on_preview = on_preview;
    play->cache = cache;
}

/* Only the UI touches the LCD on this path. The encoder never waits for a display slot. */
void gr135_playback_ready(Gr135PendingPlayback *play, uint32_t shot) {
    uint32_t generation = requested(play);
    if (!generation || wanted(play, play->cache, generation) != shot ||
        __atomic_load_n(&play->shown, __ATOMIC_ACQUIRE) == generation)
        return;
    const volatile uint16_t *queue = (const volatile uint16_t *)app_queue(app());
    /* Leave space for native events. The single-picture timer also retries busy displays. */
    if (queue && queue[0x18 / 2] + 2 < queue[0x1a / 2])
        app_post((const void *)queue, EV_CALLBACK, generation, play);
}

void gr135_playback_initialize(Gr135PendingPlayback *play, Gr135ReviewCache *cache, void *controller,
                              uint32_t media, uint32_t options) {
    if (play) {
        uint32_t generation = (media >> 8) | ((options >> 8) << 24);
        uint32_t photo = wanted(play, cache, generation);
        if (photo && photo == gr135_review_latest(cache)) {
            play->media = media;
            play->options = options;
            __atomic_store_n(&play->deferred, generation, __ATOMIC_RELEASE);
            return;
        }
        __atomic_store_n(&play->deferred, 0, __ATOMIC_RELEASE);
    }
    initialize_album(controller, (uint8_t)media, (uint8_t)options);
}

void gr135_playback_resume_album(Gr135PendingPlayback *play, void *controller) {
    if (__atomic_exchange_n(&play->deferred, 0, __ATOMIC_ACQ_REL)) {
        const uint32_t *queue = app_queue(app());
        if (queue && (*queue >> 24) == 4)
            initialize_album(controller, play->media, play->options);
    }
}

void gr135_playback_single(Gr135PendingPlayback *play, Gr135ReviewCache *cache, void *controller, void *command) {
    if (!play) {
        load_single(controller, command);
        return;
    }
    uint32_t generation = take_command(play, command);
    uint32_t photo = wanted(play, cache, generation);
    if (generation && !photo) {
        drop_single(controller, command);
        return;
    }
    if (awaiting_file(play, cache, photo)) {
        try_preview(play, cache, generation, photo, 0);
        /* Drop this mailbox descriptor without sending the native failure reply. */
        drop_single(controller, command);
        if (wanted(play, cache, generation))
            __atomic_store_n(&play->retry, generation, __ATOMIC_RELEASE);
        return;
    }
    gr135_playback_resume_album(play, controller);
    __atomic_store_n(&play->worker, generation, __ATOMIC_RELEASE);
    load_single(controller, command);
    if (play->index_wait && wanted(play, cache, generation))
        __atomic_store_n(&play->retry, generation, __ATOMIC_RELEASE);
    play->index_wait = 0;
    play->matched_file = 0;
    __atomic_store_n(&play->worker, 0, __ATOMIC_RELEASE);
}

unsigned gr135_playback_tick(Gr135PendingPlayback *play, const Gr135ReviewCache *cache) {
    uint32_t generation = __atomic_load_n(&play->retry, __ATOMIC_ACQUIRE);
    uint32_t photo = wanted(play, cache, generation);
    if (!photo || (awaiting_file(play, cache, photo) &&
                   __atomic_load_n(&play->shown, __ATOMIC_ACQUIRE) == generation))
        return 0;
    if (!__atomic_compare_exchange_n(&play->retry, &generation, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        return 0;
    return wanted(play, cache, generation) ? STARTUP_MARKER : 0;
}

int gr135_playback_deferred(const Gr135PendingPlayback *play, const Gr135ReviewCache *cache) {
    uint32_t generation = requested(play), photo = wanted(play, cache, generation);
    return photo && (awaiting_file(play, cache, photo) ||
                     __atomic_load_n(&play->deferred, __ATOMIC_ACQUIRE) == generation ||
                     __atomic_load_n(&play->worker, __ATOMIC_ACQUIRE) == generation ||
                     __atomic_load_n(&play->retry, __ATOMIC_ACQUIRE) == generation);
}

void gr135_playback_close(Gr135PendingPlayback *play) {
    __atomic_store_n(&play->deferred, 0, __ATOMIC_RELEASE);
}

typedef struct {
    uint16_t directory, file;
    uint32_t medium;
} StoreFile;

void gr135_playback_file(Gr135PendingPlayback *play, const Gr135ReviewCache *cache, uint32_t photo,
                        const void *store_image) {
    const StoreFile *id = (const StoreFile *)((const uint8_t *)store_image + 0x488);
    unsigned medium = id->medium;
    if (!photo || photo != gr135_review_sequence(cache) || medium >= sizeof(play->files) / sizeof(play->files[0]) ||
        !id->directory || !id->file)
        return;
    __atomic_store_n(&play->files[medium].photo, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&play->files[medium].key, (uint32_t)id->directory << 16 | id->file, __ATOMIC_RELAXED);
    __atomic_store_n(&play->files[medium].store_image, store_image, __ATOMIC_RELAXED);
    __atomic_store_n(&play->files[medium].photo, photo, __ATOMIC_RELEASE);
}

static uint32_t file_for(const Gr135PendingPlayback *play, unsigned medium, uint32_t photo) {
    if (!photo || medium >= sizeof(play->files) / sizeof(play->files[0]) ||
        __atomic_load_n(&play->files[medium].photo, __ATOMIC_ACQUIRE) != photo)
        return 0;
    uint32_t key = __atomic_load_n(&play->files[medium].key, __ATOMIC_RELAXED);
    return __atomic_load_n(&play->files[medium].photo, __ATOMIC_ACQUIRE) == photo ? key : 0;
}

void gr135_playback_finish_file(Gr135PendingPlayback *play, Gr135ReviewCache *cache, const void *store_image,
                               unsigned written) {
    const StoreFile *id = (const StoreFile *)((const uint8_t *)store_image + 0x488);
    unsigned medium = id->medium;
    uint32_t photo = gr135_review_latest(cache);
    uint32_t key = (uint32_t)id->directory << 16 | id->file;
    if (!key || file_for(play, medium, photo) != key ||
        __atomic_load_n(&play->files[medium].store_image, __ATOMIC_RELAXED) != store_image)
        return;
    if (written) {
        __atomic_store_n(&play->written_photo, photo, __ATOMIC_RELEASE);
    } else {
        if (__atomic_compare_exchange_n(&play->files[medium].photo, &photo, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            gr135_review_retire(cache, photo);
    }
}

typedef struct { uint8_t medium, reserved; uint16_t directory, file; } FileKey;

static uint32_t dcf(const FileKey *key) {
    return (uint32_t)key->directory << 16 | key->file;
}

int gr135_playback_enable(Gr135PendingPlayback *play, Gr135ReviewCache *cache) {
    if (!play || !play->worker)
        return enable_playback();
    uint32_t photo = wanted(play, cache, play->worker);
    if (!photo || !enable_playback())
        return 0;
    /* Look up and select by DCF on the Media task, which owns the mutable album. */
    uint8_t *manager = media_manager();
    unsigned medium = manager[5];
    uint32_t key = file_for(play, medium, photo);
    if (wanted(play, cache, play->worker) != photo)
        return 0;
    if (!key)
        return photo != gr135_review_latest(cache) && __atomic_load_n(&play->shown, __ATOMIC_ACQUIRE) != play->worker;
    __atomic_store_n(&play->index_request, play->worker, __ATOMIC_RELEASE);
    int result = request_index(media_transport(playback()), LOOK_UP_CAPTURE);
    __atomic_store_n(&play->index_request, 0, __ATOMIC_RELEASE);
    const FileKey *current = (const FileKey *)(manager + 6);
    if (result || current->medium != medium || dcf(current) != key || wanted(play, cache, play->worker) != photo)
        return 0;
    /* The selector changes the album key. Discard the previous photo's cached layers before loading. */
    reset_images(image_manager());
    play->matched_medium = medium;
    play->matched_file = key;
    return 1;
}

int gr135_playback_retry_index(Gr135PendingPlayback *play, Gr135ReviewCache *cache) {
    uint32_t generation = play->worker, photo = wanted(play, cache, generation);
    if (!photo) return generation != 0;
    if (play->matched_file || photo != gr135_review_latest(cache) ||
        photo != __atomic_load_n(&play->written_photo, __ATOMIC_ACQUIRE))
        return 0;
    if (play->index_generation != generation) {
        play->index_generation = generation;
        play->index_retries = 0;
    }
    if (play->index_retries >= 10) return 0;
    ++play->index_retries;
    play->index_wait = 1;
    try_preview(play, cache, generation, photo, 1);
    return 1;
}

int gr135_playback_skip_followup(const Gr135PendingPlayback *play, const Gr135ReviewCache *cache) {
    return play->index_wait || cancelled(play, cache);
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
    if (cancelled(play, cache))
        return 0;
    if (!play->matched_file)
        return 1;
    if (!photo)
        return 0;
    const FileKey *key = (const FileKey *)((const uint8_t *)photo + 0xc);
    return key->medium == play->matched_medium && dcf(key) == play->matched_file;
}

int gr135_playback_commit(const Gr135PendingPlayback *play, Gr135ReviewCache *cache, void *screen,
                          unsigned layer, unsigned viewport, unsigned flags) {
    if (!cancelled(play, cache)) {
        int shown = screen_present(screen, layer, viewport, flags);
        if (shown && play && play->matched_file)
            gr135_review_retire(cache, wanted(play, cache, play->worker));
        return shown;
    }
    if (screen_work_owned(screen))
        screen_release_work(screen);
    return 0;
}
