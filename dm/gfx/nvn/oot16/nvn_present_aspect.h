#pragma once
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

typedef enum { NVN_ASPECT_GAME, NVN_ASPECT_FIT, NVN_ASPECT_FILL } nvn_aspect_mode;

static inline nvn_aspect_mode nvn_present_aspect(void) {
    const char *value = getenv("DM_PRESENT_ASPECT");
    if (value && !strcmp(value, "fill")) return NVN_ASPECT_FILL;
    if (value && !strcmp(value, "fit")) return NVN_ASPECT_FIT;
    return NVN_ASPECT_GAME;
}

// Crop the existing valid NVN rectangle around its centre. Metal receives a
// full-sized viewport and never samples the padding outside the NVN crop.
static inline void nvn_present_fill_rect(size_t r[4], size_t w, size_t h) {
    if (!r[2] || !r[3] || !w || !h) return;
    const double source = (double)r[2] / r[3], target = (double)w / h;
    if (source > target) {
        size_t n = (size_t)(r[3] * target + 0.5);
        if (n && n < r[2]) { r[0] += (r[2] - n) / 2; r[2] = n; }
    } else if (source < target) {
        size_t n = (size_t)(r[2] / target + 0.5);
        if (n && n < r[3]) { r[1] += (r[3] - n) / 2; r[3] = n; }
    }
}
