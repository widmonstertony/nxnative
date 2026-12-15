// Optional controller for the classic frame-step ABI. The loader owns the
// capability and initial scale. Only the present thread advances the window.
#pragma once
#include <stdint.h>

enum { NVN_SCENE_WINDOW = 120 };
typedef struct {
    unsigned frames, samples, busy, over_budget, late, calm, pressure, sustained;
    int level;
    uint64_t last_gpu;
} nvn_scene_scale_t;

static inline float nvn_scene_scale_value(int level) {
    static const float levels[] = {0.60f, 0.66f, 0.72f, 0.76f, 0.80f};
    return levels[level];
}

// Use only completed, distinct GPU measurements. A long CPU compilation
// stall or one late frame is not a reason to discard scene detail.
static inline int nvn_scene_scale_tick(nvn_scene_scale_t *s, uint64_t frame, double gpu_ms,
                                       double shown_ms, int thermal, int limited) {
    if (frame > s->last_gpu && gpu_ms > 0) {
        s->last_gpu = frame;
        s->samples++;
        s->busy += gpu_ms > 15.5;
        s->over_budget += gpu_ms > 1000.0 / 60;
    }
    s->late += shown_ms > 20;
    if (++s->frames < NVN_SCENE_WINDOW) return 0;
    int before = s->level;
    int loaded = s->samples >= 60 && s->busy * 3 >= s->samples && s->late >= 12;
    // The M2 may jump directly from nominal to serious while the display
    // still holds 60. Allow a few slow GPU frames, then trim sustained excess.
    int tail = s->samples >= 90 && s->over_budget * 20 >= s->samples;
    int headroom = s->samples >= 90 && s->busy * 50 < s->samples && s->late < 3;
    s->frames = s->samples = s->busy = s->over_budget = s->late = 0;
    s->sustained = tail && !limited && !thermal && !loaded ? s->sustained + 1 : 0;
    if (thermal >= 2) {
        s->level = 0;
        s->pressure = s->calm = 0;
    } else if (thermal == 1 || loaded) {
        s->calm = 0;
        if (++s->pressure >= 2) {
            if (s->level > 0) s->level--;
            s->pressure = 0;
        }
    } else if (s->sustained >= 8) {
        if (s->level > 0) s->level--;
        s->sustained = s->pressure = s->calm = 0;
    } else {
        s->pressure = 0;
        if (limited || thermal != 0 || !headroom) s->calm = 0;
        else if (++s->calm >= 8) {
            if (s->level < 4) s->level++;
            s->calm = 0;
        }
    }
    return before != s->level;
}
