// SPDX-License-Identifier: GPL-2.0-only
#include "capture_owner.h"
#include "pending_playback.h"
#include "review_first.h"
#include "review_screen.h"
#include <string.h>

/* Reuse the existing HDR writer when the camera's gain-map switch is enabled. */
#define HDR_FILM_CANVAS 1
#include "../../hdrgain/hdrgain.c"

typedef struct {
    struct ctx hdr;
    Gr135Bytes stocks[2];
    uint32_t (*selection)(void);
    const volatile uint8_t *hdr_switch, *current;
    void *(*app)(void);
    void *(*spec_model)(void *);
    uint32_t (*model_number)(void *);
    const volatile uint32_t *frame_look;
    uint32_t hlg_style;
    void *(*image_pool)(void);
    void *(*image_alloc)(void *, uint32_t, uint32_t);
    void (*image_free)(void *, void *);
    uintptr_t (*ordinary_execute)(void *, const Gr135JpegArgs *);
    Gr135NativeBudget budget;
    uint32_t *(*counters)(void);
    GrExposureTables exposure;
} Gr135CaptureContext;

typedef struct {
    void *volatile gain;
    Gr135Bridge bridge;
    Gr135FirstFrame first_frame;
    Gr135PendingPlayback playback;
    GrLiveFilmCache live_film;
} Gr135ProductionState;

/* The single-playback adapters save the four argument registers, then the first stack argument. */
typedef struct {
    void *self, *second;
    uintptr_t third, fourth;
    void *fifth;
} ReviewCall;

typedef struct {
    Gr135ProductionState *state;
    const Gr135CaptureContext *context;
    Gr135CaptureOwner *capture;
} Gr135LayoutOwner;

enum {
    OP_CAPTURE = 4,
    OP_BUDGET = 20,
    OP_MAXIMUM = 21,
    OP_TARGET = 22,
    OP_STORE = 23,
    OP_RELEASE = 24,
    OP_FAILED_CAPTURE = 25,
    OP_REVIEW_SCREEN = 26,
    OP_REVIEW_FRAME = 27,
    OP_REVIEW_TRANSFER = 28,
    OP_REVIEW_FILE_LAYER = 29,
    OP_PLAY_PRESS = 30,
    OP_PLAY_MARK = 31,
    OP_PLAY_BIND = 32,
    OP_PLAY_TAG_INIT = 33,
    OP_PLAY_INITIALIZE = 34,
    OP_PLAY_SINGLE = 35,
    OP_PLAY_TICK = 36,
    OP_PLAY_ENABLE = 37,
    OP_PLAY_DEFERRED = 38,
    OP_PLAY_CANCEL = 39,
    OP_PLAY_FILE = 40,
    OP_PLAY_INDEX = 41,
    OP_PLAY_COMMIT = 42,
    OP_LIVE_BORDER = 43,
    OP_LIVE_FIT = 44,
    OP_PLAY_FILE_WRITTEN = 45,
    OP_PLAY_CLOSE = 46,
    OP_PLAY_RESUME_ALBUM = 47,
    OP_PLAY_RETRY_INDEX = 48,
    OP_PLAY_SKIP_FOLLOWUP = 49,
    OP_LIVE_GATE_INSET = 50,
    OP_SUBMIT = 51,
};

_Static_assert(offsetof(Gr135CaptureContext, stocks) == sizeof(struct ctx), "HDR context prefix");
_Static_assert(offsetof(Gr135CaptureContext, budget) == sizeof(struct ctx) + 16 * 4, "capture producer methods");

static Gr135ProductionState *production_state(const Gr135CaptureContext *k, int create) {
    void *observed = __atomic_load_n(k->hdr.state, __ATOMIC_ACQUIRE);
    if (observed || !create)
        return observed;
    Gr135ProductionState *fresh = k->hdr.alloc(sizeof(*fresh));
    if (!fresh)
        return NULL;
    memset(fresh, 0, sizeof(*fresh));
    gr135_playback_init(&fresh->playback, &fresh->bridge.review);
    if (__atomic_compare_exchange_n(k->hdr.state, &observed, fresh, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return fresh;
    k->hdr.free(fresh);
    return observed;
}

static int supports_border(const Gr135CaptureContext *k) {
    return k->model_number(k->spec_model(k->app())) == 1;
}

static unsigned selected_border(const Gr135CaptureContext *k) {
    unsigned menu = k->selection();
    if (!menu || k->current[0x46f] || k->current[0x47a] ||
        !supports_border(k))
        return 0;
    if (k->frame_look) {
        unsigned look = *k->frame_look;
        if ((look & 0x10000) && (look & 255) == k->hlg_style)
            return 0;
    }
    return menu;
}

static void *raster_alloc(void *user, size_t bytes) {
    const Gr135CaptureContext *k = user;
    return k->hdr.alloc(bytes);
}

static void raster_free(void *user, void *data) {
    const Gr135CaptureContext *k = user;
    k->hdr.free(data);
}

static int restore_layout(void *context, void *recipe, const void *shot, const uint8_t *base) {
    Gr135LayoutOwner *owner = context;
    return gr135_capture_restore(&owner->state->bridge, &owner->context->budget, recipe, shot, base);
}

static int preview_ready(void *context, const GrFrame422 *screen, FilmRect active) {
    Gr135LayoutOwner *owner = context;
    const Gr135CaptureContext *k = owner->context;
    uint32_t shot = owner->capture->review_shot;
    if (!gr135_review_publish(&owner->state->bridge.review, shot, screen, active, owner->capture->plan.orientation,
                              k->image_pool(), k->image_alloc, k->image_free))
        return 0;
    gr135_playback_ready(&owner->state->playback, shot);
    return 1;
}

static uintptr_t capture(const Gr135CaptureContext *k, Gr135ProductionState *state, void *encoder,
                         const Gr135JpegArgs *args) {
    Gr135Bridge *bridge = state ? &state->bridge : NULL;
    Gr135CaptureOwner *owner = bridge ? gr135_capture_owner(bridge, args->config) : NULL;
    if (!owner)
        return k->ordinary_execute(encoder, args);
    if (owner->plan.gr_style) {
        owner->plan.exposure = gr135_capture_exposure(owner->plan.shot, &k->exposure);
    } else if (!owner->plan.frame) {
        uint32_t *counters = k->counters();
        if (counters) {
            owner->pending_counter = counters + owner->plan.medium;
            owner->exposure = __atomic_fetch_add(owner->pending_counter, 1u, __ATOMIC_RELAXED);
            owner->plan.frame = 1 + owner->exposure % (owner->plan.medium ? 99u : 36u);
        }
    }
    Gr135LayoutOwner layout = {state, k, owner};
    Gr135CaptureServices services = {
        .image_pool = k->image_pool,
        .allocate = k->image_alloc,
        .release = k->image_free,
        .sync = k->hdr.flush,
        .raster_memory = {(void *)k, raster_alloc, raster_free},
        .restore_original_layout = restore_layout,
        .preview_ready = owner->review_shot == gr135_review_latest(&bridge->review) ? preview_ready : NULL,
        .execute = k->ordinary_execute,
        .restore_context = &layout,
    };
    uintptr_t result = gr135_capture_encode(&services, &owner->plan, encoder, args, &owner->encoded);
    if (__atomic_load_n(&owner->encoded.state, __ATOMIC_ACQUIRE) == GR135_FRAMED) {
        owner->pending_counter = NULL;
    } else {
        gr135_review_retire(&bridge->review, owner->review_shot);
    }
    return result;
}

__attribute__((section(".text.film_entry"))) uint32_t gr135_writer(const Gr135CaptureContext *k, uint32_t op,
                                                                   uintptr_t a, uintptr_t b, uintptr_t c) {
    if (op == OP_LIVE_BORDER) {
        const GrLiveBorder *live = (const GrLiveBorder *)a;
        Gr135ProductionState *state = live->selection < GR_BORDER_SELECTION ? production_state(k, 1) : NULL;
        FilmMemory memory = {(void *)k, raster_alloc, raster_free};
        gr135_draw_live(live, k->stocks[live->selection & 1], &k->exposure, state ? &state->live_film : NULL, memory);
        return 0;
    }
    if (op == OP_LIVE_FIT) {
        const GrLiveRequest *request = (const GrLiveRequest *)a;
        return supports_border(k) && gr135_fit_live(request, k->stocks[request->selection & 1]);
    }
    if (op == OP_LIVE_GATE_INSET) {
        const GrLiveFit *fit = (const GrLiveFit *)a;
        return gr_film_gate_inset((fit->request & GR_FILM_GATE_MASK) >> GR_FILM_GATE_SHIFT,
                                  fit->aperture.width, fit->aperture.height, b);
    }
    if (op == OP_REVIEW_SCREEN) {
        Gr135ProductionState *state = production_state(k, 0);
        gr135_review_screen((void *)a, state ? &state->first_frame : NULL);
        return 0;
    }
    if (op == OP_FAILED_CAPTURE)
        return gr135_capture_failed_batch((const void *)a);
    if (op == OP_BUDGET) {
        unsigned menu = selected_border(k);
        unsigned selection = menu & ~GR_FILM_GATE_MASK;
        Gr135ProductionState *state = production_state(k, selection != 0);
        if (!state)
            return k->budget.ordinary_total((void *)a);
        Gr135Bytes bank = selection < GR_BORDER_SELECTION ? k->stocks[selection & 1] : (Gr135Bytes){0};
        return gr135_capture_budget(&state->bridge, &k->budget, (void *)a, menu, bank);
    }
    Gr135ProductionState *state =
        production_state(k, op == OP_REVIEW_FRAME || op == OP_POST || op == OP_RAW ||
                              (op == OP_COUNT && (k->hdr.flags & FLAG_DIAG)));
    Gr135Bridge *bridge = state ? &state->bridge : NULL;
    Gr135PendingPlayback *play = state ? &state->playback : NULL;
    Gr135ReviewCache *cache = state ? &state->bridge.review : NULL;
    const ReviewCall *review = (const ReviewCall *)a;
    struct frame_area area;
    switch (op) {
    case OP_CAPTURE:
        return capture(k, state, (void *)a, (const Gr135JpegArgs *)b);
    case OP_SUBMIT: {
        Gr135Submission *pending = gr135_capture_submission(bridge, (const Gr135JpegConfig *)a);
        if (pending)
            gr135_capture_prepare(pending, (Gr135JpegPicture **)b);
        return 0;
    }
    case OP_MAXIMUM:
        return bridge ? gr135_capture_maximum(bridge, &k->budget, (void *)a, (const void *)b, (void *)c)
                      : k->budget.ordinary_maximum((void *)a, (const void *)b);
    case OP_TARGET:
        return bridge ? gr135_capture_target(bridge, &k->budget, (void *)a, (const void *)b, (void *)c)
                      : k->budget.ordinary_target((void *)a, (const void *)b);
    case OP_STORE:
        return bridge ? gr135_capture_store(bridge, (const void *)a, b, (Gr135StoreImage *)c) : 0;
    case OP_RELEASE:
        if (bridge)
            gr135_capture_release(bridge, (const void *)a);
        op = OP_RAW_RELEASE;
        break;
    case OP_REVIEW_FRAME: {
        if (play && !gr135_playback_matches(play, cache, (const void *)review->third))
            return 2;
        int result = gr135_review_frame(state ? &state->first_frame : NULL, review->self, review->second,
                                        (void *)review->third, review->fourth, review->fifth);
        return play && !gr135_playback_matches(play, cache, (const void *)review->third) ? 2 : result;
    }
    case OP_REVIEW_TRANSFER:
        return gr135_review_transfer(state ? &state->first_frame : NULL, review->self, review->second,
                                     (void *)review->third);
    case OP_REVIEW_FILE_LAYER:
        return gr135_review_file_layer(state ? &state->first_frame : NULL, review->self, review->second,
                                       review->third, (void *)review->fourth, review->fifth);
    case OP_PLAY_PRESS:
        if (play) gr135_playback_button(play, cache);
        return 0;
    case OP_PLAY_MARK:
        return play ? gr135_playback_marker(play, cache) : 0;
    case OP_PLAY_BIND:
        if (play) gr135_playback_bind(play, (uint8_t *)a);
        return 0;
    case OP_PLAY_TAG_INIT:
        if (play) gr135_playback_tag_init(play, (uint32_t *)a);
        return 0;
    case OP_PLAY_INITIALIZE:
        gr135_playback_initialize(play, cache, (void *)a, b, c);
        return 0;
    case OP_PLAY_SINGLE:
        gr135_playback_single(play, cache, (void *)a, (void *)b);
        return 0;
    case OP_PLAY_TICK:
        return play ? gr135_playback_tick(play, cache) : 0;
    case OP_PLAY_ENABLE:
        return gr135_playback_enable(play, cache);
    case OP_PLAY_DEFERRED:
        return play && gr135_playback_deferred(play, cache);
    case OP_PLAY_CANCEL:
        if (play) gr135_playback_cancel(play);
        return 0;
    case OP_PLAY_FILE:
        if (play) gr135_playback_file(play, cache, gr135_capture_review_shot(bridge, (const void *)a), (const void *)b);
        return 0;
    case OP_PLAY_FILE_WRITTEN:
        if (play && a) gr135_playback_finish_file(play, cache, (const void *)a, b);
        return 0;
    case OP_PLAY_CLOSE:
        if (play) gr135_playback_close(play);
        return 0;
    case OP_PLAY_RESUME_ALBUM:
        if (play) gr135_playback_resume_album(play, (void *)a);
        return 0;
    case OP_PLAY_RETRY_INDEX:
        return play && gr135_playback_retry_index(play, cache);
    case OP_PLAY_SKIP_FOLLOWUP:
        return play && gr135_playback_skip_followup(play, cache);
    case OP_PLAY_INDEX:
        gr135_playback_index(play, cache, review->self, (uintptr_t)review->second, review->third,
                             (void *)review->fourth);
        return 0;
    case OP_PLAY_COMMIT:
        return gr135_playback_commit(play, cache, review->self, (uintptr_t)review->second, review->third,
                                      review->fourth);
    case OP_POST: {
        Gr135Submission *pending = gr135_capture_submission(bridge, (const Gr135JpegConfig *)a);
        b = 0;
        if (pending && pending->pool) {
            FilmRect photo = pending->plan->photo, art = pending->plan->artwork;
            area = (struct frame_area){photo.x, photo.y, photo.width, photo.height,
                                       art.x, art.y, art.width, art.height, pending->plan->gate};
            b = (uintptr_t)&area;
        }
        break;
    }
    }
    if (!state || !k->hdr_switch) return op == OP_COUNT ? 2 : 0;
    struct ctx gain = k->hdr;
    gain.state = &state->gain;
    return hdrgain(&gain, op, a, b);
}
