// SPDX-License-Identifier: GPL-2.0-only
#ifndef GR135_CAPTURE_INPUT_H
#define GR135_CAPTURE_INPUT_H
#include "frame422.h"
#include "gr_border.h"
#include "live_preview.h"
#include <stdint.h>

typedef struct {
    uint8_t format, pad[3];
    uint8_t *y, *cbcr, *cr;
    uint16_t width, height, stride, full_height, x, y_origin;
    uint8_t tail[4];
} Gr135JpegPicture;

typedef struct {
    uint8_t *data;
    uint32_t target, capacity, actual;
    uint8_t encoder_options[8];
} Gr135JpegOutput;

/* Only through the last word read by ordinary 1.21 JpegEncodeMacroProcess::Execute. */
typedef struct {
    uint8_t prefix[0x30];
    void *image_geometry, *shot, *process_settings;
    Gr135JpegPicture *pictures[4];
    Gr135JpegOutput *outputs[4];
} Gr135JpegConfig;
typedef struct {
    uintptr_t prefix[2];
    Gr135JpegConfig *config;
} Gr135JpegArgs;

typedef struct {
    const uint8_t *data;
    size_t bytes;
} Gr135Bytes;

typedef struct {
    const uint8_t *data;
    uint32_t fields[3], bytes;
} Gr135JpegWorkspace;

/* The recipe snapshots the border and its stored geometry before sizing its JPEG allocation. */
typedef struct {
    const void *shot;
    uint16_t width, height, source_width, source_height;
    uint32_t target, capacity, original_target, original_capacity;
    const uint8_t *jpeg_base;
    uint32_t jpeg_bytes, original_required;
    void *recipe;
    const Gr135JpegWorkspace *workspace;
    Gr135Bytes stock;
    const Gr135JpegOutput *reserved_aux;
    FilmRect photo, artwork;
    GrBorderExposure exposure;
    uint8_t medium, frame, gr_style, orientation, gate;
} Gr135ShotPlan;

typedef struct {
    const uint16_t *aperture;
    const uint16_t (*shutter)[2];
    const uint32_t *iso;
} GrExposureTables;

int gr135_plan_border(Gr135ShotPlan *plan, const void *shot, unsigned selection, Gr135Bytes bank,
                      unsigned source_width, unsigned source_height);
int gr135_border_layout(Gr135ShotPlan *plan, unsigned selection, Gr135Bytes bank,
                       unsigned width, unsigned height, unsigned orientation);
GrBorderExposure gr135_apex_exposure(const uint32_t apex[3], const GrExposureTables *tables);
GrBorderExposure gr135_capture_exposure(const void *shot, const GrExposureTables *tables);
int gr135_fit_live(const GrLiveRequest *request, Gr135Bytes stock);
typedef struct {
    uint32_t *bands;
    unsigned selection, photo_width, photo_height;
} GrLiveFilmCache;

void gr135_draw_live(const GrLiveBorder *live, Gr135Bytes stock, const GrExposureTables *tables,
                     GrLiveFilmCache *cache, FilmMemory memory);

typedef struct {
    void *(*image_pool)(void);
    void *(*allocate)(void *pool, uint32_t bytes, uint32_t kind);
    void (*release)(void *pool, void *original_base);
    void (*sync)(uintptr_t first_line, uint32_t bytes);
    FilmMemory raster_memory;
    /* Executes this recipe's unmodified kind-4 SetBufferAddress with the original image dimensions. */
    int (*restore_original_layout)(void *context, void *recipe, const void *shot, const uint8_t *jpeg_base);
    int (*preview_ready)(void *context, const GrFrame422 *screen, FilmRect active);
    /* Calls the normal encoder body after its date/grain handlers. Returns after completion. */
    uintptr_t (*execute)(void *encoder, const Gr135JpegArgs *args);
    void *restore_context;
} Gr135CaptureServices;

/* Owned by the Execute wrapper, including while the queued encoder and HDR use the canvas. */
typedef struct {
    Gr135JpegConfig config;
    const Gr135CaptureServices *services;
    const Gr135ShotPlan *plan;
    Gr135JpegPicture main;
    FilmRect active[3];
    void *pool;
    int review_ready;
} Gr135Submission;

void gr135_capture_prepare(Gr135Submission *submission, Gr135JpegPicture **pictures);

typedef struct {
    uint32_t width, height, x, y, active_width, active_height;
} Gr135ImageGeometry;

typedef enum {
    GR135_ORIGINAL,
    GR135_FRAMED,
    GR135_NATIVE_INCOMPLETE,
    GR135_NATIVE_LAYOUT_UNAVAILABLE
} Gr135EncodeState;
typedef struct {
    Gr135EncodeState state;
    const void *shot;
    Gr135Submission *volatile submitting;
    Gr135Bytes streams[3];
    Gr135ImageGeometry images[3];
} Gr135EncodedPhoto;

typedef struct {
    Gr135ImageGeometry image;
    uint8_t padding[16];
    uint32_t bytes;
    uint8_t fields[8];
    const uint8_t *stream;
} Gr135StoreImage;

/* Apply only to the matching StoreImageProcess JPEG record, while it is being built. */
int gr135_store_image(const Gr135EncodedPhoto *photo, const void *shot, unsigned slot, Gr135StoreImage *record);

/* A filled result belongs to this photo until Store finishes. No temporary Y/C address escapes. */
uintptr_t gr135_capture_encode(const Gr135CaptureServices *services, const Gr135ShotPlan *plan, void *encoder,
                               const Gr135JpegArgs *args, Gr135EncodedPhoto *result);
#endif
