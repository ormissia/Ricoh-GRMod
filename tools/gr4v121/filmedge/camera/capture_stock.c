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

int gr135_plan_film(Gr135ShotPlan *plan, const void *shot, unsigned selection, Gr135Bytes bank,
                    unsigned source_width, unsigned source_height) {
    *plan = (Gr135ShotPlan){0};
    if (!shot || !source_width || !source_height || source_width > 6192 || source_height > 4128 ||
        source_width % 2)
        return 0;
    Gr135Bytes profile = selected(bank, selection >> 1);
    int width, height;
    if (!profile.data || !gr_film_measure(profile.data, profile.bytes, (int)source_width, (int)source_height,
                                         &width, &height))
        return 0;
    plan->shot = shot;
    plan->source_width = (uint16_t)source_width;
    plan->source_height = (uint16_t)source_height;
    plan->width = (uint16_t)width;
    plan->height = (uint16_t)height;
    plan->stock = profile;
    plan->medium = selection & 1;
    return 1;
}
