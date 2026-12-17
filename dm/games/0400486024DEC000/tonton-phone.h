// Applied before device creation. The shell restores the environment on return.
// Prefer real frames, preserve explicit choices and leave the frame clock alone.
#pragma once
#include <stdlib.h>

static inline void tonton_phone_defaults(void) {
    setenv("DM_FPS_TARGET", "60", 0);
    if (!getenv("DM_DYNAMIC_RESOLUTION")) setenv("DM_RENDER_SCALE", "0.75", 0);
    setenv("DM_UPSCALER", "metalfx", 0);
    // Only used while interpolating. Bound optical flow and history cost on
    // phones while keeping the game render scale and frame clock independent.
    setenv("DM_FRAMEGEN_SCALE", "0.625", 0);
    setenv("DM_FRAMEGEN", "off", 0);
    setenv("DM_SHOW_FPS", "1", 0);
}
