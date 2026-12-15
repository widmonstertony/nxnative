#pragma once
#include <stdlib.h>
#include "input_map.h"

// Touch uses the same source positions and map parser as front_mac.m.
// The shelf supplies only the four face destinations. Keep the other
// sources (keyboard, motion, shoulders) outside the touch remap.
static inline pad_map dm_touch_face_map(const char *spec) {
    pad_map m;
    pad_map_default(&m);
    if (spec && *spec) pad_map_parse(&m, spec);
    for (int i = 0; i < 4; i++) if (m.to[i] < 0 || m.to[i] >= 4) m.to[i] = i;
    return m;
}

// Older TonTon launchers only pass DM_PAD_MAP. Project it onto the face
// diamond without remapping a shoulder or turning a face key into a menu key.
static inline pad_map dm_touch_face_current(void) {
    const char *spec = getenv("DM_TOUCH_FACE_MAP");
    if (!spec && getenv("DM_LIBRARY_GAME_ID")) spec = getenv("DM_PAD_MAP");
    return dm_touch_face_map(spec);
}
