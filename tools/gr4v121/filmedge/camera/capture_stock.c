// SPDX-License-Identifier: GPL-2.0-only
#include "capture_input.h"
#include "vector_page.h"
#include <string.h>

static uint32_t little_word(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static Gr135Bytes selected(Gr135Bytes bank, unsigned stock) {
    if (!bank.data || bank.bytes < 12 || memcmp(bank.data, "F135", 4))
        return (Gr135Bytes){0};
    unsigned count = little_word(bank.data + 4);
    if (!stock || stock > count || count > 127 || bank.bytes < 8 + 4 * (count + 1))
        return (Gr135Bytes){0};
    uint32_t first = little_word(bank.data + 8 + 4 * (stock - 1)), end = little_word(bank.data + 8 + 4 * stock);
    if (first < 8 + 4 * (count + 1) || end <= first || end > bank.bytes)
        return (Gr135Bytes){0};
    return (Gr135Bytes){bank.data + first, end - first};
}

static unsigned exif_orientation(const uint8_t *shot) {
    /* The ordinary EXIF setter uses +0x6ac; RAW development can supply an explicit override. */
    unsigned value = shot[0x71e83] ? shot[0x71e84] : shot[0x6ac];
    return value <= 3 ? value : 0;
}

int gr135_plan_border(Gr135ShotPlan *plan, const void *shot, unsigned selection, Gr135Bytes bank,
                      unsigned source_width, unsigned source_height) {
    *plan = (Gr135ShotPlan){0};
    if (!shot || !source_width || !source_height || source_width > 6192 || source_height > 4128 ||
        source_width % 2)
        return 0;
    plan->orientation = exif_orientation(shot);
    if (selection >= GR_BORDER_SELECTION) {
        unsigned style = selection-GR_BORDER_SELECTION;
        GrBorderLayout layout;
        if (!gr_border_layout(style, plan->orientation, source_width, source_height, &layout))
            return 0;
        plan->width = layout.width;
        plan->height = layout.height;
        plan->photo = layout.photo;
        plan->artwork = layout.artwork;
        plan->gr_style = style;
    } else {
        Gr135Bytes profile = selected(bank, selection >> 1);
        int width, height;
        if (!profile.data || !gr_film_measure(profile.data, profile.bytes, (int)source_width, (int)source_height,
                                             &width, &height))
            return 0;
        plan->width = width;
        plan->height = height;
        plan->photo = (FilmRect){(width-(int)source_width)/2, (height-(int)source_height)/2,
                                 source_width, source_height};
        plan->stock = profile;
        plan->medium = selection & 1;
    }
    plan->shot = shot;
    plan->source_width = (uint16_t)source_width;
    plan->source_height = (uint16_t)source_height;
    return 1;
}

/* The camera writes EXIF from the final per-shot APEX values using these same lookup tables. */
static unsigned apex_index(const uint8_t *p, int shift, unsigned last) {
    float v;
    memcpy(&v, p, sizeof(v));
    float index = 3.0f*v + shift;
    if (!(index > 0)) return 0;
    if (index >= last) return last;
    return (unsigned)(index+0.5f);
}

GrBorderExposure gr135_capture_exposure(const void *opaque, const GrExposureTables *tables) {
    const uint8_t *shot = opaque;
    unsigned av = apex_index(shot+0xb98, 0, 39);
    unsigned tv = apex_index(shot+0xb9c, 15, 59);
    unsigned sv = apex_index(shot+0xba0, -3, 51);
    GrBorderExposure expo = {tables->aperture[av], tables->shutter[tv][0], tables->shutter[tv][1], tables->iso[sv]};
    if (shot[0x770] == 9 || shot[0x770] == 10) {
        uint64_t us;
        memcpy(&us, shot+0x940, sizeof(us));
        expo.shutter_num = (uint32_t)(us/100000u);
        expo.shutter_den = 10;
    } else if (shot[0x974]) {
        expo.shutter_num = little_word(shot+0x940);
        expo.shutter_den = 1000000;
    }
    return expo;
}
