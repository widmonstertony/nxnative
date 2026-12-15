#include "../nvn/legacy/nvn_scene_scale.h"
#include <assert.h>
#include <stdio.h>

static uint64_t id;
static int windows(nvn_scene_scale_t *s, int n, double gpu, double interval, int heat, int limited) {
    int changes = 0;
    for (int i = 0; i < NVN_SCENE_WINDOW * n; i++)
        changes += nvn_scene_scale_tick(s, ++id, gpu, interval, heat, limited);
    return changes;
}

int main(void) {
    nvn_scene_scale_t s = {.level = 2};
    assert(nvn_scene_scale_value(s.level) == 0.72f);
    assert(!windows(&s, 4, 8, 33, 0, 0));  // CPU stalls
    assert(!windows(&s, 2, 16, 16.7, 0, 0)); // pipeline overlap
    assert(!windows(&s, 1, 22, 33, 0, 0));
    assert(windows(&s, 1, 22, 33, 0, 0) == 1 && s.level == 1);
    assert(windows(&s, 2, 9, 17, 1, 0) == 1 && s.level == 0);
    assert(!windows(&s, 6, 22, 33, 2, 1));
    assert(!windows(&s, 9, 6, 16, 0, 1));  // thermal cap still latched
    for (int i = 0; i < NVN_SCENE_WINDOW * 9; i++)
        assert(!nvn_scene_scale_tick(&s, id, 3, 16, 0, 0));  // stale measurement
    assert(!windows(&s, 7, 7, 16, 0, 0));
    assert(windows(&s, 1, 7, 16, 0, 0) == 1 && s.level == 1);
    assert(windows(&s, 32, 7, 16, 0, 0) == 3 && s.level == 4);
    assert(nvn_scene_scale_value(s.level) == 0.80f);
    for (int i = 1; i <= 8 * NVN_SCENE_WINDOW; i++) {
        int changed = nvn_scene_scale_tick(&s, ++id, i % 20 ? 8.1 : 18.9, 16.7, 0, 0);
        assert(changed == (i == 8 * NVN_SCENE_WINDOW));
    }
    assert(s.level == 3);
    assert(!windows(&s, 10, 19, 16.7, 0, 1)); // already capped
    assert(windows(&s, 1, 7, 16, 2, 1) == 1 && s.level == 0);
    puts("scene scale: passed");
}
